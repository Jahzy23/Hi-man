"""python -m unittest discover tests   (offline)"""
import datetime as dt
import http.client
import json
import os
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from app import engine, sources  # noqa: E402
from app.brokers import AlpacaBroker, PaperBroker, from_env  # noqa: E402
from app.db import Database  # noqa: E402
from app.names import Names  # noqa: E402
from app.prices import Prices, parse_chart  # noqa: E402
from app.server import make_server  # noqa: E402
from app.service import Service, UserError  # noqa: E402
from app.web import HttpError  # noqa: E402

TODAY = dt.datetime.now(dt.timezone.utc).date()


def ago(days):
    return (TODAY - dt.timedelta(days=days)).isoformat()


def trade(ticker="AAA", side="buy", lo=1001, hi=15000, **kw):
    return {"ticker": ticker, "asset": f"{ticker} Inc", "asset_type": "stock", "option_type": None, "side": side,
            "extent": "unknown", "owner": "", "trade_date": ago(5), "filed_date": ago(0), "amount_lo": lo,
            "amount_hi": hi, "comment": "", **kw}


class Engine(unittest.TestCase):
    def test_which_trades_are_copied(self):
        call = dict(asset_type="option", option_type="call")
        self.assertEqual(engine.direction(trade(**call), True), "buy")
        self.assertIsNone(engine.direction(trade(**call), False))
        self.assertIsNone(engine.direction(trade(asset_type="option", option_type="put"), True))
        self.assertIsNone(engine.direction(trade(asset_type="option"), True))
        self.assertIsNone(engine.direction(trade(comment="Exercised 50 call options"), True))
        self.assertEqual(engine.direction(trade(comment="Exercised 50 call options"), False), "buy")
        self.assertIsNone(engine.direction(trade(side="sell", comment="Contribution of 382 shares to a fund"), True))
        self.assertIsNone(engine.direction(trade(ticker=None), True))

    def test_filing_is_netted_per_ticker(self):
        rows = [trade(side="buy"), trade(side="sell", lo=50001, hi=100000, extent="full"),
                trade("BBB", "sell", extent="full"), trade("CCC", "sell", extent="partial"),
                trade("DDD", "buy"), trade("DDD", "sell")]
        got = {a["ticker"]: (a["side"], a["fraction"]) for a in engine.net_filing(rows, True)}
        self.assertEqual(got, {"AAA": ("sell", 0.5), "BBB": ("sell", 1.0), "CCC": ("sell", 0.5)})

    def test_buy_size_limits(self):
        s = {"max_order": 1000, "max_position": 5000, "max_daily": 3000}
        fixed = {"sizing": "fixed", "amount": 500}
        self.assertEqual(engine.buy_size(fixed, 0, s, 0, 0, 1e6), (500, ""))
        self.assertEqual(engine.buy_size(fixed, 0, s, 4800, 0, 1e6), (200, "max position size"))
        self.assertEqual(engine.buy_size(fixed, 0, s, 0, 3000, 1e6), (0, "daily spending limit"))
        self.assertEqual(engine.buy_size(fixed, 0, s, 0, 0, 10.559), (10.55, "available cash"))
        self.assertEqual(engine.buy_size({"sizing": "percent", "amount": 1}, 75000, s, 0, 0, 1e6), (750, ""))

    def test_replay(self):
        days = ["2026-01-05", "2026-01-06", "2026-01-07", "2026-01-08", "2026-01-09"]
        spy = (days, [100, 100, 100, 100, 110])
        prices = {"AAA": (days, [5, 10, 20, 40, 40]), "NEW": (["2026-06-01"], [1])}
        a = {"ticker": "AAA", "side": "buy", "fraction": 1.0, "trade_date": days[0], "filed_date": days[0]}
        sell = {**a, "side": "sell", "fraction": 0.5, "filed_date": days[1], "trade_date": days[1]}
        r = engine.replay([sell, a, {**a, "ticker": "NEW"}, {**a, "ticker": "GONE"}], prices, spy, "filed_date")
        # 100 shares at 10 the day after filing, 50 sold at 20, 50 left at 40.
        self.assertEqual(r["curve"][-1][1], 50 * 20 + 50 * 40 - 1000)
        # SPY: 10 units, half sold flat, half up 10%.
        self.assertAlmostEqual(r["curve"][-1][2], 50)
        self.assertEqual((r["buys"], r["unpriced"]), (1, 2))
        self.assertEqual(engine.replay([a], prices, spy, "trade_date")["curve"][0][0], days[0])
        self.assertIsNone(engine.replay([], prices, spy, "filed_date"))


