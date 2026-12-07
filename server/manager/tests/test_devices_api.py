"""Device delete + enrollment approve/deny through the HTTP API, on SQLite."""

from __future__ import annotations

from types import SimpleNamespace

import httpx
import pytest
from budka_manager.api import devices
from budka_manager.db import get_session
from budka_manager.enrollment import EnrollmentService
from budka_manager.models import Base, Device, EnrollRequest, Photo
from budka_manager.mqtt.client import EchoTimeout
from budka_manager.registry import Registry
from budka_manager.settings import get_settings
from fastapi import FastAPI
from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

DEV = "cb-0a1b2c"


@pytest.fixture
async def client(tmp_path, monkeypatch):
    monkeypatch.setenv("CB_AUTH_MODE", "off")
    monkeypatch.setenv("CB_ARCHIVE_ROOT", str(tmp_path))
    get_settings.cache_clear()

    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)

    async def _session():
        async with sessions() as s:
            yield s

    cleared: list[str] = []

    async def forget_device(device_id, topics):
        cleared.extend(sorted(topics))
        return len(topics)

    app = FastAPI()
    app.include_router(devices.router)
    app.dependency_overrides[get_session] = _session
    app.state.registry = Registry()
    sent: list[tuple[str, str | None, str | None]] = []
    board = {"answer": "set"}  # what the fake board answers on state/auth

    async def set_web_login(device_id, user, password):
        if board["answer"] == "timeout":
            raise EchoTimeout()
        sent.append((device_id, user, password))
        return {"status": "reset" if user is None else board["answer"]}

    app.state.mqtt = SimpleNamespace(forget_device=forget_device, set_web_login=set_web_login)
    app.state.sent, app.state.board = sent, board
    app.state.bus = SimpleNamespace(publish=lambda *a, **k: None)
    app.state.enroll_service = EnrollmentService.__new__(EnrollmentService)

    (tmp_path / "0a1b2c" / "20261013").mkdir(parents=True)
    photo = tmp_path / "0a1b2c" / "20261013" / "210405_3_pir.jpg"
    photo.write_bytes(b"jpg")
    async with sessions() as s:
        s.add(Device(device_id=DEV, approved=False))
        await s.flush()
        s.add(
            EnrollRequest(
                device_id=DEV, cn="x.home.example", pubkey_fp="ab" * 32, csr_pem="-", reason="rekey"
            )
        )
        s.add(
            Photo(
                device_id=DEV,
                day="20261013",
                rel_path="0a1b2c/20261013/210405_3_pir.jpg",
                size=3,
                trigger="pir",
            )
        )
        await s.commit()
    app.state.registry.device(DEV).retained.add(f"{DEV}/state/availability")

    transport = httpx.ASGITransport(app=app)
    async with httpx.AsyncClient(transport=transport, base_url="http://t") as c:
        c.app = app  # type: ignore[attr-defined]
        yield c, sessions, cleared, photo
    await engine.dispose()
    get_settings.cache_clear()


async def test_pending_then_approve(client):
    c, sessions, _, _ = client
    r = await c.get("/api/enroll/pending")
    assert [p["device_id"] for p in r.json()] == [DEV]
    assert (await c.get(f"/api/devices/{DEV}")).json()["enroll_pending"]["reason"] == "rekey"

    r = await c.post(f"/api/enroll/{DEV}/approve")
    assert r.status_code == 200
    assert (await c.get("/api/enroll/pending")).json() == []
    async with sessions() as s:
        dev = await s.get(Device, DEV)
        assert dev.approved and dev.pubkey_fp == "ab" * 32

    assert (await c.post(f"/api/enroll/{DEV}/approve")).status_code == 409


async def test_delete_needs_the_device_id_repeated(client):
    c, _sessions, cleared, photo = client
    assert (await c.delete(f"/api/devices/{DEV}")).status_code == 422
    assert (await c.delete(f"/api/devices/{DEV}?confirm=cb-000000")).status_code == 422
    assert cleared == [] and photo.exists()


