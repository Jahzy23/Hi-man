"""SQLite storage. One connection per thread, WAL mode."""
import datetime as dt
import os
import sqlite3
import threading

SCHEMA = """
CREATE TABLE IF NOT EXISTS people(
  id INTEGER PRIMARY KEY, source TEXT NOT NULL, name TEXT NOT NULL, detail TEXT NOT NULL DEFAULT '',
  UNIQUE(source, name));
CREATE TABLE IF NOT EXISTS filings(
  id TEXT PRIMARY KEY, person_id INTEGER NOT NULL REFERENCES people(id),
  filed_date TEXT NOT NULL, url TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'pending',   -- pending | parsed | unreadable | error
  note TEXT NOT NULL DEFAULT '', attempts INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS trades(
  id INTEGER PRIMARY KEY, filing_id TEXT NOT NULL REFERENCES filings(id), seq INTEGER NOT NULL,
  person_id INTEGER NOT NULL REFERENCES people(id),
  ticker TEXT, asset TEXT NOT NULL, asset_type TEXT NOT NULL,   -- stock | option | other
  option_type TEXT,                                             -- call | put | NULL when not stated
  side TEXT NOT NULL,                                           -- buy | sell | exchange
  extent TEXT NOT NULL,                                         -- full | partial | unknown
  owner TEXT NOT NULL DEFAULT '', trade_date TEXT NOT NULL, filed_date TEXT NOT NULL,
  amount_lo INTEGER, amount_hi INTEGER, comment TEXT NOT NULL DEFAULT '',
  UNIQUE(filing_id, seq));
CREATE INDEX IF NOT EXISTS trades_person ON trades(person_id, filed_date);
CREATE TABLE IF NOT EXISTS follows(
  person_id INTEGER PRIMARY KEY REFERENCES people(id),
  mode TEXT NOT NULL, sizing TEXT NOT NULL, amount REAL NOT NULL,
  copy_sells INTEGER NOT NULL, calls_as_stock INTEGER NOT NULL, since TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS signals(
  id INTEGER PRIMARY KEY, filing_id TEXT NOT NULL REFERENCES filings(id), person_id INTEGER NOT NULL,
  ticker TEXT NOT NULL, side TEXT NOT NULL, fraction REAL NOT NULL, disclosed_mid REAL NOT NULL,
  trade_date TEXT NOT NULL, filed_date TEXT NOT NULL,
  status TEXT NOT NULL, reason TEXT NOT NULL DEFAULT '', created TEXT NOT NULL,
  UNIQUE(filing_id, ticker));
CREATE TABLE IF NOT EXISTS orders(
  id INTEGER PRIMARY KEY, client_id TEXT UNIQUE, broker TEXT NOT NULL,
  signal_id INTEGER REFERENCES signals(id), person_id INTEGER NOT NULL,
  ticker TEXT NOT NULL, side TEXT NOT NULL, notional REAL, qty REAL,
  status TEXT NOT NULL,                     -- submitting | open | filled | failed
  filled_qty REAL NOT NULL DEFAULT 0, filled_price REAL, error TEXT NOT NULL DEFAULT '',
  created TEXT NOT NULL, filled_at TEXT);
CREATE TABLE IF NOT EXISTS prices(
  ticker TEXT PRIMARY KEY, series TEXT, splits TEXT, last REAL, last_time INTEGER,
  fetched REAL NOT NULL, error TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL);
"""


def now():
    return dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


class Database:
    def __init__(self, path):
        self.path = path
        self._local = threading.local()
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        self.conn.execute("PRAGMA journal_mode=WAL")
        self.conn.executescript(SCHEMA)

    @property
    def conn(self):
        if not hasattr(self._local, "conn"):
            # isolation_level=None: every statement commits unless inside `with db.tx()`.
            c = sqlite3.connect(self.path, timeout=30, isolation_level=None)
            c.row_factory = sqlite3.Row
            c.execute("PRAGMA foreign_keys=ON")
            self._local.conn = c
        return self._local.conn

    def close(self):
        if hasattr(self._local, "conn"):
            self._local.conn.close()
            del self._local.conn

    def all(self, sql, *args):
        return [dict(r) for r in self.conn.execute(sql, args)]

    def one(self, sql, *args):
        row = self.conn.execute(sql, args).fetchone()
        return dict(row) if row else None

    def run(self, sql, *args):
        return self.conn.execute(sql, args)

    def tx(self):
        return _Transaction(self.conn)

    def person(self, source, name, detail=""):
        self.run("INSERT INTO people(source,name,detail) VALUES(?,?,?) "
                 "ON CONFLICT(source,name) DO UPDATE SET detail=excluded.detail WHERE excluded.detail<>''",
                 source, name, detail)
        return self.one("SELECT id FROM people WHERE source=? AND name=?", source, name)["id"]


class _Transaction:
    def __init__(self, conn):
        self.conn = conn

    def __enter__(self):
        self.conn.execute("BEGIN IMMEDIATE")

    def __exit__(self, exc_type, *_):
        self.conn.execute("ROLLBACK" if exc_type else "COMMIT")
