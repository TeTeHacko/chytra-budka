"""The melody bank (#215): GET/POST /api/melodies, PUT/DELETE /api/melodies/{id},
POST /api/melodies/rtttl (a pasted RTTTL → "Hz:ms,…", nothing stored).
Session only: a token reaches only the operations authz.py lists."""

from __future__ import annotations

from fastapi import APIRouter, Depends, HTTPException
from pydantic import BaseModel, Field
from sqlalchemy import func, select
from sqlalchemy.exc import IntegrityError
from sqlalchemy.ext.asyncio import AsyncSession

from ..db import get_session
from ..melody import RtttlError, rtttl_to_notes, valid_notes
from ..models import Melody

router = APIRouter(prefix="/api/melodies")
MAX_MELODIES = 100


class MelodyIn(BaseModel):
    name: str = Field(min_length=1, max_length=40)
    notes: str = Field(min_length=1, max_length=400)


class MelodyRename(BaseModel):
    name: str | None = Field(default=None, min_length=1, max_length=40)
    notes: str | None = Field(default=None, min_length=1, max_length=400)


class Rtttl(BaseModel):
    text: str = Field(min_length=1, max_length=2000)


def _out(m: Melody) -> dict:
    return {"id": m.id, "name": m.name, "notes": m.notes}


def _clean(notes: str) -> str:
    s = notes.replace(" ", "")
    if not valid_notes(s):
        raise HTTPException(
            422, "notes must be Hz:ms,… (≤ 40 notes, 0..12000 Hz, 10..5000 ms, ≤ 30 s)"
        )
    return s


@router.get("")
async def list_melodies(session: AsyncSession = Depends(get_session)):
    rows = await session.scalars(select(Melody).order_by(Melody.name))
    return [_out(m) for m in rows]


@router.post("/rtttl")
async def convert(body: Rtttl):
    try:
        c = rtttl_to_notes(body.text)
    except RtttlError as e:
        raise HTTPException(422, str(e)) from e
    return {"name": c.name, "notes": c.notes, "count": c.count, "cut": c.cut}


@router.post("", status_code=201)
async def add(body: MelodyIn, session: AsyncSession = Depends(get_session)):
    if await session.scalar(select(func.count()).select_from(Melody)) >= MAX_MELODIES:
        raise HTTPException(409, f"the bank holds at most {MAX_MELODIES} melodies")
    m = Melody(name=body.name.strip(), notes=_clean(body.notes))
    session.add(m)
    try:
        await session.commit()
    except IntegrityError as e:
        await session.rollback()
        raise HTTPException(409, "a melody with that name exists") from e
    return _out(m)


@router.put("/{melody_id}")
async def change(melody_id: int, body: MelodyRename, session: AsyncSession = Depends(get_session)):
    m = await session.get(Melody, melody_id)
    if m is None:
        raise HTTPException(404, "no such melody")
    if body.name is not None:
        m.name = body.name.strip()
    if body.notes is not None:
        m.notes = _clean(body.notes)
    try:
        await session.commit()
    except IntegrityError as e:
        await session.rollback()
        raise HTTPException(409, "a melody with that name exists") from e
    return _out(m)


@router.delete("/{melody_id}", status_code=204)
async def remove(melody_id: int, session: AsyncSession = Depends(get_session)):
    m = await session.get(Melody, melody_id)
    if m is None:
        raise HTTPException(404, "no such melody")
    await session.delete(m)
    await session.commit()
