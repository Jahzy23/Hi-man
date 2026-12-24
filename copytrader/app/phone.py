"""Access from a phone: the private key, the link that carries it, and its QR code."""
import io
import os
import secrets
import socket

import segno


def load_key(folder):
    """The key is kept between runs so a phone stays signed in. Deleting the file signs every phone out."""
    path = os.path.join(folder, "phone.key")
    try:
        with open(path, encoding="ascii") as f:
            if key := f.read().strip():
                return key
    except FileNotFoundError:
        pass
    key = secrets.token_urlsafe(24)
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
        f.write(key)
    return key


def lan_address():
    """This computer's address on the network it reaches the internet through, or None when offline."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("192.0.2.1", 9))  # picks a route; UDP connect sends nothing
            return s.getsockname()[0]
        except OSError:
            return None


def qr_svg(text):
    out = io.BytesIO()
    segno.make(text, error="m").save(out, kind="svg", scale=6, border=4, dark="#000", light="#fff")
    return out.getvalue()