class Parsing(unittest.TestCase):
    def test_senate_table(self):
        cells = ["1", "11/27/2026", "Joint", '<a href="#">brk/b</a>', "Berkshire &amp; Co", "Stock", "Sale (Partial)",
                 "$1,001 - $15,000", "--"]
        option = ["2", "11/27/2026", "Self", "--", "XYZ <div>Option Type: Put</div>", "Stock Option", "Purchase",
                  "Over $50,000,000", "note"]
        page = "<table>" + "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in (cells, option))
        a, b = sources.Senate.parse(page)
        self.assertEqual((a["ticker"], a["side"], a["extent"], a["trade_date"], a["amount_hi"], a["asset"]),
                         ("BRK.B", "sell", "partial", "2026-11-27", 15000, "Berkshire & Co"))
        self.assertEqual((b["ticker"], b["asset_type"], b["option_type"], b["amount_lo"], b["amount_hi"]),
                         (None, "option", "put", 50_000_000, None))
        with self.assertRaises(sources.Unreadable):
            sources.Senate.parse("<p>nothing</p>")

    def test_scan_values(self):
        self.assertEqual(sources.scan_date("6/15/2026", "2026-08-22"), "2026-06-15")
        self.assertIsNone(sources.scan_date("6/15/2028", "2026-08-22"))
        self.assertIsNone(sources.scan_date("13/15/2026", "2026-08-22"))
        self.assertEqual(sources.scan_amount("Yes $1,001 -$15,000"), (1001, 15000))
        self.assertEqual(sources.scan_amount("$1,000,001-$5,000,000"), (1_000_001, 5_000_000))
        self.assertEqual(sources.scan_amount("y0s $15,001 - $50.000"), (15001, 50000))
        self.assertEqual(sources.scan_amount("$1,00 -$15,000"), (None, None))
        self.assertEqual(sources.scan_side("purchase"), "buy")
        self.assertEqual(sources.scan_side("salo"), "sell")
        self.assertIsNone(sources.scan_side("Yes"))

    def test_scan_rows(self):
        def row(y, name, side, date, amount):
            return [(99, 107, y, "7"), (145, 300, y - 1, name), (455, 490, y + 1, side), (532, 570, y, date),
                    (598, 700, y + 1, amount)]
        pages = [row(100, "BROADCOM INC UNSOLICITED", "purchase", "6/12/2026", "Yes $250,001-$500,000")
                 + row(114, "KANSAS ST 5.00 % Due Oct 1, 2026", "sale", "6/12/2026", "Yes $1,001-$15,000")
                 + row(128, "BLURRED INC", "purchase", "6/12/2026", "Yes $2-$500,000")]
        trades, note = sources.President.parse(pages, "2026-08-22", {"BROADCOM INC": "AVGO"}.get)
        self.assertEqual([(t["ticker"], t["side"], t["asset_type"]) for t in trades],
                         [("AVGO", "buy", "stock"), (None, "sell", "other")])
        self.assertIn("2 rows read, 1 dropped", note)

    def test_scan_side_glued_to_description(self):
        def row(y, text, end):
            return [(54, 60, y, "7"), (99, end, y, text), (572, 597, y, "6/12/2026"), (668, 723, y, "no $1,001-$15,000")]
        pages = [row(100, "BROADCOM INC DISCRETIONARY ORDER TIME OF EXE purchBBe", 544)
                 + row(114, "BROADCOM INC IN CONNECTION WITH A SALE", 500)]
        trades, note = sources.President.parse(pages, "2026-08-22", {"BROADCOM INC": "AVGO"}.get)
        self.assertEqual([(t["ticker"], t["side"]) for t in trades], [("AVGO", "buy")])
        self.assertIn("1 rows read, 1 dropped", note)

    def test_names(self):
        class NoSearch:
            def json(self, url):
                raise HttpError("offline")
        names = Names(NoSearch(), tempfile.gettempdir())
        names.build([["GOOGL", "Alphabet Inc. Class A Common Stock"], ["GOOG", "Alphabet Inc. Class C Capital Stock"],
                     ["JKHY", "Jack Henry & Associates Inc. Common Stock"], ["WRB", "W.R. Berkley Corporation Common Stock"],
                     ["BRK/A", "Berkshire Hathaway Inc."], ["BRK/B", "Berkshire Hathaway Inc."],
                     ["NXPI", "NXP Semiconductors N.V. Common Stock"], ["BAC^B", "Bank of America Preferred"],
                     ["SEI", "Solaris Energy Infrastructure Inc. Class A Common Stock"],
                     ["FIS", "Fidelity National Information Services Inc."], ["FNF", "Fidelity National Financial Inc."],
                     ["GE", "GE Aerospace Common Stock"], ["GIS", "General Mills Inc. Common Stock"]])
        for name, want in {"ALPHABET INC CAP STK CL A": "GOOGL", "ALPHABET INC CLASS C": "GOOG", "ALPHABET INC": None,
                           "HENRY JACK & ASSOC INC COM": "JKHY", "BERKLEY W R CORP": "WRB", "GENL MILLS INC": "GIS",
                           "BERKSHIRE HATHAWAY INC DEL CL B NEW": "BRK.B", "NXP SEMICONDUCTORS NV": "NXPI",
                           "GE HEALTHCARE": None, "BANK OF AMERICA": None,
                           "SOLARIS ENERGY INFRSTR": "SEI", "FIDELITY NATL INFORMATION": "FIS", "FIDELITY NATL": None}.items():
            self.assertEqual(names.resolve(name), want, name)

    def test_chart(self):
        t = int(dt.datetime(2026, 1, 5, 14, 30, tzinfo=dt.timezone.utc).timestamp())
        payload = {"chart": {"result": [{
            "meta": {"gmtoffset": -18000, "regularMarketPrice": 9.0, "regularMarketTime": t}, "timestamp": [t, t + 86400],
            "indicators": {"quote": [{"close": [8, None]}], "adjclose": [{"adjclose": [7.5, None]}]},
            "events": {"splits": {"x": {"date": t, "numerator": 4, "denominator": 1}}}}]}}
        self.assertEqual(parse_chart(payload), ([["2026-01-05"], [7.5]], [["2026-01-05", 4.0]], 9.0, t))


