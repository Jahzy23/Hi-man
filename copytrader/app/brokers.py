"""Order execution. A broker call returns an update for the order row:
status open|filled|failed, filled_qty, filled_price, error.
UnknownOutcome means the order may or may not exist and must be reconciled, never resent."""
import json
import math
import urllib.parse

from .web import Client, HttpError
from .prices import PriceError


class UnknownOutcome(Exception):
    pass


class PaperBroker:
    """Built-in simulator: fills at the last quoted price, no fees or slippage."""
    name, label, live = "paper", "Built-in paper account", False
    STARTING_CASH = 100_000.0

    def __init__(self, db, prices):
        self.db, self.prices = db, prices

    def cash(self):
        row = self.db.one("SELECT COALESCE(SUM(CASE side WHEN 'buy' THEN -1 ELSE 1 END*filled_qty*filled_price),0) x "
                          "FROM orders WHERE broker='paper' AND status='filled'")
        return self.STARTING_CASH + row["x"]

    def account(self):
        return {"cash": self.cash(), "equity": None}

    def submit(self, order):
        try:
            price = self.prices.quote(order["ticker"])
        except PriceError as e:
            return {"status": "failed", "error": str(e)}
        qty = order["qty"] if order["side"] == "sell" else order["notional"] / price
        return {"status": "filled", "filled_qty": qty, "filled_price": price}

    def lookup(self, order):
        # Submitting is local, so an unfinished row means the process died before filling it.
        return {"status": "failed", "error": "interrupted before it was filled"}


class AlpacaBroker:
    HOSTS = {"alpaca-paper": "https://paper-api.alpaca.markets", "alpaca-live": "https://api.alpaca.markets"}
    FAILED = {"canceled", "expired", "rejected", "suspended"}

    def __init__(self, name, key, secret, prices, client=None):
        self.name, self.live = name, name == "alpaca-live"
        self.label = "Alpaca LIVE account" if self.live else "Alpaca paper account"
        self.base = self.HOSTS[name]
        self.headers = {"APCA-API-KEY-ID": key, "APCA-API-SECRET-KEY": secret,
                        "Content-Type": "application/json"}
        self.prices = prices
        self.client = client or Client()

    def _call(self, path, body=None):
        data = json.dumps(body).encode() if body is not None else None
        return self.client.json(self.base + path, data=data, headers=self.headers, timeout=20)

    def account(self):
        a = self._call("/v2/account")
        return {"cash": float(a["cash"]), "equity": float(a["equity"])}

    def submit(self, order):
        body = {"symbol": order["ticker"], "side": order["side"], "type": "market",
                "time_in_force": "day", "client_order_id": order["client_id"]}
        try:
            asset = self._call("/v2/assets/" + urllib.parse.quote(order["ticker"]))
            if not asset["tradable"]:
                return {"status": "failed", "error": "not tradable at Alpaca"}
            if order["side"] == "sell":
                qty = order["qty"] if asset["fractionable"] else math.floor(order["qty"] + 1e-9)
            elif asset["fractionable"]:
                qty, body["notional"] = None, f"{order['notional']:.2f}"
            else:
                qty = math.floor(order["notional"] / self.prices.quote(order["ticker"]))
            if qty is not None:
                if qty <= 0:
                    return {"status": "failed", "error": "only whole shares trade and the size is below one share"}
                body["qty"] = f"{math.floor(qty * 1e9) / 1e9:.9f}"
        except (HttpError, PriceError) as e:
            return {"status": "failed", "error": str(e)}
        try:
            return self._update(self._call("/v2/orders", body))
        except HttpError as e:
            if e.status is not None and e.status < 500:
                return {"status": "failed", "error": str(e)}
            raise UnknownOutcome(str(e)) from None

    def lookup(self, order):
        try:
            return self._update(self._call("/v2/orders:by_client_order_id?client_order_id="
                                           + urllib.parse.quote(order["client_id"])))
        except HttpError as e:
            if e.status == 404:
                return {"status": "failed", "error": "Alpaca never received this order"}
            raise UnknownOutcome(str(e)) from None

    def _update(self, o):
        qty = float(o.get("filled_qty") or 0)
        out = {"status": "open", "filled_qty": qty,
               "filled_price": float(o["filled_avg_price"]) if o.get("filled_avg_price") else None}
        if o["status"] == "filled" or (o["status"] in self.FAILED and qty > 0):
            out["status"] = "filled"
        elif o["status"] in self.FAILED:
            out.update(status="failed", error=f"Alpaca: {o['status']}")
        return out


def from_env(env, db, prices):
    name = env.get("COPYTRADER_BROKER", "paper")
    if name == "paper":
        return PaperBroker(db, prices)
    if name not in AlpacaBroker.HOSTS:
        raise SystemExit(f"COPYTRADER_BROKER must be paper, alpaca-paper or alpaca-live, not {name!r}")
    key, secret = env.get("ALPACA_KEY_ID"), env.get("ALPACA_SECRET_KEY")
    if not key or not secret:
        raise SystemExit(f"{name} needs ALPACA_KEY_ID and ALPACA_SECRET_KEY")
    if name == "alpaca-live" and env.get("COPYTRADER_ALLOW_LIVE") != "yes":
        raise SystemExit("alpaca-live places real orders. Set COPYTRADER_ALLOW_LIVE=yes to allow it.")
    return AlpacaBroker(name, key, secret, prices)
