"""Audit trail (#141): who (session or token) did what, to which device.

Bounded on purpose: refused bearer attempts are folded into one row per client
address per minute (a public endpoint must not be able to fill the table), and
the table is pruned by age and by a row cap."""

from __future__ import annotations

import asyncio
import json
import logging
import time
from datetime import timedelta

from sqlalchemy import delete, func, select, update

from .db import session_factory
from .models import AuditLog, utcnow
from .settings import get_settings

log = logging.getLogger("budka.audit")

_failed_rows: dict[tuple[str, int], int] = {}  # (ip, minute) -> audit row id
PRUNE_EVERY = 200  # inserts between prunes, on top of the one at startup
_inserts = 0


def _count_insert() -> None:
    """Prune every PRUNE_EVERY inserts so a long-running process stays bounded
    (the startup prune alone is not enough for a process that runs for weeks)."""
    global _inserts
    _inserts += 1
    if _inserts >= PRUNE_EVERY:
        _inserts = 0
        asyncio.get_running_loop().create_task(_prune_quietly())


async def _prune_quietly() -> None:
    try:
        await prune()
    except Exception:
        log.exception("audit prune failed")


async def record(
    *,
    actor_kind: str,
    actor: str,
    operation: str,
    result: str,
    token_id: str | None = None,
    ip: str | None = None,
    surface: str = "rest",
    device_id: str | None = None,
    detail: dict | None = None,
) -> None:
    """Never raises: an audit failure must not turn into an API failure."""
    try:
        async with session_factory()() as s:
            s.add(
                AuditLog(
                    actor_kind=actor_kind,
                    actor=actor[:255],
                    token_id=token_id,
                    ip=ip,
                    surface=surface,
                    operation=operation[:96],
                    device_id=device_id,
                    result=result[:32],
                    detail=json.dumps(detail, separators=(",", ":")) if detail else None,
                )
            )
            await s.commit()
        _count_insert()
    except Exception:
        log.exception("audit write failed")


async def note_failed_bearer(ip: str | None) -> None:
    """One row per ip per minute, with a counter. Never carries the token."""
    key = (ip or "?", int(time.time() // 60))
    try:
        async with session_factory()() as s:
            rid = _failed_rows.get(key)
            if rid is None:
                row = AuditLog(
                    actor_kind="token",
                    actor="unknown",
                    ip=ip,
                    surface="rest",
                    operation="auth.bearer",
                    result="refused",
                    detail='{"count":1}',
                )
                s.add(row)
                await s.commit()
                if len(_failed_rows) > 1024:
                    _failed_rows.clear()
                _failed_rows[key] = row.id
                _count_insert()
            else:
                row = await s.get(AuditLog, rid)
                if row is not None:
                    n = json.loads(row.detail or "{}").get("count", 1) + 1
                    await s.execute(
                        update(AuditLog).where(AuditLog.id == rid).values(detail=f'{{"count":{n}}}')
                    )
                    await s.commit()
    except Exception:
        log.exception("audit write failed")


async def prune() -> int:
    """Age first, then the row cap (oldest go). Returns rows removed."""
    st = get_settings()
    removed = 0
    async with session_factory()() as s:
        cutoff = utcnow() - timedelta(days=st.audit_retention_days)
        removed += (await s.execute(delete(AuditLog).where(AuditLog.ts < cutoff))).rowcount or 0
        total = await s.scalar(select(func.count()).select_from(AuditLog)) or 0
        if total > st.audit_max_rows:
            keep_from = await s.scalar(
                select(AuditLog.id)
                .order_by(AuditLog.id.desc())
                .offset(st.audit_max_rows - 1)
                .limit(1)
            )
            if keep_from is not None:
                removed += (
                    await s.execute(delete(AuditLog).where(AuditLog.id < keep_from))
                ).rowcount or 0
        await s.commit()
    return removed
