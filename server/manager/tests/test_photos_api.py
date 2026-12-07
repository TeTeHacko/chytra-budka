"""Gallery listing (global and per device): newest first, numbered pages with a
total, trigger / device / date-time range filters; gated photo delete."""

from __future__ import annotations

import httpx
import pytest
from budka_manager.api import photos_api
from budka_manager.db import get_session
from budka_manager.models import Base, Photo
from budka_manager.settings import get_settings
from fastapi import FastAPI
from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

DEV = "cb-0a1b2c"
GONE = "cb-dead00"  # removed from the manager, photos still archived


@pytest.fixture
async def client(tmp_path, monkeypatch):
    monkeypatch.setenv("CB_ARCHIVE_ROOT", str(tmp_path))
    monkeypatch.delenv("CB_UI_DANGER_DEVICES", raising=False)
    get_settings.cache_clear()
    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)

    async def _session():
        async with sessions() as s:
            yield s

    async with sessions() as s:
        for i in range(5):
            s.add(
                Photo(
                    device_id=DEV,
                    day="20261013",
                    rel_path=f"0a1b2c/20261013/21040{i}_{i}_pir.jpg",
                    taken=f"2026101321040{i}",
                    size=3,
                    trigger="pir",
                )
            )
        s.add(
            Photo(
                device_id=GONE,
                day="20261012",
                rel_path="dead00/20261012/080000_1_reed.jpg",
                taken="20261012080000",
                size=3,
                trigger="reed",
            )
        )
        await s.commit()
    f = tmp_path / "0a1b2c" / "20261013" / "210404_4_pir.jpg"
    f.parent.mkdir(parents=True)
    f.write_bytes(b"jpg")

    app = FastAPI()
    app.include_router(photos_api.router)
    app.dependency_overrides[get_session] = _session
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        yield c
    await engine.dispose()
    get_settings.cache_clear()


async def test_pages_are_numbered_without_overlap(client):
    seen = []
    for n in (1, 2, 3, 4):
        g = (
            await client.get("/api/gallery", params={"device": DEV, "per_page": 2, "page": n})
        ).json()
        assert g["total"] == 5 and g["pages"] == 3 and g["per_page"] == 2
        seen += [p["id"] for p in g["photos"]]
    # page 4 is clamped to the last (1 photo); no overlap on pages 1-3
    assert len(seen) == 2 + 2 + 1 + 1 and len(set(seen)) == 5
    assert seen[:5] == sorted(seen[:5], reverse=True)


async def test_gallery_counts_follow_filters_and_list_removed_devices(client):
    g = (await client.get("/api/gallery")).json()
    assert g["triggers"] == {"pir": 5, "reed": 1} and g["total"] == 6
    assert g["devices"] == [DEV, GONE]
    g = (await client.get("/api/gallery", params={"device": GONE})).json()
    assert g["triggers"] == {"reed": 1}
    g = (await client.get("/api/gallery", params={"trigger": "reed"})).json()
    assert g["total"] == 1 and g["triggers"] == {"pir": 5, "reed": 1}


async def test_date_time_range(client):
    q = {"since": "2026-10-13T21:04:01", "until": "2026-10-13T21:04:03"}
    g = (await client.get("/api/gallery", params=q)).json()
    assert g["total"] == 3 and g["triggers"] == {"pir": 3}
    # a bare date: whole day, an upper bound reaches its end
    g = (
        await client.get("/api/gallery", params={"since": "2026-10-12", "until": "2026-10-12"})
    ).json()
    assert g["total"] == 1 and g["photos"][0]["device_id"] == GONE
    assert (await client.get("/api/gallery", params={"since": "yesterday"})).status_code == 422


async def test_photo_delete_is_gated(client, tmp_path, monkeypatch):
    rows = (await client.get("/api/gallery", params={"device": DEV})).json()["photos"]
    newest = rows[0]
    assert newest["deletable"] is False
    assert (await client.delete(f"/api/photos/{newest['id']}")).status_code == 403
    f = tmp_path / newest["url"].removeprefix("/api/photos/")
    assert f.is_file()

    monkeypatch.setenv("CB_UI_DANGER_DEVICES", DEV)
    get_settings.cache_clear()
    g = (await client.get("/api/gallery")).json()["photos"]
    assert {p["device_id"]: p["deletable"] for p in g} == {DEV: True, GONE: False}
    # allowed device, but the id must be repeated
    assert (await client.delete(f"/api/photos/{newest['id']}")).status_code == 422
    assert (await client.delete(f"/api/photos/{newest['id']}?confirm={GONE}")).status_code == 422
    assert f.is_file()
    assert (await client.delete(f"/api/photos/{newest['id']}?confirm={DEV}")).status_code == 200
    assert not f.exists()
    left = (await client.get("/api/gallery", params={"device": DEV})).json()["photos"]
    assert newest["id"] not in [p["id"] for p in left]
    assert (await client.delete(f"/api/photos/{newest['id']}?confirm={DEV}")).status_code == 404


async def test_photo_files_are_not_publicly_cacheable(client):
    rows = (await client.get("/api/gallery", params={"device": DEV})).json()["photos"]
    r = await client.get(rows[0]["url"])
    cc = r.headers["cache-control"]
    assert r.status_code == 200 and "private" in cc and "public" not in cc


def test_row_carries_the_board_caption_when_it_sent_one():
    """#199: the lightbox shows the same caption strip as the device card."""
    import json

    from budka_manager.api.photos_api import _cap

    mk = lambda m: type("P", (), {"meta_json": m})()  # noqa: E731
    cap = "2026-11-08 22:41:25 · pir · -47 dBm · 997 hPa · AGC 32"
    assert _cap(mk(json.dumps({"cap": cap}))) == cap
    assert (
        _cap(mk("{}")) is None
        and _cap(mk("not json")) is None
        and _cap(mk(json.dumps({"cap": 5}))) is None
    )
