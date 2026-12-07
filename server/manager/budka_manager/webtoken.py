"""Login tokens for links to a board's own web UI (firmware web_token.c).

token = <exp>.<hex HMAC-SHA256(key = the board's web password,
                               "cbweb1|<device_id>|<exp>")>

The board answers a ?t=<token> link with a cookie, so the operator lands on
its pages without a Basic-auth prompt and the password never leaves the
manager. Keep in lock-step with firmware/main/web_token.c (shared vector in
tests/test_device_ops.py).
"""

from __future__ import annotations

import hashlib
import hmac
import secrets
import time

DEFAULT_TTL_S = 12 * 3600


def make(device_id: str, key: str, exp: int) -> str:
    mac = hmac.new(key.encode(), f"cbweb1|{device_id}|{exp}".encode(), hashlib.sha256)
    return f"{exp}.{mac.hexdigest()}"


def fresh(device_id: str, key: str, ttl_s: int = DEFAULT_TTL_S) -> str:
    return make(device_id, key, int(time.time()) + ttl_s)


def random_password() -> str:
    """24 URL-safe chars (~143 bits) — no quotes/backslashes for the
    firmware's minimal JSON parser."""
    return secrets.token_urlsafe(18)
