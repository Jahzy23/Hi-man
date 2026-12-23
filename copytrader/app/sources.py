"""Official disclosure sources. Each has index(since) -> filings and fetch(filing, report) -> (trades, note);
report(text) shows progress inside a long filing."""
import datetime as dt
import difflib
import html
import html.parser
import io
import json
import re
import urllib.parse
import xml.etree.ElementTree as ET
import zipfile

import pypdfium2

from . import ocr, pdf
from .web import HttpError

BRACKETS = [(1_001, 15_000), (15_001, 50_000), (50_001, 100_000), (100_001, 250_000), (250_001, 500_000),
            (500_001, 1_000_000), (1_000_001, 5_000_000), (5_000_001, 25_000_000), (25_000_001, 50_000_000)]
TICKER = re.compile(r"[A-Z][A-Z0-9]{0,5}(?:[./-][A-Z]{1,2})?")


class Unreadable(Exception):
    """The document can't be turned into trades; retrying won't help."""


def iso_date(text):
    m = re.fullmatch(r"(\d{1,2})/(\d{1,2})/(\d{4})", text.strip())
    if not m:
        return None
    try:
        return dt.date(int(m[3]), int(m[1]), int(m[2])).isoformat()
    except ValueError:
        return None


def amount_range(text):
    values = [int(float(v.replace(",", ""))) for v in re.findall(r"\$\s*(\d[\d,]*(?:\.\d+)?)", text)]
    if not values:
        return None, None
    if len(values) > 1:
        return values[0], values[1]
    return values[0], None if "over" in text.lower() else values[0]


def clean_ticker(text):
    text = text.strip().upper()
    return re.sub("[/-]", ".", text) if TICKER.fullmatch(text) else None


def option_kind(text):
    kinds = {k for k in ("call", "put") if re.search(rf"\b{k}s?\b", text, re.I)}
    return kinds.pop() if len(kinds) == 1 else None


