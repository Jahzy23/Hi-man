"""Local JSON API and static files.

It can place orders, so it is bound to loopback only unless a phone key is given. With a key it listens on the
network, and every request that does not come from this computer must carry that key in a cookie.
"""
import hmac
import http.cookies
import json
import logging
import mimetypes
import os
import re
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from . import phone
from .service import UserError

log = logging.getLogger("copytrader")
STATIC = os.path.join(os.path.dirname(__file__), "static")
FILES = {"/": "index.html", "/app.js": "app.js", "/style.css": "style.css", "/icon.png": "icon.png"}
COOKIE = "copytrader_key"


def make_server(service, port, key=None):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def _trusted(self):
            # Blocks DNS rebinding and cross-site requests from other pages in the browser.
            origin = self.headers.get("Origin")
            if origin is not None and origin != f"http://{self.headers.get('Host')}":
                return False
            return self._local() or self._has_key()

        def _local(self):
            port = self.server.server_address[1]
            # The Host header alone proves nothing: another device can send any value.
            return (self.client_address[0] == "127.0.0.1"
                    and self.headers.get("Host") in {f"127.0.0.1:{port}", f"localhost:{port}"})

        def _has_key(self):
            try:
                cookie = http.cookies.SimpleCookie(self.headers.get("Cookie", "")).get(COOKIE)
            except http.cookies.CookieError:
                return False
            return cookie is not None and self._matches(cookie.value)

        @staticmethod
        def _matches(value):
            return key is not None and hmac.compare_digest(value.encode(), key.encode())

        def _send(self, status, body, kind="application/json"):
            data = body if isinstance(body, bytes) else json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Security-Policy", "default-src 'self'; style-src 'self' 'unsafe-inline'")
            self.end_headers()
            self.wfile.write(data)

        def _handle(self, action):
            try:
                if not self._trusted():
                    return self._send(403, {"error": "request refused: not from this app"})
                self._send(200, action())
            except UserError as e:
                self._send(400, {"error": str(e)})
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception:
                log.exception("%s %s failed", self.command, self.path)
                self._send(500, {"error": "internal error, see the terminal"})
            finally:
                service.db.close()  # this thread ends with the connection

        def do_GET(self):
            url = urllib.parse.urlsplit(self.path)
            q = dict(urllib.parse.parse_qsl(url.query))
            if url.path == "/" and self._matches(q.get("key", "")):
                # The redirect takes the key out of the address bar and history.
                self.send_response(303)
                self.send_header("Set-Cookie", f"{COOKIE}={key}; Max-Age=31536000; Path=/; HttpOnly; SameSite=Lax")
                self.send_header("Location", "/")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return None
            if not self._trusted():
                return self._send(403, b"Not signed in. On the computer running Copy trader, open Settings and scan "
                                       b"the QR code with this phone.", "text/plain; charset=utf-8")
            if url.path == "/manifest.json":
                # A home screen app can have its own cookies, so its start address signs it in again.
                return self._send(200, {"name": "Copy trader", "short_name": "Copy trader", "display": "standalone",
                                        "start_url": f"/?key={key}" if key else "/", "background_color": "#0b0b0b",
                                        "theme_color": "#191919",
                                        "icons": [{"src": "/icon.png", "sizes": "512x512", "type": "image/png"}]},
                                  "application/manifest+json")
            if url.path == "/phone.svg" and (link := self._link()):
                return self._send(200, phone.qr_svg(link), "image/svg+xml")
            if url.path in FILES:
                path = os.path.join(STATIC, FILES[url.path])
                with open(path, "rb") as f:
                    return self._send(200, f.read(), mimetypes.guess_type(path)[0] + "; charset=utf-8")
            self._handle(lambda: self._get(url.path, q))

        def _link(self):
            address = phone.lan_address() if key else None
            return address and f"http://{address}:{self.server.server_address[1]}/?key={key}"

        def _get(self, path, q):
            if path == "/api/state":
                return service.state()
            if path == "/api/phone":
                return {"on": key is not None, "link": self._link()}
            if path == "/api/leaderboard":
                return service.leaderboard()
            if path == "/api/people":
                term = q.get("q", "").replace("%", "").replace("_", "")
                return service.db.all(
                    "SELECT p.*, f.mode, (SELECT COUNT(*) FROM filings x WHERE x.person_id=p.id) filings FROM people p "
                    "LEFT JOIN follows f ON f.person_id=p.id WHERE p.name LIKE ? ORDER BY p.name LIMIT 30", f"%{term}%")
            if path == "/api/trades":
                return service.trades(_int(q.get("person")), q.get("ticker"), 100, _int(q.get("offset")) or 0)
            if m := re.fullmatch(r"/api/person/(\d+)", path):
                return service.person(int(m[1]))
            raise UserError("not found")

        def do_POST(self):
            self._handle(self._post)

        def _post(self):
            size = _int(self.headers.get("Content-Length")) or 0
            if self.headers.get("Content-Type") != "application/json" or size > 100_000:
                raise UserError("expected a small JSON body")
            try:
                body = json.loads(self.rfile.read(size) or b"{}")
            except ValueError:
                raise UserError("invalid JSON") from None
            if not isinstance(body, dict):
                raise UserError("expected a JSON object")
            if self.path == "/api/sync":
                service.wake.set()
            elif self.path == "/api/settings":
                service.update_settings(body)
            elif m := re.fullmatch(r"/api/person/(\d+)/(follow|unfollow)", self.path):
                service.follow(int(m[1]), body) if m[2] == "follow" else service.unfollow(int(m[1]))
            elif m := re.fullmatch(r"/api/signals/(\d+)/(approve|skip)", self.path):
                return (service.approve if m[2] == "approve" else service.skip)(int(m[1])) or {}
            elif m := re.fullmatch(r"/api/trades/(\d+)/queue", self.path):
                return {"signal": service.queue_trade(int(m[1]))}
            else:
                raise UserError("not found")
            return {}

    return ThreadingHTTPServer(("0.0.0.0" if key else "127.0.0.1", port), Handler)


def _int(value):
    if value is None or value == "":
        return None
    if not re.fullmatch(r"\d{1,12}", value):
        raise UserError("expected a number")
    return int(value)
