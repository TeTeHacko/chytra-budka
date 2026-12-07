"""Gallery API — served from the archive volume + photos table."""

from __future__ import annotations

import json
import logging
import re
from datetime import UTC

from fastapi import APIRouter, Depends, HTTPException, Request
from fastapi.responses import FileResponse, Response
from sqlalchemy import func, select
from sqlalchemy.ext.asyncio import AsyncSession

from ..authz import Principal
from ..db import get_session
from ..models import Photo
from ..principal import principal_of
from ..settings import get_settings

router = APIRouter(prefix="/api")
log = logging.getLogger("budka.api.photos")

SAFE_SEG = re.compile(r"^[A-Za-z0-9._-]+$")


TAKEN_RE = re.compile(r"^(\d{4})-(\d{2})-(\d{2})(?:[T ](\d{2}):(\d{2})(?::(\d{2}))?)?$")


def _taken_key(v: str, end: bool) -> str:
    """ "2026-11-04T18:30" (a datetime-local value; the seconds and even the
    time are optional) → "YYYYMMDDHHMMSS" in the archive's local time. A bare
    date as an upper bound means the end of that day."""
    m = TAKEN_RE.match(v.strip())
    if m is None:
        raise HTTPException(422, "bad date-time, expected YYYY-MM-DD[THH:MM[:SS]]")
    hh, mm, ss = m[4], m[5], m[6]
    if hh is None:
        hh, mm, ss = ("23", "59", "59") if end else ("00", "00", "00")
    return f"{m[1]}{m[2]}{m[3]}{hh}{mm}{ss or ('59' if end else '00')}"


@router.get("/gallery")
async def gallery(
    request: Request,
    device: str | None = None,
    trigger: str | None = None,
    since: str | None = None,
    until: str | None = None,
    page: int = 1,
    per_page: int = 48,
    session: AsyncSession = Depends(get_session),
):
    """One listing for the global and the per-device gallery: filters trigger,
    device and a date-time range (local archive time); classic paging, newest
    first, with the total so the UI can number the pages."""
    return await gallery_query(
        session, principal_of(request), device, trigger, since, until, page, per_page
    )


