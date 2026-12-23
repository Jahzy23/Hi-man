"""Copy logic as pure functions: no network, no database."""
import bisect
import datetime as dt
import re

PARTIAL_FRACTION = 0.5  # disclosures never say how much of a position a partial sale was


def midpoint(trade):
    lo, hi = trade["amount_lo"], trade["amount_hi"]
    if lo is None:
        return 0.0
    return (lo + hi) / 2 if hi is not None else float(lo)


def direction(trade, calls_as_stock):
    """'buy', 'sell', or None when the trade can't be mirrored with shares."""
    if not trade["ticker"] or trade["side"] not in ("buy", "sell"):
        return None
    text = trade["comment"].lower()
    if trade["side"] == "sell" and re.search(r"\b(contribut|donat|gift)", text):
        return None  # shares given away are reported as sales but say nothing about the market
    if trade["asset_type"] == "stock":
        # Exercising calls turns options already copied as shares into shares: not new exposure.
        if calls_as_stock and trade["side"] == "buy" and "exercis" in text:
            return None
        return trade["side"]
    if trade["asset_type"] == "option" and trade["option_type"] == "call" and calls_as_stock:
        if "exercis" in text or "expired" in text:
            return None
        return trade["side"]
    return None


def net_filing(trades, calls_as_stock):
    """Collapse one filing's trades into at most one action per ticker."""
    groups = {}
    for t in trades:
        side = direction(t, calls_as_stock)
        if side:
            groups.setdefault(t["ticker"], []).append((side, t))
    actions = []
    for ticker, rows in sorted(groups.items()):
        net = sum(midpoint(t) * (1 if s == "buy" else -1) for s, t in rows)
        sides = {s for s, _ in rows}
        if len(sides) == 2 and net == 0:
            continue
        side = ("buy" if net > 0 else "sell") if len(sides) == 2 else sides.pop()
        full = side == "sell" and all(s == "sell" for s, _ in rows) and any(
            t["extent"] == "full" for _, t in rows)
        actions.append({
            "ticker": ticker, "side": side,
            "fraction": 1.0 if side == "buy" or full else PARTIAL_FRACTION,
            "disclosed_mid": abs(net),
            "trade_date": max(t["trade_date"] for _, t in rows),
            "filed_date": max(t["filed_date"] for _, t in rows)})
    return actions


def buy_size(follow, disclosed_mid, settings, position_value, spent_today, cash):
    """Dollars to spend, and the limit that reduced it ('' when none did)."""
    want = follow["amount"] if follow["sizing"] == "fixed" else disclosed_mid * follow["amount"] / 100
    limits = [("max order size", settings["max_order"]),
              ("max position size", settings["max_position"] - position_value),
              ("daily spending limit", settings["max_daily"] - spent_today),
              ("available cash", cash)]
    reason, cap = min(limits, key=lambda x: x[1])
    if want <= cap:
        return round(want, 2), ""
    return max(0.0, int(cap * 100) / 100), reason


def split_factor(splits, since):
    factor = 1.0
    for day, ratio in splits:
        if day > since:
            factor *= ratio
    return factor


def replay(actions, prices, benchmark, date_field, stake=1000.0):
    """Buy `stake` of each bought ticker, mirror sales, and put the same cash into the benchmark.

    prices / benchmark: ([days], [adjusted closes]). Orders fill at the first close AFTER
    `filed_date` (the filing may land after the bell), or on the trade date itself.
    Returns None when nothing could be priced.
    """
    days, bench = benchmark
    lots, events, buys, skipped = {}, [], 0, 0
    for a in sorted(actions, key=lambda a: (a[date_field], a["side"] == "buy")):
        series = prices.get(a["ticker"])
        find = bisect.bisect_right if date_field == "filed_date" else bisect.bisect_left
        i = find(days, a[date_field])
        if a["side"] == "sell" and a["ticker"] not in lots:
            continue
        if not series or i >= len(days):
            skipped += a["side"] == "buy"
            continue
        j = bisect.bisect_left(series[0], days[i])
        # A series that starts long after the trade is a reused ticker, not this company.
        if j >= len(series[0]) or _gap(days[i], series[0][j]) > 7:
            skipped += a["side"] == "buy"
            continue
        i = bisect.bisect_left(days, series[0][j])
        if i >= len(days):
            skipped += a["side"] == "buy"
            continue
        price = series[1][j]
        lot = lots.setdefault(a["ticker"], [0.0, 0.0])
        if a["side"] == "buy":
            dq, db, buys = stake / price, stake / bench[i], buys + 1
        else:
            dq, db = -lot[0] * a["fraction"], -lot[1] * a["fraction"]
        lot[0] += dq
        lot[1] += db
        events.append((i, a["ticker"], dq, db, price))
    if not buys:
        return None
    events.sort(key=lambda e: e[0])
    held, units, copy_cash, bench_cash = {}, 0.0, 0.0, 0.0
    curve, k = [], 0
    for i in range(events[0][0], len(days)):
        while k < len(events) and events[k][0] == i:
            _, ticker, dq, db, price = events[k]
            held[ticker] = held.get(ticker, 0.0) + dq
            units += db
            copy_cash -= dq * price
            bench_cash -= db * bench[i]
            k += 1
        value = sum(q * _at(prices[t], days[i]) for t, q in held.items() if q > 1e-12)
        curve.append((days[i], round(copy_cash + value, 2), round(bench_cash + units * bench[i], 2)))
    invested = buys * stake
    return {"buys": buys, "unpriced": skipped, "invested": invested, "curve": curve,
            "return": curve[-1][1] / invested, "benchmark": curve[-1][2] / invested}


def _at(series, day):
    return series[1][max(0, bisect.bisect_right(series[0], day) - 1)]


def _gap(a, b):
    return abs((dt.date.fromisoformat(b) - dt.date.fromisoformat(a)).days)