async def test_delete_with_photos(client, monkeypatch):
    c, sessions, cleared, photo = client
    # wiping the archive is gated like deleting one photo (CB_UI_DANGER_DEVICES)
    r = await c.delete(f"/api/devices/{DEV}?confirm={DEV}&photos=1")
    assert r.status_code == 403 and photo.exists() and cleared == []
    monkeypatch.setenv("CB_UI_DANGER_DEVICES", DEV)
    get_settings.cache_clear()
    r = await c.delete(f"/api/devices/{DEV}?confirm={DEV}&photos=1")
    assert r.status_code == 200
    assert r.json() == {"deleted": DEV, "retained_cleared": 1, "photos_removed": 1}
    assert cleared == [f"{DEV}/state/availability"]
    assert not photo.exists()
    async with sessions() as s:
        assert await s.get(Device, DEV) is None
    assert (await c.get(f"/api/devices/{DEV}")).status_code == 404
    assert (await c.delete(f"/api/devices/{DEV}?confirm={DEV}")).status_code == 404


async def test_web_login_rejects_weak_passwords(client):
    c, _, _, _ = client
    for body in (
        {"user": "a", "password": "short"},
        {"user": "a", "password": "cb"},
        {"user": "x" * 40, "password": "longenough"},
        {"user": "a", "password": 'with"quote'},
    ):
        r = await c.post(f"/api/devices/{DEV}/web-login", json=body)
        assert r.status_code == 422, body


async def test_random_login_is_stored_only_when_the_board_takes_it(client):
    c, _, _, _ = client
    app = c.app
    app.state.registry.device(DEV).security = {"auth": "custom"}
    app.state.registry.device(DEV).net = {"host": "cb-0a1b2c.home.example", "https": True}

    app.state.board["answer"] = "timeout"
    r = await c.post(f"/api/devices/{DEV}/web-login", json={"random": True})
    assert r.status_code == 504
    assert (await c.get(f"/api/devices/{DEV}/web-login")).status_code == 404
    link = (await c.get(f"/api/devices/{DEV}/local-link?path=/config")).json()
    assert link == {"url": "https://cb-0a1b2c.home.example/config", "token": False}

    app.state.board["answer"] = "set"
    r = await c.post(f"/api/devices/{DEV}/web-login", json={"random": True})
    assert r.status_code == 200
    _, user, pw = app.state.sent[-1]
    assert user == "admin" and len(pw) >= 20
    assert (await c.get(f"/api/devices/{DEV}/web-login")).json() == {
        "user": "admin",
        "password": pw,
    }

    link = (await c.get(f"/api/devices/{DEV}/local-link?path=/stream.mjpg?max=60")).json()
    assert link["token"] and link["url"].startswith("https://cb-0a1b2c.home.example/stream.mjpg?max=60&t=")
    assert (await c.get(f"/api/devices/{DEV}/local-link?path=//evil")).status_code == 422
    # the operator's UI language rides along (#74); anything else is dropped
    link = (await c.get(f"/api/devices/{DEV}/local-link?path=/config&lang=cs")).json()
    assert "&t=" not in link["url"] and link["url"].endswith("&lang=cs")
    link = (await c.get(f"/api/devices/{DEV}/local-link?path=/&lang=xx")).json()
    assert "lang=" not in link["url"]
    # a fragment stays last, after the token and the language (#108)
    link = (await c.get(f"/api/devices/{DEV}/local-link", params={"path": "/#live-mic", "lang": "en"})).json()
    assert link["token"] and link["url"].startswith("https://cb-0a1b2c.home.example/?t=")
    assert link["url"].endswith("&lang=en#live-mic")

    await c.post(f"/api/devices/{DEV}/web-login", json={"reset": True})
    assert (await c.get(f"/api/devices/{DEV}/web-login")).status_code == 404


async def test_fleet_random_gives_every_board_its_own_password(client, monkeypatch):
    c, _, _, _ = client
    app = c.app
    monkeypatch.setenv("CB_WEB_LOGIN_AUTO_SKIP", "cb-005301")  # the HIL bench
    get_settings.cache_clear()
    for d in (DEV, "cb-0a1b2d", "cb-005301"):
        app.state.registry.device(d).availability = "online"
        app.state.registry.device(d).last_seen = __import__("time").time()
    r = await c.post("/api/fleet/web-login", json={"random": True})
    assert r.json()["results"] == {DEV: "set", "cb-0a1b2d": "set"}
    assert "cb-005301" in r.json()["skipped"]
    pws = {pw for _, _, pw in app.state.sent}
    assert len(pws) == 2


async def test_device_detail_carries_the_charger_block(client):
    # #168: diag/charger reaches the SPA through the device detail, nulls intact
    c, _, _, _ = client
    app = c._transport.app  # type: ignore[attr-defined]
    assert (await c.get(f"/api/devices/{DEV}")).json()["charger"] is None
    body = '{"input":"J1","adc_ok":false,"vbus_mv":null,"chg":"idle"}'
    app.state.registry.on_diag(DEV, "charger", body.encode())
    got = (await c.get(f"/api/devices/{DEV}")).json()["charger"]
    assert got == {"input": "J1", "adc_ok": False, "vbus_mv": None, "chg": "idle"}


