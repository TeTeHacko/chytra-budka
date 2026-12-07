"""#136: Prusa Connect remote webcam — mocked camera service."""

import asyncio
import io
from pathlib import Path

import httpx
import pytest
from budka_manager import prusa
from budka_manager.models import Base, Device
from budka_manager.registry import Registry
from budka_manager.settings import Settings
from PIL import Image
from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

DEV = "cb-0a1b2c"
TOKEN = "A" * 20


def _jpeg(size=(64, 48)) -> bytes:
    b = io.BytesIO()
    Image.new("RGB", size, (120, 80, 40)).save(b, "JPEG")
    return b.getvalue()


@pytest.fixture
async def svc(tmp_path: Path):
    settings = Settings()
    eng = create_async_engine(f"sqlite+aiosqlite:///{tmp_path}/t.db")
    async with eng.begin() as c:
        await c.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(eng, expire_on_commit=False)
    async with sessions() as s:
        s.add(
            Device(
                device_id=DEV,
                approved=True,
                prusa_enabled=True,
                prusa_interval_s=10,
                prusa_token=TOKEN,
            )
        )
        await s.commit()
    calls: list[httpx.Request] = []
    responses: list[int] = []

    def handler(req: httpx.Request) -> httpx.Response:
        calls.append(req)
        code = responses.pop(0) if responses else 200
        return httpx.Response(code, json={"status": "OK"})

    client = httpx.AsyncClient(
        transport=httpx.MockTransport(handler), base_url="https://camera-service.test"
    )
    s = prusa.PrusaConnect(settings, sessions, Registry(), client)
    s.calls, s.responses, s.sessions_ = calls, responses, sessions  # type: ignore[attr-defined]
    yield s
    await eng.dispose()


def test_token_validation():
    assert prusa.valid_token(TOKEN)
    for bad in ("short", "A" * 21, "A" * 19 + "-", ""):
        assert not prusa.valid_token(bad)


def test_fingerprint_is_stable_and_in_range():
    f = prusa.fingerprint(DEV)
    assert f == prusa.fingerprint(DEV) and 16 <= len(f) <= 64
    assert f != prusa.fingerprint("cb-000000")


def test_interval_never_exceeds_the_rate_limit():
    assert prusa.clamp_interval(1) == 10  # 6/min = one per 10 s at most
    assert prusa.clamp_interval(99999) == 3600


async def test_info_then_snapshot_with_headers(svc):
    await svc._send(DEV, _jpeg(), 30)
    info, snap = svc.calls
    assert (info.method, info.url.path) == ("PUT", "/v1/camera-info")
    assert (snap.method, snap.url.path) == ("PUT", "/v1/snapshot")
    for r in (info, snap):
        assert r.headers["token"] == TOKEN
        assert r.headers["fingerprint"] == prusa.fingerprint(DEV)
        assert r.headers["user-agent"].startswith("ChytraBudka")
    assert snap.headers["content-type"] == "image/jpeg"
    assert int(snap.headers["content-length"]) == len(snap.content)
    body = __import__("json").loads(info.content)
    assert body["config"]["resolution"] == {"width": 64, "height": 48}
    assert body["device"]["type"] == "ESP32" and len(body["config"]["name"]) <= 32
    assert svc.status[DEV]["last_ok"] and svc.status[DEV]["last_error"] is None
    # camera-info only once
    await svc._send(DEV, _jpeg(), 30)
    assert [c.url.path for c in svc.calls].count("/v1/camera-info") == 1


async def test_no_token_sends_nothing(svc):
    async with svc.sessions() as s:
        s.add(Device(device_id="cb-ffffff", approved=True, prusa_enabled=True))
        await s.commit()
    await svc._send("cb-ffffff", _jpeg(), 30)
    assert svc.calls == []
    assert "token" in svc.status["cb-ffffff"]["last_error"]


async def test_403_reports_and_backs_off(svc):
    svc.responses[:] = [200, 403]  # camera-info ok, snapshot denied
    await svc._send(DEV, _jpeg(), 30)
    assert "403" in svc.status[DEV]["last_error"]
    assert svc._next_ok[DEV] > 0
    assert DEV not in svc._info_sent  # re-register on the next try


async def test_oversize_frame_is_shrunk_before_sending(svc, monkeypatch):
    monkeypatch.setattr(prusa, "MAX_JPEG", 2000)
    big = _jpeg((800, 600))
    assert len(big) > 2000
    await svc._send(DEV, big, 30)
    assert len(svc.calls[-1].content) < len(big)


