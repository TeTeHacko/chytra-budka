"""RTTTL → Hz:ms and the melody bank (#215)."""

from __future__ import annotations

import httpx
import pytest
from budka_manager import melody
from budka_manager.api import melodies_api
from budka_manager.db import get_session
from budka_manager.models import Base
from fastapi import FastAPI
from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine


def test_rtttl_tempo_octave_dots_and_pauses():
    # b=120: a quarter note is 500 ms; a dot adds half; p is a pause (0 Hz)
    c = melody.rtttl_to_notes("t:d=4,o=5,b=120:a,p,2a.,8a4")
    assert c.notes == "880:500,0:500,880:1500,440:250" and not c.cut and c.count == 4


def test_rtttl_defaults_octave_sharp_and_case():
    # defaults d=4 o=6 b=63 when omitted; sharps; upper case; the dot after the octave
    c = melody.rtttl_to_notes("x::C#,8E5.")
    hz = [int(n.split(":")[0]) for n in c.notes.split(",")]
    assert hz == [1109, 659]
    assert c.notes.split(",")[0].endswith(":952")  # 240000/63/4
    assert c.notes.split(",")[1].endswith(":714")  # 240000/63/8 * 1.5


def test_rtttl_clamps_to_the_boards_limits():
    body = ",".join(["8a"] * 60)
    c = melody.rtttl_to_notes(f"long:d=4,o=5,b=120:{body}")
    assert c.count == 40 and c.cut
    assert melody.valid_notes(c.notes)
    # a 30 s ceiling too: 40 whole notes at 30 bpm would be 320 s
    c2 = melody.rtttl_to_notes("slow:d=1,o=5,b=30:" + ",".join(["a"] * 40))
    assert c2.cut and sum(int(n.split(":")[1]) for n in c2.notes.split(",")) <= melody.MAX_TUNE_MS
    # very high notes are clamped to 12 kHz
    assert melody.rtttl_to_notes("h:d=4,o=9,b=120:b").notes.startswith("12000:")


@pytest.mark.parametrize(
    "bad",
    ["", "no colons", "a:d=4:", "a:d=3,o=5,b=100:c", "a:d=4,o=5,b=100:zz", "a:d=4,o=5,b=100:"],
)
def test_rtttl_rejects_junk(bad):
    with pytest.raises(melody.RtttlError):
        melody.rtttl_to_notes(bad)


def test_valid_notes_limits():
    assert melody.valid_notes("440:200, 0:100,660:300")
    assert not melody.valid_notes("440:5")  # under 10 ms
    assert not melody.valid_notes("13000:100")
    assert not melody.valid_notes(",".join(["440:100"] * 41))
    assert not melody.valid_notes("440:abc")
    assert not melody.valid_notes(",".join(["440:5000"] * 7))  # 35 s


async def _client():
    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)

    async def get_session_override():
        async with sessions() as s:
            yield s

    app = FastAPI()
    app.include_router(melodies_api.router)
    app.dependency_overrides[get_session] = get_session_override
    return httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t"), engine


async def test_bank_crud():
    c, engine = await _client()
    async with c:
        assert (await c.get("/api/melodies")).json() == []
        r = await c.post("/api/melodies", json={"name": "Beep", "notes": "440:200, 660:200"})
        assert r.status_code == 201 and r.json()["notes"] == "440:200,660:200"
        mid = r.json()["id"]
        assert (
            await c.post("/api/melodies", json={"name": "Beep", "notes": "440:200"})
        ).status_code == 409
        assert (
            await c.post("/api/melodies", json={"name": "Bad", "notes": "440:5"})
        ).status_code == 422
        r = await c.put(f"/api/melodies/{mid}", json={"name": "Ding"})
        assert r.json()["name"] == "Ding"
        assert [m["name"] for m in (await c.get("/api/melodies")).json()] == ["Ding"]
        assert (await c.delete(f"/api/melodies/{mid}")).status_code == 204
        assert (await c.delete(f"/api/melodies/{mid}")).status_code == 404
        assert (await c.put("/api/melodies/999", json={"name": "x"})).status_code == 404
    await engine.dispose()


async def test_rtttl_endpoint_converts_without_storing():
    c, engine = await _client()
    async with c:
        r = await c.post("/api/melodies/rtttl", json={"text": "t:d=4,o=5,b=120:a,p"})
        assert r.json() == {"name": "t", "notes": "880:500,0:500", "count": 2, "cut": False}
        assert (await c.post("/api/melodies/rtttl", json={"text": "nonsense"})).status_code == 422
        assert (await c.get("/api/melodies")).json() == []
    await engine.dispose()


def test_the_seed_is_valid_and_is_the_only_one():
    import importlib.util
    from pathlib import Path

    spec = importlib.util.spec_from_file_location(
        "m0010", Path(__file__).parents[1] / "alembic/versions/0010_melodies.py"
    )
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    assert melody.valid_notes(m.GRAN_VALS)
    # the seed is what the converter makes of the 1902 phrase
    c = melody.rtttl_to_notes("g:d=4,o=5,b=140:8e6,8d6,f#,g#,8c#6,8b,d,e,8b,8a,c#,e,2a")
    assert c.notes == m.GRAN_VALS