async def test_device_detail_carries_i2c_and_log_prev(client):
    # #176: retained diag/i2c and diag/log_prev reach the SPA; an empty retained clears them
    c, _, _, _ = client
    app = c._transport.app  # type: ignore[attr-defined]
    reg = app.state.registry
    j = (await c.get(f"/api/devices/{DEV}")).json()
    assert j["i2c"] is None and j["log_prev"] is None
    reg.on_diag(DEV, "i2c", b'{"bus0":{"sda":5,"scl":6,"ack":["3C"],"chips":[]},"bus1":null}')
    reg.on_diag(DEV, "log_prev", b"reset=sw boot=3\nW wifi: lost")
    j = (await c.get(f"/api/devices/{DEV}")).json()
    assert j["i2c"]["bus1"] is None and j["i2c"]["bus0"]["sda"] == 5
    assert j["log_prev"].startswith("reset=sw boot=3")
    reg.on_diag(DEV, "i2c", b"")
    reg.on_diag(DEV, "log_prev", b"")
    j = (await c.get(f"/api/devices/{DEV}")).json()
    assert j["i2c"] is None and j["log_prev"] is None


async def test_device_detail_carries_boots(client):
    # #178: the boot journal (with the wipe source) and diag/boot power_loop reach the SPA
    c, _, _, _ = client
    reg = c._transport.app.state.registry  # type: ignore[attr-defined]
    assert (await c.get(f"/api/devices/{DEV}")).json()["boots"] is None
    reg.on_diag(DEV, "boots", b'{"boots":[{"seq":7,"start":"poweron","up_s":3,"exact":true,"t":0,'
                              b'"stages":"","end":null,"wiped":"key"}]}')
    reg.on_diag(DEV, "boot", b'{"reset":"poweron","power_loop":true}')
    j = (await c.get(f"/api/devices/{DEV}")).json()
    assert j["boots"]["boots"][0]["wiped"] == "key" and j["boot"]["power_loop"] is True
    reg.on_diag(DEV, "boots", b"")
    assert (await c.get(f"/api/devices/{DEV}")).json()["boots"] is None


async def test_log_endpoint_answers_and_maps_silence_to_504(client):
    c, _, _, _ = client
    app = c._transport.app  # type: ignore[attr-defined]
    calls = []

    async def log_dump(device_id):
        calls.append(device_id)
        if app.state.board["answer"] == "timeout":
            raise EchoTimeout()
        return "W wifi: lost\nE i2c: nack"

    app.state.mqtt.log_dump = log_dump
    r = await c.post(f"/api/devices/{DEV}/log")
    assert r.status_code == 200 and r.json()["text"].startswith("W wifi")
    app.state.board["answer"] = "timeout"
    assert (await c.post(f"/api/devices/{DEV}/log")).status_code == 504
    assert (await c.post("/api/devices/cb-ffffff/log")).status_code == 404
    assert calls == [DEV, DEV]


async def test_custom_order_is_stored_and_listed(client):
    """#197: PUT /fleet/order persists positions; unlisted boards go last; a
    board that appears later is appended; an unknown id is ignored."""
    c, sessions, _, _ = client
    reg = c.app.state.registry
    for did in ("cb-000001", "cb-000002", "cb-000003"):
        reg.device(did)

    async def listed():
        return [d["device_id"] for d in (await c.get("/api/devices")).json()]

    r = await c.put("/api/fleet/order", json={"order": ["cb-000003", "cb-000001", "cb-ffffff"]})
    assert r.status_code == 200, r.text
    assert r.json()["order"][:2] == ["cb-000003", "cb-000001"]  # placed first, in order
    assert "cb-ffffff" not in r.json()["order"]                  # unknown id ignored
    got = await listed()
    assert got[:2] == ["cb-000003", "cb-000001"]
    assert got.index("cb-000002") > 1                            # unplaced → after
    reg.device("cb-000000")                                      # a new board: after every placed one
    got = await listed()
    assert got.index("cb-000000") > got.index("cb-000001")
    # in the DB, so it survives a restart
    async with sessions() as s:
        assert (await s.get(Device, "cb-000003")).sort_order == 0
        assert (await s.get(Device, "cb-000001")).sort_order == 1