class FakePrices(Prices):
    """Prices already in the database; never goes online."""
    def __init__(self, db, last):
        super().__init__(db, client=object())
        for ticker, price in last.items():
            self.set(ticker, price)

    def set(self, ticker, price, splits=()):
        self.db.run("REPLACE INTO prices(ticker,series,splits,last,last_time,fetched) VALUES(?,?,?,?,?,?)", ticker,
                    json.dumps([[ago(0)], [price]]), json.dumps(splits), price, int(time.time()), time.time())


class FakeSource:
    key, label = "house", "House"

    def __init__(self):
        self.filings = {}

    def add(self, doc, trades, filed=None):
        self.filings[doc] = (filed or ago(0), trades)

    def index(self, since):
        return [{"id": d, "name": "Pat Doe", "filed_date": f, "url": "https://example.invalid/" + d}
                for d, (f, _) in self.filings.items()]

    def fetch(self, filing, report):
        return self.filings[filing["id"].split(":")[1]][1], ""


class AlpacaStub:
    """Stands in for web.Client; behaves like the documented order endpoints."""
    def __init__(self):
        self.orders, self.fail, self.sent = {}, None, []

    def json(self, url, data=None, headers=None, timeout=None):
        path = url.split("alpaca.markets")[1]
        if path == "/v2/account":
            return {"cash": "10000", "equity": "10000"}
        if path.startswith("/v2/assets/"):
            return {"tradable": True, "fractionable": path.endswith("AAA")}
        if path == "/v2/orders":
            o = json.loads(data)
            self.sent.append(o)
            if self.fail != "lost before arrival":
                self.orders[o["client_order_id"]] = {"status": "accepted", "filled_qty": "0", "filled_avg_price": None}
            if self.fail:
                raise HttpError("timed out")
            return self.orders[o["client_order_id"]]
        order = self.orders.get(path.split("client_order_id=")[1])
        if order is None:
            raise HttpError("not found", 404)
        return order


