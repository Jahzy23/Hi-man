"""Everything between storage, sources, prices and the broker."""
import datetime as dt
import logging
import threading
import time

from . import engine
from .brokers import UnknownOutcome
from .db import now
from .prices import HISTORY_TTL, QUOTE_TTL, PriceError
from .sources import Unreadable
from .web import HttpError

log = logging.getLogger("copytrader")

DEFAULTS = {"max_order": 1000.0, "max_position": 5000.0, "max_daily": 5000.0,
            "max_age_days": 120, "sync_hours": 6, "history_days": 730, "paused": 0, "scan_all": 0}
FOLLOW_DEFAULTS = {"mode": "manual", "sizing": "fixed", "amount": 500.0, "copy_sells": 1, "calls_as_stock": 1}
MAX_ATTEMPTS = 5


class UserError(Exception):
    """Shown to the user as is."""


def today():
    return dt.datetime.now(dt.timezone.utc).date()


def _number(value, name, lo, hi):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not lo <= value <= hi:
        raise UserError(f"{name} must be a number from {lo:g} to {hi:g}")
    return value


class Service:
    def __init__(self, db, prices, broker, sources):
        self.db, self.prices, self.broker, self.sources = db, prices, broker, sources
        self.trade_lock = threading.RLock()   # one order decision at a time: limits depend on it
        self.sync_lock = threading.Lock()
        self.wake = threading.Event()
        self.progress = {"running": False, "step": "", "finished": None, "errors": []}
        self._board = (None, None)

    # ---- settings and follows -------------------------------------------------
    def settings(self):
        out = dict(DEFAULTS)
        for r in self.db.all("SELECT key,value FROM settings"):
            if r["key"] in out:
                out[r["key"]] = type(DEFAULTS[r["key"]])(float(r["value"]))
        return out

    def update_settings(self, values):
        ranges = {"max_order": (1, 1e7), "max_position": (1, 1e8), "max_daily": (0, 1e8), "max_age_days": (1, 3650),
                  "sync_hours": (1, 168), "history_days": (30, 1825), "paused": (0, 1), "scan_all": (0, 1)}
        for k, v in values.items():
            if k not in ranges:
                raise UserError(f"unknown setting {k}")
            _number(v, k, *ranges[k])
        with self.db.tx():
            for k, v in values.items():
                self.db.run("REPLACE INTO settings VALUES(?,?)", k, str(v))

    def follow(self, person_id, values):
        if not self.db.one("SELECT 1 FROM people WHERE id=?", person_id):
            raise UserError("unknown trader")
        old = self.db.one("SELECT * FROM follows WHERE person_id=?", person_id)
        f = {**FOLLOW_DEFAULTS, **(old or {}), **{k: v for k, v in values.items() if k in FOLLOW_DEFAULTS}}
        if f["mode"] not in ("watch", "manual", "auto") or f["sizing"] not in ("fixed", "percent"):
            raise UserError("invalid follow mode or sizing")
        _number(f["amount"], "amount", 0.0001 if f["sizing"] == "percent" else 1, 100 if f["sizing"] == "percent" else 1e7)
        # Copying starts when it is switched on; older filings are never copied automatically.
        since = old["since"] if old and old["mode"] != "watch" else now()
        self.db.run("REPLACE INTO follows VALUES(?,?,?,?,?,?,?)", person_id, f["mode"], f["sizing"], f["amount"],
                    int(bool(f["copy_sells"])), int(bool(f["calls_as_stock"])), since)
        self._board = (None, None)
        self.wake.set()

    def unfollow(self, person_id):
        self.db.run("DELETE FROM follows WHERE person_id=?", person_id)
        self.db.run("UPDATE signals SET status='skipped', reason='trader unfollowed' "
                    "WHERE person_id=? AND status='pending'", person_id)

    # ---- positions ------------------------------------------------------------
    def lots(self):
        """Open shares per (person, ticker) for the current broker, split-adjusted."""
        orders = self.db.all("SELECT * FROM orders WHERE broker=? AND status IN ('open','filled','submitting') "
                             "ORDER BY COALESCE(filled_at,created), id", self.broker.name)
        splits = {t: p["splits"] for t, p in self.prices.cached(o["ticker"] for o in orders).items()}
        lots = {}
        for o in orders:
            lot = lots.setdefault((o["person_id"], o["ticker"]),
                                  {"qty": 0.0, "cost": 0.0, "realized": 0.0, "reserved": 0.0})
            factor = engine.split_factor(splits.get(o["ticker"], []), (o["filled_at"] or o["created"])[:10])
            filled = o["filled_qty"] * factor
            if o["side"] == "buy":
                lot["qty"] += filled
                lot["cost"] += o["filled_qty"] * (o["filled_price"] or 0)
            else:
                if o["status"] != "filled":
                    lot["reserved"] += max(0.0, o["qty"] * factor - filled)
                if filled and lot["qty"] > 0:
                    basis = lot["cost"] * min(1.0, filled / lot["qty"])
                    lot["realized"] += o["filled_qty"] * o["filled_price"] - basis
                    lot["cost"] -= basis
                    lot["qty"] = max(0.0, lot["qty"] - filled)
        return lots

    def positions(self):
        lots = self.lots()
        cached = self.prices.cached(t for _, t in lots)
        names = {p["id"]: p["name"] for p in self.db.all("SELECT id,name FROM people")}
        rows, realized = [], 0.0
        for (person, ticker), lot in lots.items():
            realized += lot["realized"]
            if lot["qty"] * (lot["cost"] / lot["qty"] if lot["qty"] else 0) < 0.005:
                continue
            last = cached[ticker]["last"] if ticker in cached else None
            rows.append({"person_id": person, "person": names[person], "ticker": ticker, "qty": lot["qty"],
                         "cost": lot["cost"], "last": last, "value": lot["qty"] * last if last else None})
        rows.sort(key=lambda r: -(r["value"] or r["cost"]))
        return rows, realized

    # ---- signals and orders ---------------------------------------------------
    def make_signals(self, filing_id):
        """Queue actions for a newly parsed filing when its trader is being copied."""
        filing = self.db.one("SELECT f.*, w.mode, w.copy_sells, w.calls_as_stock, w.since FROM filings f "
                             "JOIN follows w ON w.person_id=f.person_id WHERE f.id=?", filing_id)
        if not filing or filing["mode"] == "watch" or filing["filed_date"] < filing["since"][:10]:
            return
        limit = (today() - dt.timedelta(days=self.settings()["max_age_days"])).isoformat()
        trades = self.db.all("SELECT * FROM trades WHERE filing_id=?", filing_id)
        held = {k for k, lot in self.lots().items() if lot["qty"] > 0}
        for a in engine.net_filing(trades, filing["calls_as_stock"]):
            status, reason = "pending", ""
            if a["side"] == "sell" and not filing["copy_sells"]:
                status, reason = "skipped", "copying sales is off for this trader"
            elif a["side"] == "sell" and (filing["person_id"], a["ticker"]) not in held:
                status, reason = "skipped", "no shares held from this trader"
            elif a["side"] == "buy" and a["trade_date"] < limit:
                status, reason = "skipped", "trade was older than the age limit when disclosed"
            self._insert_signal(filing, a, status, reason)

    def _insert_signal(self, filing, a, status, reason):
        self.db.run("INSERT OR IGNORE INTO signals(filing_id,person_id,ticker,side,fraction,disclosed_mid,trade_date,"
                    "filed_date,status,reason,created) VALUES(?,?,?,?,?,?,?,?,?,?,?)",
                    filing["id"], filing["person_id"], a["ticker"], a["side"], a["fraction"], a["disclosed_mid"],
                    a["trade_date"], a["filed_date"], status, reason, now())

    def queue_trade(self, trade_id):
        """User picked an older trade: queue that filing's action for the ticker."""
        t = self.db.one("SELECT * FROM trades WHERE id=?", trade_id)
        if not t:
            raise UserError("unknown trade")
        filing = self.db.one("SELECT * FROM filings WHERE id=?", t["filing_id"])
        follow = self.db.one("SELECT * FROM follows WHERE person_id=?", t["person_id"]) or FOLLOW_DEFAULTS
        rows = self.db.all("SELECT * FROM trades WHERE filing_id=? AND ticker=?", t["filing_id"], t["ticker"])
        actions = engine.net_filing(rows, follow["calls_as_stock"])
        if not actions:
            raise UserError("this trade can't be mirrored with shares (put, bond, exercise, or buys and sales cancel out)")
        with self.trade_lock:
            self._insert_signal(filing, actions[0], "pending", "")
            s = self.db.one("SELECT * FROM signals WHERE filing_id=? AND ticker=?", filing["id"], t["ticker"])
            if s["status"] in ("ordered", "ordering"):
                raise UserError("this trade was already copied")
            self.db.run("UPDATE signals SET status='pending', reason='' WHERE id=?", s["id"])
        return s["id"]

    def skip(self, signal_id):
        with self.trade_lock:
            if not self.db.run("UPDATE signals SET status='skipped', reason='skipped by you' "
                               "WHERE id=? AND status='pending'", signal_id).rowcount:
                raise UserError("that signal is no longer pending")

    def _plan(self, s, cash):
        """(side, notional, qty, note) for a signal under the current limits."""
        lots = self.lots()
        lot = lots.get((s["person_id"], s["ticker"]))
        if s["side"] == "sell":
            qty = (lot["qty"] - lot["reserved"]) * s["fraction"] if lot else 0
            if qty <= 0:
                raise UserError(f"no {s['ticker']} shares held from this trader")
            return None, qty, ""
        follow = self.db.one("SELECT * FROM follows WHERE person_id=?", s["person_id"]) or FOLLOW_DEFAULTS
        settings = self.settings()
        exposure = sum(l["cost"] for (_, t), l in lots.items() if t == s["ticker"]) + self.db.one(
            "SELECT COALESCE(SUM(notional-filled_qty*COALESCE(filled_price,0)),0) x FROM orders WHERE broker=? "
            "AND ticker=? AND side='buy' AND status IN ('open','submitting')", self.broker.name, s["ticker"])["x"]
        spent = self.db.one("SELECT COALESCE(SUM(notional),0) x FROM orders WHERE broker=? AND side='buy' "
                            "AND status<>'failed' AND created>=?", self.broker.name, today().isoformat())["x"]
        size, note = engine.buy_size(follow, s["disclosed_mid"], settings, exposure, spent, cash)
        if size < 1:
            raise UserError(f"{s['ticker']}: order would be under $1" + (f" because of the {note}" if note else ""))
        return size, None, note

    def approve(self, signal_id):
        with self.trade_lock:
            if self.settings()["paused"]:
                raise UserError("trading is paused; resume it to place orders")
            s = self.db.one("SELECT * FROM signals WHERE id=?", signal_id)
            if not s or s["status"] != "pending":
                raise UserError("that signal is no longer pending")
            try:
                cash = self.broker.account()["cash"] if s["side"] == "buy" else 0
            except HttpError as e:
                raise UserError(f"broker account unavailable: {e}") from None
            notional, qty, note = self._plan(s, cash)
            attempt = self.db.one("SELECT COUNT(*) n FROM orders WHERE signal_id=?", s["id"])["n"] + 1
            # The row is stored before the broker is called, so a crash can't lose or repeat an order.
            with self.db.tx():
                order_id = self.db.run(
                    "INSERT INTO orders(broker,signal_id,person_id,ticker,side,notional,qty,status,created) "
                    "VALUES(?,?,?,?,?,?,?,'submitting',?)", self.broker.name, s["id"], s["person_id"], s["ticker"],
                    s["side"], notional, qty, now()).lastrowid
                self.db.run("UPDATE orders SET client_id=? WHERE id=?",
                            f"copytrader-{int(time.time())}-{s['id']}-{attempt}", order_id)
                self.db.run("UPDATE signals SET status='ordering', reason=? WHERE id=?",
                            f"reduced by the {note}" if note else "", s["id"])
            order = self.db.one("SELECT * FROM orders WHERE id=?", order_id)
            try:
                self._apply(order, self.broker.submit(order))
            except UnknownOutcome as e:
                self.db.run("UPDATE orders SET error=? WHERE id=?", f"waiting for confirmation: {e}", order_id)
            return self.db.one("SELECT * FROM orders WHERE id=?", order_id)

    def _apply(self, order, u):
        done = now() if u["status"] == "filled" else None
        with self.db.tx():
            self.db.run("UPDATE orders SET status=?, filled_qty=?, filled_price=?, error=?, filled_at=? WHERE id=?",
                        u["status"], u.get("filled_qty", 0), u.get("filled_price"), u.get("error", ""), done, order["id"])
            # A failed order puts its signal back in the queue so it can be retried or skipped.
            failed = u["status"] == "failed"
            self.db.run("UPDATE signals SET status=?, reason=CASE WHEN ? THEN ? ELSE reason END WHERE id=?",
                        "pending" if failed else "ordered", failed, u.get("error", ""), order["signal_id"])

    def reconcile(self):
        with self.trade_lock:
            for o in self.db.all("SELECT * FROM orders WHERE broker=? AND status IN ('submitting','open')",
                                 self.broker.name):
                try:
                    self._apply(o, self.broker.lookup(o))
                except UnknownOutcome as e:
                    self.db.run("UPDATE orders SET error=? WHERE id=?", f"waiting for confirmation: {e}", o["id"])

    def run_auto(self):
        """Orders for auto-mode traders, largest disclosed amount first. Each signal is tried once."""
        rows = self.db.all("SELECT s.id FROM signals s JOIN follows f ON f.person_id=s.person_id WHERE f.mode='auto' "
                           "AND s.status='pending' AND s.reason='' ORDER BY s.side='buy', s.disclosed_mid DESC")
        for r in rows:
            if self.settings()["paused"]:
                return
            try:
                self.approve(r["id"])
            except UserError as e:
                self.db.run("UPDATE signals SET reason=? WHERE id=? AND status='pending'", str(e), r["id"])

    # ---- sync -------------------------------------------------------------------
    def sync(self):
        if not self.sync_lock.acquire(blocking=False):
            return
        errors = []
        self.progress = {"running": True, "step": "starting", "finished": self.progress["finished"], "errors": errors}
        try:
            self.reconcile()
            settings = self.settings()
            since = (today() - dt.timedelta(days=settings["history_days"])).isoformat()
            for source in self.sources:
                self.progress["step"] = f"checking {source.label}"
                try:
                    self._store_index(source, source.index(since))
                except (HttpError, Unreadable) as e:
                    errors.append(f"{source.label}: {e}")
                    continue
                self._fetch_filings(source, since, settings["scan_all"], errors)
            self.run_auto()
            self._refresh_prices(errors)
        except Exception as e:
            log.exception("sync failed")
            errors.append(f"internal error: {e!r}")
        finally:
            self._board = (None, None)
            self.progress = {"running": False, "step": "", "finished": now(), "errors": errors}
            self.sync_lock.release()

    def _store_index(self, source, filings):
        with self.db.tx():
            for f in filings:
                person = self.db.person(source.key, f["name"], f.get("detail", ""))
                self.db.run("INSERT OR IGNORE INTO filings(id,person_id,filed_date,url) VALUES(?,?,?,?)",
                            f"{source.key}:{f['id']}", person, f["filed_date"], f["url"])

    def _fetch_filings(self, source, since, scan_all, errors):
        rows = self.db.all(
            "SELECT f.* FROM filings f JOIN people p ON p.id=f.person_id WHERE p.source=? AND f.filed_date>=? "
            "AND (f.status='pending' OR (f.status='error' AND f.attempts<?)) "
            "AND (? OR f.person_id IN (SELECT person_id FROM follows)) ORDER BY f.filed_date DESC",
            source.key, since, MAX_ATTEMPTS, scan_all)
        for i, f in enumerate(rows):
            step = self.progress["step"] = f"reading {source.label} filing {i + 1} of {len(rows)}"
            try:
                trades, note = source.fetch(f, lambda text: self.progress.update(step=f"{step}, {text}"))
                self.store_trades(f, trades, note)
            except Unreadable as e:
                self.db.run("UPDATE filings SET status='unreadable', note=? WHERE id=?", str(e), f["id"])
            except HttpError as e:
                if e.status in (None, 403, 429):
                    errors.append(f"{source.label} stopped answering, will continue at the next sync: {e}")
                    return
                self.db.run("UPDATE filings SET status='error', note=?, attempts=attempts+1 WHERE id=?", str(e), f["id"])
                errors.append(f"{f['id']}: {e}")

    def store_trades(self, filing, trades, note=""):
        with self.db.tx():
            for i, t in enumerate(trades):
                # Amendments repeat earlier filings. The earliest filing keeps the trade.
                same = ("person_id=? AND filing_id<>? AND asset=? AND side=? AND trade_date=? AND amount_lo IS ? "
                        "AND owner=? AND comment=?")
                key = (filing["person_id"], filing["id"], t["asset"], t["side"], t["trade_date"], t["amount_lo"],
                       t.get("owner", ""), t.get("comment", ""))
                if self.db.one(f"SELECT 1 FROM trades WHERE {same} AND filed_date<=?", *key, filing["filed_date"]):
                    continue
                self.db.run(f"DELETE FROM trades WHERE {same}", *key)
                self.db.run("INSERT INTO trades(filing_id,seq,person_id,ticker,asset,asset_type,option_type,side,extent,"
                            "owner,trade_date,filed_date,amount_lo,amount_hi,comment) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                            filing["id"], i, filing["person_id"], t["ticker"], t["asset"], t["asset_type"],
                            t.get("option_type"), t["side"], t["extent"], t.get("owner", ""), t["trade_date"],
                            filing["filed_date"], t["amount_lo"], t["amount_hi"], t.get("comment", ""))
            self.db.run("UPDATE filings SET status='parsed', note=? WHERE id=?", note, filing["id"])
        with self.trade_lock:
            self.make_signals(filing["id"])

    def _refresh_prices(self, errors):
        held = [t for _, t in self.lots()]
        pending = [r["ticker"] for r in self.db.all("SELECT ticker FROM signals WHERE status='pending'")]
        known = [r["ticker"] for r in self.db.all(
            "SELECT ticker FROM trades WHERE ticker IS NOT NULL AND asset_type IN ('stock','option') "
            "GROUP BY ticker ORDER BY COUNT(*) DESC")]
        order = list(dict.fromkeys(["SPY"] + held + pending + known))
        for i, ticker in enumerate(order):
            self.progress["step"] = f"updating price {i + 1} of {len(order)}"
            try:
                self.prices.refresh(ticker, QUOTE_TTL if ticker in held else HISTORY_TTL)
            except PriceError as e:
                if "unreachable" in str(e) or "HTTP 429" in str(e):
                    errors.append(f"prices stopped early: {e}")
                    return

    def run_forever(self):
        while True:
            self.wake.clear()
            self.sync()
            self.wake.wait(self.settings()["sync_hours"] * 3600)

    # ---- views ------------------------------------------------------------------
    def _performance(self, person_id, calls_as_stock, cached, date_field="filed_date"):
        by_filing = {}
        for t in self.db.all("SELECT * FROM trades WHERE person_id=? AND ticker IS NOT NULL", person_id):
            by_filing.setdefault(t["filing_id"], []).append(t)
        actions = [a for rows in by_filing.values() for a in engine.net_filing(rows, calls_as_stock)]
        if "SPY" not in cached:
            return None
        return engine.replay(actions, {t: c["series"] for t, c in cached.items()}, cached["SPY"]["series"], date_field)

    def leaderboard(self):
        key = self.progress["finished"]
        if self._board[1] is not None and self._board[0] == key:
            return self._board[1]
        rows = self.db.all(
            "SELECT p.id, p.name, p.source, p.detail, COUNT(t.id) trades, MAX(t.filed_date) last_filed, f.mode, "
            "COALESCE(f.calls_as_stock,1) calls_as_stock FROM people p JOIN trades t ON t.person_id=p.id "
            "LEFT JOIN follows f ON f.person_id=p.id GROUP BY p.id")
        cached = self.prices.cached(r["ticker"] for r in self.db.all(
            "SELECT DISTINCT ticker FROM trades WHERE ticker IS NOT NULL UNION SELECT 'SPY'"))
        for r in rows:
            perf = self._performance(r["id"], r["calls_as_stock"], cached)
            for k in ("return", "benchmark", "buys", "unpriced"):
                r[k] = perf[k] if perf else None
        rows.sort(key=lambda r: (r["return"] is None, -(r["return"] or 0)))
        if not self.progress["running"]:
            self._board = (key, rows)
        return rows

    def person(self, person_id):
        p = self.db.one("SELECT * FROM people WHERE id=?", person_id)
        if not p:
            raise UserError("unknown trader")
        follow = self.db.one("SELECT * FROM follows WHERE person_id=?", person_id)
        tickers = [r["ticker"] for r in self.db.all(
            "SELECT DISTINCT ticker FROM trades WHERE person_id=? AND ticker IS NOT NULL", person_id)]
        cached = self.prices.cached(tickers + ["SPY"])
        calls = follow["calls_as_stock"] if follow else 1
        own = self._performance(person_id, calls, cached, "trade_date")
        return {**p, "follow": follow, "defaults": FOLLOW_DEFAULTS,
                "copy": self._performance(person_id, calls, cached), "own_return": own and own["return"],
                "filings": self.db.all("SELECT id,filed_date,url,status,note FROM filings WHERE person_id=? "
                                       "ORDER BY filed_date DESC", person_id)}

    def trades(self, person_id=None, ticker=None, limit=100, offset=0):
        where, args = ["1=1"], []
        if person_id:
            where.append("t.person_id=?")
            args.append(person_id)
        if ticker:
            where.append("t.ticker=?")
            args.append(ticker.upper())
        rows = self.db.all(
            "SELECT t.*, COALESCE(w.calls_as_stock,1) calls_as_stock, p.name person, f.url, s.status signal FROM trades t JOIN people p ON p.id=t.person_id "
            "JOIN filings f ON f.id=t.filing_id LEFT JOIN follows w ON w.person_id=t.person_id LEFT JOIN signals s ON s.filing_id=t.filing_id AND s.ticker=t.ticker "
            f"WHERE {' AND '.join(where)} ORDER BY t.filed_date DESC, t.trade_date DESC, t.id LIMIT ? OFFSET ?",
            *args, limit, offset)
        for t in rows:
            t["copyable"] = engine.direction(t, t["calls_as_stock"]) is not None
        return rows

    def state(self):
        positions, realized = self.positions()
        try:
            account = self.broker.account()
            error = ""
        except HttpError as e:
            account, error = {"cash": None, "equity": None}, str(e)
        priced = all(p["value"] is not None for p in positions)
        value = sum(p["value"] if p["value"] is not None else p["cost"] for p in positions)
        if account["equity"] is None and account["cash"] is not None:
            account["equity"] = account["cash"] + value
        return {
            "broker": {"name": self.broker.name, "label": self.broker.label, "live": self.broker.live, "error": error},
            "account": account, "settings": self.settings(), "progress": self.progress,
            "positions": positions, "all_priced": priced, "value": value, "realized": realized,
            "unrealized": sum(p["value"] - p["cost"] for p in positions if p["value"] is not None),
            "signals": self.db.all("SELECT s.*, p.name person, f.url FROM signals s JOIN people p ON p.id=s.person_id "
                                   "JOIN filings f ON f.id=s.filing_id WHERE s.status='pending' "
                                   "ORDER BY s.filed_date DESC, s.disclosed_mid DESC LIMIT 200"),
            "pending": self.db.one("SELECT COUNT(*) n FROM signals WHERE status='pending'")["n"],
            "orders": self.db.all("SELECT o.*, p.name person FROM orders o JOIN people p ON p.id=o.person_id "
                                  "WHERE broker=? ORDER BY o.id DESC LIMIT 50", self.broker.name),
            "follows": self.db.all("SELECT f.*, p.name, p.source, p.detail, (SELECT COUNT(*) FROM trades t "
                                   "WHERE t.person_id=p.id) trades FROM follows f JOIN people p ON p.id=f.person_id "
                                   "ORDER BY p.name")}