async def gallery_query(
    session: AsyncSession,
    p: Principal | None,
    device: str | None = None,
    trigger: str | None = None,
    since: str | None = None,
    until: str | None = None,
    page: int = 1,
    per_page: int = 48,
) -> dict:
    """The listing itself, shared by the REST route and the MCP tool: the
    token's device allow-list applies here, for both."""
    per_page = min(max(per_page, 1), 500)
    page = max(page, 1)
    conds = []
    # a token with a device allow-list sees only those boards: the rows, the
    # counts and the facets alike (#141)
    allowed = sorted(p.devices) if p is not None and p.devices is not None else None
    if allowed is not None:
        if device and device not in allowed:
            raise HTTPException(404, "unknown device")
        conds.append(Photo.device_id.in_(allowed))
    if since:
        conds.append(Photo.taken >= _taken_key(since, end=False))
    if until:
        conds.append(Photo.taken <= _taken_key(until, end=True))

    def where(q, *, device_f: bool = True, trigger_f: bool = True):
        for c in conds:
            q = q.where(c)
        if device and device_f:
            q = q.where(Photo.device_id == device)
        if trigger and trigger_f:
            q = q.where(Photo.trigger == trigger)
        return q

    total = await session.scalar(where(select(func.count()).select_from(Photo))) or 0
    pages = max(1, -(-total // per_page))
    page = min(page, pages)
    rows = (
        await session.scalars(
            where(select(Photo))
            .order_by(Photo.taken.desc(), Photo.id.desc())
            .limit(per_page)
            .offset((page - 1) * per_page)
        )
    ).all()
    # Trigger counts under the other filters, so "pir (12)" means 12 photos
    # you would get by picking it.
    counts = {
        t: c
        for t, c in (
            await session.execute(
                where(select(Photo.trigger, func.count()), trigger_f=False).group_by(Photo.trigger)
            )
        ).all()
    }
    # Every device that has photos — incl. ones removed from the manager.
    dq = select(Photo.device_id).group_by(Photo.device_id).order_by(Photo.device_id)
    if allowed is not None:
        dq = dq.where(Photo.device_id.in_(allowed))
    devs = (await session.scalars(dq)).all()
    return {
        "total": total,
        "page": page,
        "pages": pages,
        "per_page": per_page,
        "triggers": counts,
        "devices": list(devs),
        "photos": [_row(p) for p in rows],
    }


@router.delete("/photos/{photo_id}")
async def delete_photo(
    photo_id: int,
    confirm: str | None = None,
    session: AsyncSession = Depends(get_session),
):
    """Drop one archived photo (file + row). Data loss, so the same gate as
    the destructive device ops: its device must be in CB_UI_DANGER_DEVICES
    and the request must repeat the device id (?confirm=), so a stray or
    replayed request does nothing (#143)."""
    p = await session.get(Photo, photo_id)
    if p is None:
        raise HTTPException(404, "unknown photo")
    if not get_settings().danger_allowed(p.device_id):
        raise HTTPException(403, "deleting photos is not enabled for this device")
    if confirm != p.device_id:
        raise HTTPException(422, "confirm must repeat the device id")
    # file first: a row without its file is just a 404, a file without its row
    # comes back with the next startup scan
    (get_settings().archive_root / p.rel_path).unlink(missing_ok=True)
    await session.delete(p)
    await session.commit()
    log.warning("[%s] photo %s deleted", p.device_id, p.rel_path)
    return {"deleted": photo_id}


@router.get("/photos/{mactail}/{day}/{name}")
async def photo_file(mactail: str, day: str, name: str):
    for seg in (mactail, day, name):
        if not SAFE_SEG.match(seg) or ".." in seg:
            raise HTTPException(400, "bad path")
    path = get_settings().archive_root / mactail / day / name
    if not path.is_file():
        raise HTTPException(404, "not found")
    return FileResponse(
        path,
        media_type="image/jpeg",
        headers={
            # behind the operator session: a shared cache must not keep it
            "Cache-Control": "private, max-age=31536000, immutable",
        },
    )


@router.get("/devices/{device_id}/photo/latest")
async def latest_photo(device_id: str, session: AsyncSession = Depends(get_session)):
    row = await session.scalar(
        select(Photo).where(Photo.device_id == device_id).order_by(Photo.id.desc()).limit(1)
    )
    if row is None:
        raise HTTPException(404, "no photo archived yet")
    path = get_settings().archive_root / row.rel_path
    if not path.is_file():
        raise HTTPException(404, "file missing")
    return FileResponse(path, media_type="image/jpeg", headers={"Cache-Control": "no-store"})


NAME_TIME_RE = re.compile(r"^(\d{2})(\d{2})(\d{2})_")


def _taken_at(p: Photo) -> str:
    """Local capture time from the archive path (<day>/<HHMMSS>_…) — the
    filename contract is local time. created_at is naive UTC (DB rule)."""
    m = NAME_TIME_RE.match(p.rel_path.rsplit("/", 1)[-1])
    if m and len(p.day) == 8:
        d = p.day
        return f"{d[:4]}-{d[4:6]}-{d[6:]}T{m[1]}:{m[2]}:{m[3]}"
    return p.created_at.replace(tzinfo=UTC).astimezone().isoformat(timespec="seconds")[:19]


def _cap(p: Photo) -> str | None:
    """The board's own caption for the shot (date · trigger · RSSI · hPa · AGC)."""
    try:
        cap = json.loads(p.meta_json or "{}").get("cap")
    except (ValueError, AttributeError):
        return None
    return cap if isinstance(cap, str) and cap else None


def _row(p: Photo) -> dict:
    return {
        "id": p.id,
        "device_id": p.device_id,
        "seq": p.seq,
        "day": p.day,
        "trigger": p.trigger,
        "size": p.size,
        "url": f"/api/photos/{p.rel_path}",
        "created_at": p.created_at.isoformat(timespec="seconds") + "Z",
        "taken_at": _taken_at(p),
        "cap": _cap(p),
        "deletable": get_settings().danger_allowed(p.device_id),
    }


@router.get("/events")
async def events_stub() -> Response:
    return Response(status_code=204)
