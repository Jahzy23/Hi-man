"""Daily adjusted closes, splits and last price from Yahoo's chart endpoint, cached in SQLite."""
import datetime as dt
import json
import time
import urllib.parse

from .web import Client, HttpError

URL = "https://query1.finance.yahoo.com/v8/finance/chart/{}?range=5y&interval=1d&events=split"
HISTORY_TTL = 12 * 3600
QUOTE_TTL = 5 * 60
MAX_QUOTE_AGE = 7 * 86400  # older than any holiday weekend: halted or delisted


class PriceError(Exception):
    pass


def parse_chart(payload):
    result = ((payload or {}).get("chart") or {}).get("result") or []
    if not result:
        raise PriceError("no price data for this ticker")
    r = result[0]
    offset = r["meta"].get("gmtoffset", 0)

    def day(ts):
        return dt.datetime.fromtimestamp(ts + offset, dt.timezone.utc).date().isoformat()

    quote = r["indicators"]["quote"][0].get("close") or []
    adj = (r["indicators"].get("adjclose") or [{}])[0].get("adjclose") or quote
    by_day = {day(ts): c for ts, c in zip(r.get("timestamp") or [], adj) if c and c > 0}
    splits = [[day(s["date"]), s["numerator"] / s["denominator"]]
              for s in (r.get("events") or {}).get("splits", {}).values() if s["denominator"]]
    last = r["meta"].get("regularMarketPrice")
    if not by_day or not last or last <= 0:
        raise PriceError("no price data for this ticker")
    days = sorted(by_day)
    return [days, [by_day[d] for d in days]], sorted(splits), last, r["meta"]["regularMarketTime"]


class Prices:
    def __init__(self, db, client=None):
        self.db = db
        self.client = client or Client(min_interval=0.35)

    def refresh(self, ticker, ttl):
        row = self.db.one("SELECT fetched FROM prices WHERE ticker=?", ticker)
        if row and time.time() - row["fetched"] < ttl:
            return
        symbol = urllib.parse.quote(ticker.replace(".", "-"))
        try:
            series, splits, last, last_time = parse_chart(self.client.json(URL.format(symbol)))
        except (PriceError, HttpError) as e:
            # Keep older data; only an unknown ticker is remembered as failed.
            if isinstance(e, PriceError) or e.status == 404:
                self.db.run("INSERT INTO prices(ticker,fetched,error) VALUES(?,?,?) ON CONFLICT(ticker) "
                            "DO UPDATE SET fetched=excluded.fetched, error=excluded.error",
                            ticker, time.time(), "no price data for this ticker")
            raise PriceError(f"{ticker}: {e}") from None
        self.db.run("REPLACE INTO prices(ticker,series,splits,last,last_time,fetched) VALUES(?,?,?,?,?,?)",
                    ticker, json.dumps(series), json.dumps(splits), last, last_time, time.time())

    def quote(self, ticker):
        """Fresh price for placing an order; raises PriceError instead of returning a stale one."""
        self.refresh(ticker, QUOTE_TTL)
        row = self.db.one("SELECT last,last_time,error FROM prices WHERE ticker=?", ticker)
        if row["error"] or not row["last"]:
            raise PriceError(f"{ticker}: no price data for this ticker")
        if time.time() - row["last_time"] > MAX_QUOTE_AGE:
            raise PriceError(f"{ticker}: last trade is over a week old, possibly halted or delisted")
        return row["last"]

    def cached(self, tickers):
        out = {}
        for t in set(tickers):
            row = self.db.one("SELECT series,splits,last FROM prices WHERE ticker=? AND series IS NOT NULL", t)
            if row:
                out[t] = {"series": json.loads(row["series"]), "splits": json.loads(row["splits"]),
                          "last": row["last"]}
        return out
