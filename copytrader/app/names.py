"""Company name -> ticker, for filings that list names only (Trump's Form 278-T scans).

Prefers no answer over a wrong one: a name that fits several listings resolves to None.
"""
import json
import os
import re
import time
import urllib.parse

from .web import HttpError

LISTINGS = "https://raw.githubusercontent.com/rreichel3/US-Stock-Symbols/main/{0}/{0}_full_tickers.json"
SEARCH = "https://query1.finance.yahoo.com/v1/finance/search?quotesCount=8&newsCount=0&q="
US_EXCHANGES = {"NMS", "NYQ", "PCX", "NGM", "NCM", "ASE", "BTS"}
ALIASES = {"IBM CORP": "INTERNATIONAL BUSINESS MACHINES CORP"}
EXCHANGES = ("nasdaq", "nyse", "amex")
CACHE_TTL = 7 * 86400

# Brokerage shorthand and the full word reduce to one form; '' drops the word.
WORDS = {w: short for short, words in {
    "": "INC INCORPORATED CORP CORPORATION CO COMPANY COMPANIES COS LTD LIMITED PLC LLC LP NV SA AG SE THE COM COMMON "
        "STOCK STK SHARES SHARE SHS SH ORDINARY ORD NEW DEL DE CAP CAPITAL ADR ADS AMERICAN_DEPOSITARY REIT F HOLDINGS "
        "HOLDING HLDGS HLDG HLDINGS HOLDINS GROUP GRP GP TRUST TR AND OF VOTING NON BENEFICIAL INTEREST PAR VALUE MD "
        "MARYLAND DELAWARE IRELAND OHIO OH MASS REGISTERED REG CLASS CL",
    "GENL": "GENERAL GEN GENL", "ELEC": "ELECTRIC ELEC ELECTRICAL", "ELECTR": "ELECTRONICS ELECTRS ELECTRONIC",
    "IND": "INDUSTRIES INDS IND INDUSTRIAL INDL", "PMT": "PAYMENTS PMTS PAYMENT", "LAB": "LABORATORIES LABS LAB LABORATORY",
    "FIN": "FINANCIAL FINL FIN FINANCE", "SVC": "SERVICES SVCS SERVICE SVC", "INTL": "INTERNATIONAL INTL",
    "MTR": "MOTORS MTRS MOTOR", "NATL": "NATIONAL NATL", "RESH": "RESEARCH RESH", "SYS": "SYSTEMS SYS SYSTEM",
    "TECH": "TECHNOLOGIES TECHNOLOGY TECH TECHS TECHNOL", "BK": "BANK BK BANKS", "BANC": "BANCORP BANCORPORATION BANCSHARES",
    "PHARM": "PHARMACEUTICALS PHARMACEUTICAL PHARMA PHARMS PHARM", "COMMUN": "COMMUNICATIONS COMMUNICATION COMMUNS COMMUN",
    "MGMT": "MANAGEMENT MGMT MGMNT", "PPTY": "PROPERTIES PPTYS PROPERTY PPTY", "PROD": "PRODUCTS PRODS PRODUCT PROD",
    "RLTY": "REALTY RLTY", "ENTMT": "ENTERTAINMENT ENTMT", "ENTERPR": "ENTERPRISES ENTERPRISE ENTPR",
    "INS": "INSURANCE INS", "HLTH": "HEALTH HLTH", "HLTHCR": "HEALTHCARE HLTHCARE", "PWR": "POWER PWR", "RES": "RESOURCES RES",
    "RESTR": "RESTAURANTS RESTAURANT", "SOLU": "SOLUTIONS SOLUTION", "SOFT": "SOFTWARE", "SEMI": "SEMICONDUCTOR SEMICONDUCTORS",
    "EQ": "EQUITIES EQUITY", "ESTATE": "ESTATE EST", "INFO": "INFORMATION INFO", "INSTR": "INSTRUMENTS INSTRS INSTRUMENT",
    "MATL": "MATERIALS MATLS", "MFG": "MANUFACTURING MFG", "CHEM": "CHEMICALS CHEMICAL CHEM",
    "AMER": "AMERICA AMER AMERICAN AMERN", "WTR": "WATER WTR WTRS", "WHSL": "WHOLESALE WHSL", "UTIL": "UTILITIES UTILS UTILITY", "MED": "MEDICAL MED",
    "MTG": "MORTGAGE MTG", "SEC": "SECURITY SEC SECURITIES", "MNG": "MINING MNG", "BROS": "BROTHERS BROS",
    "WSTN": "WESTERN WSTN", "UN": "UNION UN", "PAC": "PACIFIC PAC", "CMNTY": "COMMUNITIES CMNTYS COMMUNITY",
    "ED": "EDUCATION ED", "PETROL": "PETROLEUM PETE", "ST": "STATE STATES STS", "STORE": "STORES STORE STRS",
    "MTN": "MOUNTAIN MTN", "INFRA": "INFRASTRUCTURE INFRA INFRSTR", "AUTO": "AUTOMOTIVE", "PTS": "PARTS PTS", "RUBR": "RUBBER RUBR", "BR": "BRANDS BRAND", "MKT": "MARKETS MARKET MKTS", "DYN": "DYNAMICS DYNAMIC", "LN": "LINES LINE", "SCI": "SCIENCES SCIENCE",
    "THERA": "THERAPEUTICS THERA", "INV": "INVESTORS INVESTMENT INVESTMENTS INVT INVTS", "PTNR": "PARTNERS PARTNER PRTNRS",
    "ENGY": "ENERGY ENGY", "CTR": "CENTER CTR CENTERS", "GLBL": "GLOBAL GLBL", "WRLD": "WORLDWIDE WRLDWIDE",
    "MCH": "MACHINES MACHS MACHINE", "BUS": "BUSINESS BUS", "UTD": "UNITED UTD", "STHN": "SOUTHERN STHN", "ASSOC": "ASSOCIATES ASSOC",
}.items() for w in words.split()}