class Copying(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.db = Database(os.path.join(self.dir.name, "t.sqlite3"))
        self.prices = FakePrices(self.db, {"SPY": 500, "AAA": 100, "BBB": 50, "OLD": 10})
        self.source = FakeSource()
        self.service = Service(self.db, self.prices, PaperBroker(self.db, self.prices), [self.source])
        self.service.settings()

    def tearDown(self):
        self.db.close()
        self.dir.cleanup()

    def follow(self, **kw):
        pid = self.db.person("house", "Pat Doe")
        self.service.follow(pid, {"mode": "auto", "amount": 500, **kw})
        return pid

    def sync(self):
        self.service.sync()
        self.assertEqual(self.service.progress["errors"], [])

    def signals(self):
        return [(s["ticker"], s["side"], s["status"], s["reason"]) for s in self.db.all("SELECT * FROM signals ORDER BY id")]

    def test_auto_buy_then_sell(self):
        self.follow()
        self.source.add("1", [trade(), trade("BBB", "sell", extent="full")])
        self.sync()
        self.assertEqual(self.signals(), [("AAA", "buy", "ordered", ""),
                                          ("BBB", "sell", "skipped", "no shares held from this trader")])
        self.sync()  # nothing is ordered twice
        self.assertEqual(len(self.db.all("SELECT * FROM orders")), 1)
        self.assertEqual(self.service.state()["account"], {"cash": 99500.0, "equity": 100000.0})
        self.prices.set("AAA", 120)
        self.source.add("2", [trade(side="sell", extent="partial")])
        self.sync()
        s = self.service.state()
        self.assertAlmostEqual(s["positions"][0]["qty"], 2.5)
        self.assertAlmostEqual(s["realized"], 50)
        self.assertAlmostEqual(s["unrealized"], 50)
        self.assertAlmostEqual(s["account"]["equity"], 100100)

    def test_old_filings_and_watched_traders_are_not_copied(self):
        self.source.add("1", [trade()], filed=ago(3))
        self.follow()
        self.sync()
        self.follow(mode="watch")
        self.source.add("2", [trade("BBB")])
        self.sync()
        self.assertEqual(self.signals(), [])
        self.assertEqual(len(self.db.all("SELECT * FROM trades")), 2)

    def test_manual_mode_waits_and_history_can_be_queued(self):
        self.follow(mode="manual")
        self.source.add("1", [trade()])
        self.source.add("2", [trade("BBB")], filed=ago(9))
        self.sync()
        self.assertEqual(self.signals(), [("AAA", "buy", "pending", "")])
        old = self.db.one("SELECT id FROM trades WHERE ticker='BBB'")["id"]
        signal = self.service.queue_trade(old)
        self.assertEqual(self.service.approve(signal)["status"], "filled")
        with self.assertRaises(UserError):
            self.service.approve(signal)
        with self.assertRaises(UserError):
            self.service.queue_trade(old)

    def test_limits_pause_and_age(self):
        self.service.update_settings({"max_daily": 700})
        self.follow()
        self.source.add("1", [trade(lo=15001, hi=50000), trade("BBB"), trade("OLD", trade_date=ago(130))])
        self.sync()
        orders = self.db.all("SELECT ticker,notional FROM orders ORDER BY id")
        self.assertEqual(orders, [{"ticker": "AAA", "notional": 500}, {"ticker": "BBB", "notional": 200}])
        self.assertEqual(self.signals()[1], ("BBB", "buy", "ordered", "reduced by the daily spending limit"))
        self.assertEqual(self.signals()[2][2], "skipped")
        self.service.update_settings({"paused": 1, "max_daily": 5000})
        self.source.add("2", [trade("BBB")])
        self.source.filings["2"][1][0]["trade_date"] = ago(4)
        self.sync()
        self.assertEqual(self.signals()[-1][2], "pending")
        self.assertEqual(len(self.db.all("SELECT * FROM orders")), 2)
        for bad in ({"max_order": "5"}, {"nope": 1}, {"max_order": float("nan")}, {"paused": True}):
            with self.assertRaises(UserError):
                self.service.update_settings(bad)

    def test_amendment_does_not_repeat_a_trade(self):
        self.follow()
        self.source.add("1", [trade()], filed=ago(0))
        self.sync()
        self.source.add("2", [trade(), trade("BBB")])
        self.sync()
        self.assertEqual([s[0] for s in self.signals()], ["AAA", "BBB"])

    def test_split_adjusts_position(self):
        self.follow()
        self.source.add("1", [trade()])
        self.sync()
        self.db.run("UPDATE orders SET filled_at=?", ago(3) + "T15:00:00Z")
        self.prices.set("AAA", 25, [[ago(1), 4.0]])
        p = self.service.state()["positions"][0]
        self.assertAlmostEqual(p["qty"], 20)
        self.assertAlmostEqual(p["value"], 500)

    def alpaca(self):
        stub = AlpacaStub()
        self.service.broker = AlpacaBroker("alpaca-paper", "k", "s", self.prices, client=stub)
        return stub

    def test_alpaca_fill_and_whole_shares(self):
        stub = self.alpaca()
        self.follow(amount=175)
        self.source.add("1", [trade(), trade("BBB")])
        self.sync()
        self.assertEqual({o["symbol"]: (o.get("notional"), o.get("qty")) for o in stub.sent},
                         {"AAA": ("175.00", None), "BBB": (None, "3.000000000")})
        for o in stub.orders.values():
            o.update(status="filled", filled_qty="2", filled_avg_price="87.5")
        self.service.reconcile()
        self.assertEqual({p["ticker"]: p["qty"] for p in self.service.state()["positions"]}, {"AAA": 2, "BBB": 2})

    def test_alpaca_lost_reply_is_never_resent(self):
        stub = self.alpaca()
        self.follow()
        stub.fail = "reply lost"
        self.source.add("1", [trade()])
        self.sync()
        self.assertEqual(self.db.one("SELECT status FROM orders")["status"], "submitting")
        stub.fail = None
        self.sync()
        self.assertEqual((len(stub.sent), self.db.one("SELECT status FROM orders")["status"]), (1, "open"))

    def test_alpaca_order_that_never_arrived_goes_back_to_the_queue(self):
        stub = self.alpaca()
        self.follow(mode="manual")
        self.source.add("1", [trade()])
        self.sync()
        stub.fail = "lost before arrival"
        self.service.approve(1)
        self.service.reconcile()
        self.assertEqual(self.signals(), [("AAA", "buy", "pending", "Alpaca never received this order")])

    def test_live_needs_explicit_permission(self):
        env = {"COPYTRADER_BROKER": "alpaca-live", "ALPACA_KEY_ID": "k", "ALPACA_SECRET_KEY": "s"}
        with self.assertRaises(SystemExit):
            from_env(env, self.db, self.prices)
        self.assertTrue(from_env({**env, "COPYTRADER_ALLOW_LIVE": "yes"}, self.db, self.prices).live)

    def test_server_refuses_other_origins(self):
        server = make_server(self.service, 0)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        url = f"http://127.0.0.1:{server.server_address[1]}/api/"

        def status(path, headers=None, data=None):
            try:
                with urllib.request.urlopen(urllib.request.Request(url + path, data, headers or {})) as r:
                    return r.status
            except urllib.error.HTTPError as e:
                e.close()
                return e.code
        self.assertEqual(status("state"), 200)
        self.assertEqual(status("state", {"Host": "evil.example"}), 403)
        self.assertEqual(status("sync", {"Origin": "http://evil.example", "Content-Type": "application/json"}, b"{}"), 403)
        self.assertEqual(status("sync", {"Content-Type": "text/plain"}, b"{}"), 400)
        self.assertEqual(status("sync", {"Content-Type": "application/json"}, b"{}"), 200)

    def test_phone_needs_key(self):
        server = make_server(self.service, 0, "sekret")
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        port = server.server_address[1]

        def get(path, headers, source="127.0.0.2", method="GET", body=None):
            c = http.client.HTTPConnection("127.0.0.1", port, source_address=(source, 0))
            try:
                c.request(method, path, body, headers)
                r = c.getresponse()
                r.read()
                return r.status, r.getheader("Set-Cookie")
            finally:
                c.close()
        # Another device, even when it claims the loopback Host.
        for host in ("192.168.1.5:%d" % port, "127.0.0.1:%d" % port):
            for path in ("/", "/api/state", "/api/phone", "/phone.svg", "/manifest.json", "/?key=wrong"):
                self.assertEqual(get(path, {"Host": host})[0], 403, (host, path))
        phone = {"Host": f"192.168.1.5:{port}"}
        self.assertEqual(get("/api/state", {**phone, "Cookie": "copytrader_key=wrong"})[0], 403)
        status, cookie = get("/?key=sekret", phone)
        self.assertEqual(status, 303)
        phone["Cookie"] = cookie.split(";")[0]
        self.assertEqual(get("/api/state", phone)[0], 200)
        post = {**phone, "Content-Type": "application/json"}
        self.assertEqual(get("/api/sync", {**post, "Origin": f"http://192.168.1.5:{port}"}, method="POST", body="{}")[0], 200)
        self.assertEqual(get("/api/sync", {**post, "Origin": "http://evil.example"}, method="POST", body="{}")[0], 403)
        # The computer itself needs no key.
        self.assertEqual(get("/api/state", {"Host": f"127.0.0.1:{port}"}, "127.0.0.1")[0], 200)


if __name__ == "__main__":
    unittest.main()