# ---- House of Representatives ------------------------------------------------------------
class House:
    key, label = "house", "House"
    BASE = "https://disclosures-clerk.house.gov/public_disc"
    ANCHOR = re.compile(r"(P|S \(partial\)|S|E) (\d\d/\d\d/\d{4}) (\d\d/\d\d/\d{4}) (.*)")
    LABEL = re.compile(r"(F S|S O|D|L|C) ?: ?(.*)")

    def __init__(self, client):
        self.client = client

    def index(self, since):
        out = []
        for year in range(int(since[:4]), dt.date.today().year + 1):
            try:
                data, _ = self.client.request(f"{self.BASE}/financial-pdfs/{year}FD.zip")
            except HttpError as e:
                if e.status == 404 and out:  # the new year's file appears a few days into January
                    continue
                raise
            try:
                with zipfile.ZipFile(io.BytesIO(data)) as z:
                    root = ET.fromstring(z.read(f"{year}FD.xml"))
            except (zipfile.BadZipFile, KeyError, ET.ParseError) as e:
                raise Unreadable(f"{year} index is damaged: {e}") from None
            for m in root:
                filed = iso_date(m.findtext("FilingDate") or "")
                doc = m.findtext("DocID") or ""
                if m.findtext("FilingType") != "P" or not filed or filed < since or not doc.isdigit():
                    continue
                name = " ".join(filter(None, (m.findtext("First"), m.findtext("Last"), m.findtext("Suffix"))))
                out.append({"id": doc, "name": " ".join(name.split()), "detail": m.findtext("StateDst") or "",
                            "filed_date": filed, "url": f"{self.BASE}/ptr-pdfs/{year}/{doc}.pdf"})
        return out

    def fetch(self, filing, report):
        data, _ = self.client.request(filing["url"])
        return self.parse(data), ""

    @classmethod
    def parse(cls, data):
        try:
            pages = pdf.pages(data)
        except pypdfium2.PdfiumError as e:
            raise Unreadable(f"damaged PDF: {e}") from None
        if sum(len(p) for p in pages) < 10:
            raise Unreadable("filed on paper; the scan has no text to read")
        rows, row, field = [], None, "asset"
        for lines in pages:
            header = next((i for i, (_, parts) in enumerate(lines) if pdf.join(parts).endswith("$200?")), None)
            for _, parts in lines[header + 1 if header is not None else 0:]:
                if pdf.join(parts).startswith("* For the complete list"):
                    row = None
                    break
                left, right = pdf.join(parts, 100, 255), pdf.join(parts, 255)
                if m := cls.ANCHOR.match(right):
                    row = {"type": m[1], "date": m[2], "amount": m[4], "owner": pdf.join(parts, 60, 100),
                           "asset": left, "status": "", "comment": ""}
                    rows.append(row)
                    field = "asset"
                    continue
                if row is None:
                    continue
                full = pdf.join(parts, 100)
                if m := cls.LABEL.match(full):
                    field = {"F S": "status", "D": "comment", "C": "comment"}.get(m[1], "other")
                    row[field] = (row.get(field, "") + " " + m[2]).strip()
                elif field == "asset":
                    row["asset"] = f"{row['asset']} {left}".strip()
                    row["amount"] = f"{row['amount']} {right}".strip()
                else:
                    row[field] = f"{row.get(field, '')} {full}".strip()
        if not rows:
            raise Unreadable("no transactions found in the document")
        return [t for t in map(cls._trade, rows) if t]

    @staticmethod
    def _trade(r):
        if "deleted" in r["status"].lower():
            return None
        code = re.findall(r"\[([A-Z0-9]{2})\]", r["asset"])
        code = code[-1] if code else ""
        symbols = [s for s in map(clean_ticker, re.findall(r"\(([^()]*)\)", r["asset"])) if s]
        ticker = symbols[-1] if symbols else None
        lo, hi = amount_range(r["amount"])
        kind = "other"
        if code == "OP":
            kind = "option"
        elif ticker and (code in ("ST", "EF") or re.search(r"\d shares\b", r["comment"])
                         or re.search(r"\bETF\b", r["asset"])):
            kind = "stock"
        date = iso_date(r["date"])
        if not date:
            return None
        return {"ticker": ticker, "asset": re.sub(r"\s*\[[A-Z0-9]{2}\]", "", r["asset"]), "asset_type": kind,
                "option_type": option_kind(r["comment"]) if kind == "option" else None,
                "side": {"P": "buy", "E": "exchange"}.get(r["type"], "sell"),
                "extent": {"S": "full", "S (partial)": "partial"}.get(r["type"], "unknown"),
                "owner": {"SP": "Spouse", "JT": "Joint", "DC": "Child"}.get(r["owner"], "Self"),
                "trade_date": date, "amount_lo": lo, "amount_hi": hi, "comment": r["comment"]}