SKIP = re.compile(r"\b(warrants?|preferred|rights?|units?|notes?|debentures?|bonds?|subordinated|each representing|"
                  r"perpetual|convertible)\b|%", re.I)
CLASS = re.compile(r"\b(?:CLASS|CL|SER|SERIES)\s*([A-C1])\b|\bCL([A-C])\b")


def words(name):
    """(normalized words in order, share class or None)"""
    s = name.upper().replace("AMERICAN DEPOSITARY", "AMERICAN_DEPOSITARY").replace("'", "")
    s = re.sub(r"\(.*?\)", " ", s)
    s = re.sub(r"[^A-Z0-9_ ]", " ", s)
    s = re.sub(r"\b([A-Z]) (?=[A-Z]\b)", r"\1", s)  # "N V", "W R" -> "NV", "WR"
    s = re.sub(r"(?<=[A-Z]{3})(INC|CORP|COMPANY)\b", r" \1", s)  # scans lose this space
    s = re.sub(r"\s(I|IN|N|HL|HLD|COR|CORPO|GR|GRO|F)(?=\s*$|\s+CLASS\b)", " ", s)  # last word cut off
    s = re.sub(r"\b(O|MC) (?=[A-Z]{4})", r"\1", s)  # "O REILLY", "MC CORMICK"
    m = CLASS.search(s)
    share_class = (m[1] or m[2]) if m else None
    found = [WORDS.get(w, w) for w in CLASS.sub(" ", s).split()]
    return [w for w in found if w], share_class


def key(name):
    """(comparison key, share class or None). Brokers write "HENRY JACK", companies "Jack Henry": order is ignored."""
    found, share_class = words(name)
    return " ".join(sorted(set(found))), share_class


class Names:
    def __init__(self, client, cache_dir):
        self.client = client
        self.listings = os.path.join(cache_dir, "listings.json")
        self.answers_path = os.path.join(cache_dir, "names.json")
        self.index, self.answers = None, {}

    def load(self):
        fresh = os.path.exists(self.listings) and time.time() - os.path.getmtime(self.listings) < CACHE_TTL
        if self.index is not None and fresh:
            return
        if not fresh:
            try:
                rows = [[x["symbol"], x["name"]] for e in EXCHANGES for x in self.client.json(LISTINGS.format(e))]
                _write(self.listings, rows)
                _write(self.answers_path, {})  # companies rename and list; ask again weekly
            except HttpError:
                if not os.path.exists(self.listings):
                    raise
        if os.path.exists(self.answers_path):
            with open(self.answers_path, encoding="utf-8") as f:
                self.answers = json.load(f)
        with open(self.listings, encoding="utf-8") as f:
            self.build(json.load(f))

    def build(self, rows):
        self.index, self.ordered = {}, []
        for symbol, name in rows:
            symbol = re.sub("[/-]", ".", symbol.strip())
            if SKIP.search(name) or "^" in symbol:
                continue
            core, share_class = key(name)
            if core:
                share_class = share_class or (symbol.split(".")[1] if "." in symbol else None)
                self.index.setdefault(core, {})[symbol] = share_class
                self.ordered.append(("".join(words(name)[0]), core))

    def resolve(self, name):
        name = ALIASES.get(name.upper().strip(), name)
        core, share_class = key(name)
        if not core:
            return None
        hit = self.index.get(core)
        if not hit:
            # Broker names are cut at a fixed width: accept the only company that continues the text.
            start = "".join(words(name)[0])
            longer = {c for text, c in self.ordered if text.startswith(start)} if len(start) >= 12 else ()
            hit = self.index[next(iter(longer))] if len(longer) == 1 else None
        if hit:
            if len(hit) == 1:
                symbol, listed = next(iter(hit.items()))
                return None if share_class and listed and share_class != listed else symbol
            exact = [s for s, c in hit.items() if c == share_class]
            return exact[0] if len(exact) == 1 else None
        return self._search(name, core, share_class)

    def _search(self, name, core, share_class):
        """Funds and odd names: ask Yahoo, accept only a US result whose own name reduces to the same key."""
        cache_key = f"{core}|{share_class or ''}"
        if cache_key not in self.answers:
            try:
                found = self.client.json(SEARCH + urllib.parse.quote(name))
            except HttpError:
                return None
            symbols = set()
            for q in found.get("quotes", []):
                for label in filter(None, (q.get("longname"), q.get("shortname"))):
                    other, other_class = key(label)
                    if other == core and q.get("exchange") in US_EXCHANGES and q.get("quoteType") in ("EQUITY", "ETF") \
                            and not (share_class and other_class and share_class != other_class):
                        symbols.add(q["symbol"].replace("-", "."))
            self.answers[cache_key] = symbols.pop() if len(symbols) == 1 else None
            _write(self.answers_path, self.answers)
        return self.answers[cache_key]


def _write(path, value):
    with open(path + ".tmp", "w", encoding="utf-8") as f:
        json.dump(value, f)
    os.replace(path + ".tmp", path)