async def test_burst_of_photos_sends_only_the_newest(svc):
    import time

    await svc.on_photo(DEV, _jpeg())  # the first frame goes out right away
    await asyncio.gather(*svc._tasks.values())
    assert [c.url.path for c in svc.calls].count("/v1/snapshot") == 1
    svc._next_ok[DEV] = time.monotonic() + 0.05  # inside the interval: waits
    await svc.on_photo(DEV, b"old")
    await svc.on_photo(DEV, _jpeg((32, 24)))  # replaces the pending frame
    assert [c.url.path for c in svc.calls].count("/v1/snapshot") == 1
    await asyncio.gather(*svc._tasks.values())
    snaps = [c for c in svc.calls if c.url.path == "/v1/snapshot"]
    assert len(snaps) == 2 and snaps[1].content != b"old"


async def test_disabled_board_sends_nothing(svc):
    async with svc.sessions() as s:
        d = await s.get(Device, DEV)
        d.prusa_enabled = False
        await s.commit()
    await svc.on_photo(DEV, _jpeg())
    assert not svc._tasks and svc.calls == []


# --- the API: the token is write-only (#136) ---


@pytest.fixture
async def api(tmp_path, monkeypatch):

    from budka_manager.api import devices
    from budka_manager.db import get_session
    from fastapi import FastAPI

    monkeypatch.setenv("CB_AUTH_MODE", "off")
    from budka_manager.settings import get_settings

    get_settings.cache_clear()
    eng = create_async_engine("sqlite+aiosqlite://")
    async with eng.begin() as c:
        await c.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(eng, expire_on_commit=False)

    async def _session():
        async with sessions() as s:
            yield s

    reg = Registry()
    reg.device(DEV)
    app = FastAPI()
    app.include_router(devices.router)
    app.dependency_overrides[get_session] = _session
    app.state.registry = reg
    app.state.prusa = prusa.PrusaConnect(Settings(), sessions, reg, httpx.AsyncClient())
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        yield c, sessions
    await eng.dispose()
    get_settings.cache_clear()


async def test_enable_without_token_is_409(api):
    c, _ = api
    r = await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True})
    assert r.status_code == 409


async def test_token_is_write_only_and_never_logged(api, caplog):
    import logging

    c, sessions = api
    caplog.set_level(logging.INFO)  # as in main.py
    r = await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True, "token": TOKEN})
    assert r.status_code == 200 and r.json()["token_set"] is True and r.json()["enabled"] is True
    assert TOKEN not in r.text
    g = await c.get(f"/api/devices/{DEV}/prusa")
    assert g.json()["token_set"] is True and TOKEN not in g.text
    async with sessions() as s:
        assert (await s.get(Device, DEV)).prusa_token == TOKEN  # stored for the sender
    # a bad token: 422 without repeating the value
    bad = await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True, "token": "nope-nope"})
    assert bad.status_code == 422 and "nope-nope" not in bad.text
    # a malformed body must not echo the token either
    mal = await c.put(f"/api/devices/{DEV}/prusa", json={"interval_s": "x", "token": TOKEN})
    assert mal.status_code == 422 and TOKEN not in mal.text
    assert TOKEN not in caplog.text and "nope-nope" not in caplog.text


async def test_change_token_keeps_it_when_omitted(api):
    c, sessions = api
    await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True, "token": TOKEN})
    r = await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True, "interval_s": 60})
    assert r.status_code == 200 and r.json()["interval_s"] == 60
    new = "B" * 20
    await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True, "token": new})
    async with sessions() as s:
        assert (await s.get(Device, DEV)).prusa_token == new


async def test_delete_token_turns_it_off(api):
    c, sessions = api
    await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True, "token": TOKEN})
    r = await c.delete(f"/api/devices/{DEV}/prusa/token")
    assert r.status_code == 200 and r.json() == {
        **r.json(),
        "enabled": False,
        "token_set": False,
    }
    async with sessions() as s:
        d = await s.get(Device, DEV)
        assert d.prusa_token is None and not d.prusa_enabled
    assert (await c.put(f"/api/devices/{DEV}/prusa", json={"enabled": True})).status_code == 409


async def test_sender_never_logs_the_token(svc, caplog):
    import logging

    caplog.set_level(logging.INFO)  # as in main.py
    svc.responses[:] = [200, 403]
    await svc._send(DEV, _jpeg(), 30)
    assert TOKEN not in caplog.text
    assert TOKEN not in str(svc.status)
