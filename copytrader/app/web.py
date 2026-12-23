"""Small HTTP client: cookies, timeouts, bounded reads, per-host throttle."""
import http.client
import http.cookiejar
import json
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

MAX_BYTES = 80 * 1024 * 1024
USER_AGENT = "Mozilla/5.0 (compatible; copytrader/1.0)"


class HttpError(Exception):
    def __init__(self, message, status=None):
        super().__init__(message)
        self.status = status


class Client:
    def __init__(self, min_interval=0.0):
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))
        self.min_interval = min_interval
        self._next = 0.0
        self._lock = threading.Lock()

    def request(self, url, data=None, headers=None, method=None, timeout=45):
        """Returns (body bytes, final url). Raises HttpError; status is None when no reply arrived."""
        with self._lock:
            wait = self._next - time.monotonic()
            self._next = max(self._next, time.monotonic()) + self.min_interval
        if wait > 0:
            time.sleep(wait)
        req = urllib.request.Request(url, data=data, method=method,
                                     headers={"User-Agent": USER_AGENT, **(headers or {})})
        host = urllib.parse.urlsplit(url).hostname
        try:
            with self.opener.open(req, timeout=timeout) as r:
                body = r.read(MAX_BYTES + 1)
                if len(body) > MAX_BYTES:
                    raise HttpError(f"{host}: response larger than {MAX_BYTES} bytes")
                return body, r.geturl()
        except urllib.error.HTTPError as e:
            detail = e.read(500).decode("utf-8", "replace").strip()
            detail = "" if detail.startswith("<") else f": {detail[:200]}"
            raise HttpError(f"{host} answered HTTP {e.code}{detail}", e.code) from None
        except (OSError, http.client.HTTPException) as e:
            raise HttpError(f"{host} unreachable: {e}") from None

    def json(self, *args, **kw):
        body, _ = self.request(*args, **kw)
        try:
            return json.loads(body) if body else None
        except ValueError:
            raise HttpError("reply was not JSON") from None
