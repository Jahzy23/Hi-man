"""python -m app [--port 8420] [--data DIR] [--phone]"""
import argparse
import logging
import os
import threading

from . import brokers, phone
from .db import Database
from .names import Names
from .prices import Prices
from .server import make_server
from .service import Service
from .sources import House, President, Senate
from .web import Client


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    p = argparse.ArgumentParser(prog="app")
    p.add_argument("--port", type=int, default=8420)
    p.add_argument("--data", default=os.path.join(root, "data"))
    p.add_argument("--phone", action="store_true", help="also accept phones on your network that have the private link")
    args = p.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    db = Database(os.path.join(args.data, "copytrader.sqlite3"))
    prices = Prices(db)
    broker = brokers.from_env(os.environ, db, prices)
    # The Senate site blocks clients that ask faster than about one page every two seconds.
    sources = [House(Client(0.5)), President(Client(1.0), Names(prices.client, args.data)), Senate(Client(2.0))]
    service = Service(db, prices, broker, sources)
    server = make_server(service, args.port, phone.load_key(args.data) if args.phone else None)
    threading.Thread(target=service.run_forever, daemon=True).start()
    print(f"{broker.label}. Open http://127.0.0.1:{args.port}", flush=True)
    if args.phone:
        print("Phone access is on. The QR code is under Settings.", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
