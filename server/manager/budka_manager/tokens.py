"""API token primitives (#141): generation, hashing, lookup. No policy here
(authz.py) and no HTTP (principal.py, api/tokens_api.py)."""

from __future__ import annotations

import hashlib
import hmac
import json
import re
import secrets
from datetime import datetime, timedelta

from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession

from .models import ApiToken, utcnow
from .settings import get_settings

PREFIX = "cbt_"
_FORMAT = re.compile(r"^cbt_([0-9a-f]{10})_([A-Za-z0-9_-]{43})$")


def new_token() -> tuple[str, str]:
    """(public id, the full token). The full token is shown once, never stored."""
    tid = secrets.token_hex(5)
    return tid, f"{PREFIX}{tid}_{secrets.token_urlsafe(32)}"


def hash_token(full: str) -> str:
    # 256 bits of randomness: a plain hash is enough, no KDF needed
    return hashlib.sha256(full.encode()).hexdigest()


def parse(bearer: str) -> str | None:
    """The token id of a well-formed bearer value, else None."""
    m = _FORMAT.match(bearer)
    return m.group(1) if m else None


async def lookup(
    session: AsyncSession, bearer: str, now: datetime | None = None
) -> ApiToken | None:
    """The live token for this bearer value, or None: unknown, wrong secret,
    revoked and expired are indistinguishable to the caller."""
    tid = parse(bearer)
    if tid is None:
        return None
    row = await session.scalar(select(ApiToken).where(ApiToken.id == tid))
    if row is None or not hmac.compare_digest(row.secret_hash, hash_token(bearer)):
        return None
    if row.revoked_at is not None or row.expires_at <= (now or utcnow()):
        return None
    return row


def device_list(row: ApiToken) -> frozenset[str] | None:
    return None if row.devices is None else frozenset(json.loads(row.devices))


def expiry(days: int) -> datetime:
    return utcnow() + timedelta(days=days)


async def is_live(session: AsyncSession, token_id: str, now: datetime | None = None) -> bool:
    """For long-lived connections: revoked or expired since it was opened, or
    tokens switched off (CB_API_TOKENS)?"""
    if not get_settings().tokens_enabled:
        return False
    row = await session.scalar(select(ApiToken).where(ApiToken.id == token_id))
    return row is not None and row.revoked_at is None and row.expires_at > (now or utcnow())