# ---- Senate --------------------------------------------------------------------------------
class _Table(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.rows, self.cell = [], None

    def handle_starttag(self, tag, attrs):
        if tag == "tr":
            self.rows.append([])
        elif tag == "td" and self.rows:
            self.cell = []

    def handle_endtag(self, tag):
        if tag == "td" and self.cell is not None:
            self.rows[-1].append(" ".join(" ".join(self.cell).split()))
            self.cell = None

    def handle_data(self, data):
        if self.cell is not None:
            self.cell.append(data)


class Senate:
    key, label = "senate", "Senate"
    BASE = "https://efdsearch.senate.gov"

    def __init__(self, client):
        self.client = client

    def _accept_terms(self):
        """The search needs a session that accepted the site's use restrictions."""
        page, _ = self.client.request(f"{self.BASE}/search/home/")
        m = re.search(rb'csrfmiddlewaretoken" value="([^"]+)', page)
        if not m:
            raise Unreadable("the search page changed; no session token found")
        body = urllib.parse.urlencode({"csrfmiddlewaretoken": m[1].decode(), "prohibition_agreement": "1"}).encode()
        _, url = self.client.request(f"{self.BASE}/search/home/", data=body,
                                     headers={"Referer": f"{self.BASE}/search/home/"})
        if url.rstrip("/").endswith("/home"):
            raise Unreadable("the site did not accept the session")

    def index(self, since):
        self._accept_terms()
        y, m, d = since.split("-")
        out, start = [], 0
        while True:
            token = next(c.value for c in self.client.jar if c.name == "csrftoken")
            body = urllib.parse.urlencode({
                "draw": 1, "start": start, "length": 100, "report_types": "[11]", "filer_types": "[]",
                "submitted_start_date": f"{m}/{d}/{y} 00:00:00", "submitted_end_date": "", "candidate_state": "",
                "senator_state": "", "office_id": "", "first_name": "", "last_name": ""}).encode()
            page = self.client.json(f"{self.BASE}/search/report/data/", data=body,
                                    headers={"Referer": f"{self.BASE}/search/", "X-CSRFToken": token})
            for first, last, _, link, filed in page["data"]:
                m2 = re.search(r'href="(/search/view/(ptr|paper)/([0-9a-f-]{36})/)"', link)
                filed = iso_date(filed)
                if m2 and filed:
                    out.append({"id": m2[3], "name": " ".join(f"{first} {last}".split()).title(),
                                "filed_date": filed, "url": self.BASE + m2[1]})
            start += len(page["data"])
            if not page["data"] or start >= page["recordsFiltered"]:
                return out

    def fetch(self, filing, report):
        if "/paper/" in filing["url"]:
            raise Unreadable("filed on paper; only page images are published")
        page, url = self.client.request(filing["url"])
        if "/home" in url:
            self._accept_terms()
            page, url = self.client.request(filing["url"])
        return self.parse(page.decode("utf-8", "replace")), ""

    @staticmethod
    def parse(page):
        table = _Table()
        table.feed(page)
        rows = [r for r in table.rows if len(r) == 9]
        if not rows:
            raise Unreadable("no transactions found in the document")
        out = []
        for _, date, owner, ticker, asset, asset_type, kind, amount, comment in rows:
            date = iso_date(date)
            if not date:
                continue
            ticker = clean_ticker(ticker)
            lo, hi = amount_range(amount)
            is_option = asset_type == "Stock Option"
            out.append({
                "ticker": ticker, "asset": asset,
                "asset_type": "option" if is_option else
                              "stock" if ticker and asset_type in ("Stock", "Other Securities") else "other",
                "option_type": option_kind(f"{asset} {comment}") if is_option else None,
                "side": "buy" if kind == "Purchase" else "sell" if kind.startswith("Sale") else "exchange",
                "extent": "full" if "Full" in kind else "partial" if "Partial" in kind else "unknown",
                "owner": owner, "trade_date": date, "amount_lo": lo, "amount_hi": hi,
                "comment": "" if comment == "--" else comment})
        return out


# ---- President (Office of Government Ethics, Form 278-T) -------------------------------------
def scan_date(text, filed):
    """Trade date from a scan; None unless it is a real date in the 400 days before publication."""
    day = iso_date(re.sub(r"[^\d/]", "", text))
    if day and 0 <= (dt.date.fromisoformat(filed) - dt.date.fromisoformat(day)).days <= 400:
        return day
    return None


def scan_side(text):
    word = re.sub(r"[^a-z]", "", text.lower())
    for side, name in (("buy", "purchase"), ("sell", "sale"), ("exchange", "exchange")):
        if difflib.SequenceMatcher(None, word, name).ratio() >= 0.75:
            return side
    return None


def scan_amount(text):
    """Only the form's fixed brackets are possible, so the digits must spell exactly one of them."""
    # The Yes/No column before it is sometimes read with a digit in it, as in "y0s".
    digits = re.sub(r"\D", "", re.sub(r"^\s*(y\w\w|n\w)\s*(?=[$S\d])", "", text, flags=re.I))
    for lo, hi in BRACKETS:
        if digits == f"{lo}{hi}":
            return lo, hi
    return (50_000_001, None) if digits == "50000000" else (None, None)


class President:
    key, label = "oge", "White House"
    API = "https://extapps2.oge.gov/201/Presiden.nsf/API.xsp/v3/rest"
    LINK = re.compile(r"href='(https://extapps2\.oge\.gov/[^']+/([0-9A-F]{32})/\$FILE/[^']+)'[^>]*>278 Transaction<")
    DATE = re.compile(r"\d{1,2}/\d{1,2}/20\d\d")
    BOND = re.compile(r"\d\s*%|\bdue\b|\bB/E\b|\bNTS?\b|\bNOTES?\b|\bPERP\b|\bPFD\b|\bPREFERRED\b", re.I)
    REMARKS = re.compile(r"\b(UN)?SOLICITED\b.*|\bDISCRETIONARY\b.*", re.I)

    def __init__(self, client, names):
        self.client, self.names = client, names

    def index(self, since):
        q = {"draw": 1, "start": 0, "length": 200, "order[0][column]": 0, "order[0][dir]": "desc"}
        for i, column in enumerate(("docDate", "title", "type", "name", "agency", "level")):
            q[f"columns[{i}][data]"] = column
            q[f"columns[{i}][searchable]"] = q[f"columns[{i}][orderable]"] = "true"
            q[f"columns[{i}][search][value]"] = "Trump, Donald J" if column == "name" else ""
        page = self.client.json(f"{self.API}?{urllib.parse.urlencode(q)}")
        out = []
        for r in page["data"]:
            m = self.LINK.search(r["type"])
            # docDate is when the report went public, often weeks after it was signed.
            if m and r["name"] == "Trump, Donald J" and r["docDate"][:10] >= since:
                out.append({"id": m[2], "name": "Donald J. Trump", "detail": "President",
                            "filed_date": r["docDate"][:10],
                            "url": urllib.parse.quote(html.unescape(m[1]), safe=":/$%+()")})
        return out

    def fetch(self, filing, report):
        data, _ = self.client.request(filing["url"], timeout=180)
        self.names.load()
        try:
            pages, count = [], ocr.page_count(data)
            for i in range(count):
                report(f"page {i + 1} of {count}")
                pages.append(ocr.read(data, i))
        except pypdfium2.PdfiumError as e:
            raise Unreadable(f"damaged PDF: {e}") from None
        return self.parse(pages, filing["filed_date"], self.names.resolve)

    @classmethod
    def parse(cls, pages, filed, resolve):
        """pages: ocr.read() output. Rows missing a certain name, side, date or amount are dropped and counted."""
        trades, bad, unmatched = [], 0, 0
        for runs in pages:
            for x0, x1, y, text in runs:
                if not cls.DATE.fullmatch(text.replace(" ", "")) or x0 < 400:
                    continue
                row = sorted(r for r in runs if abs(r[2] - y) <= 6)
                left = [r for r in row if r[1] <= x0 + 4 and r[0] < x0]
                sides = [r for r in left if r[0] > x0 - 110 and scan_side(r[3])]
                if not sides and left and left[-1][1] >= x0 - 45:
                    # A long description can run into the side column and be read as one piece with it.
                    start, end, _, whole = left[-1]
                    text_part, _, word = whole.rpartition(" ")
                    if text_part and scan_side(word):
                        sides = [(end - 1, end, y, word)]
                        left = left[:-1] + [(start, end - 5, y, text_part)]
                date, (lo, hi) = scan_date(text, filed), scan_amount(" ".join(r[3] for r in row if r[0] >= x1 - 4))
                # Column one is the row number; it can be glued to the name.
                name = " ".join(r[3] for r in left if not sides or r[0] < sides[-1][0] - 4)
                name = cls.REMARKS.sub("", re.sub(r"^\d{1,4}\s+", "", name)).strip()
                if not (sides and date and lo and re.search(r"[A-Za-z]{2}", name)):
                    bad += 1
                    continue
                bond = cls.BOND.search(name)
                ticker = None if bond else resolve(name)
                unmatched += not bond and ticker is None
                trades.append({"ticker": ticker, "asset": name, "asset_type": "stock" if ticker else "other",
                               "option_type": None, "side": scan_side(sides[-1][3]), "extent": "unknown", "owner": "",
                               "trade_date": date, "amount_lo": lo, "amount_hi": hi, "comment": ""})
        if not trades:
            raise Unreadable("no transaction could be read from the scan")
        return trades, (f"Scanned document: {len(trades)} rows read, {bad} dropped as unclear, "
                        f"{unmatched} names without a certain ticker")
