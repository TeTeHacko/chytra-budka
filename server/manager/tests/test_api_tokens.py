"""API tokens (#141): the integration tests the review made a merge condition.

Two boards, cookie + bearer together, direct calls past the HTTP layer (what
the MCP tools will do), revocation while a connection is open, refused
web-login / local-link / ota, safe caching, and a proof that every
authenticated route is classified."""

from __future__ import annotations

import asyncio
import json
import logging
from datetime import timedelta
from types import MappingProxyType, SimpleNamespace

import httpx
import pytest
from budka_manager import audit, authz, db, principal
from budka_manager import tokens as tokens_mod
from budka_manager.api import create_app
from budka_manager.api import ws as ws_mod
from budka_manager.auth import check_session
from budka_manager.bus import Bus
from budka_manager.models import ApiToken, AuditLog, Base, Photo, utcnow
from budka_manager.mqtt.client import MqttService
from budka_manager.registry import Registry
from budka_manager.settings import get_settings
from fastapi import HTTPException
from sqlalchemy import select

A = "cb-aaaaaa"
B = "cb-bbbbbb"
HDR = {"X-CB-CSRF": "1", "Origin": "https://t"}


class FakeMqtt(MqttService):
    """The real MqttService (authorization included) with the broker cut off."""

    def __init__(self, settings, registry, bus):
        super().__init__(settings, registry, bus, archiver=None)
        self.sent: list[tuple[str, str]] = []

    async def _publish(self, topic, payload, retain=False):
        self.sent.append((topic, payload.decode() if isinstance(payload, bytes) else str(payload)))
        if "/cmd/cfg/" in topic:
            dev, _, key = topic.partition("/cmd/cfg/")
            self._pending_cfg[(dev, key)].set_result(str(payload))


@pytest.fixture
async def world(tmp_path, monkeypatch):
    pw = tmp_path / "pw"
    pw.write_text("right-horse")
    (tmp_path / "sec").write_text("s" * 32)
    for k, v in {
        "CB_AUTH_MODE": "password",
        "CB_OPERATOR_PASSWORD_FILE": str(pw),
        "CB_SESSION_SECRET_FILE": str(tmp_path / "sec"),
        "CB_API_TOKENS": "on",
        "CB_API_ALLOW_NETS": "127.0.0.0/8",
        "CB_ENROLL_MODE": "off",
        "CB_ARCHIVE_ROOT": str(tmp_path / "photos"),
        "CB_DB_URL": f"sqlite+aiosqlite:///{tmp_path}/t.db",
        "CB_UI_DANGER_DEVICES": "*",
    }.items():
        monkeypatch.setenv(k, v)
    monkeypatch.delenv("CB_OIDC_ISSUER", raising=False)
    get_settings.cache_clear()
    db._engine = None
    db._session_factory = None
    principal.LIMITER = principal.FailLimiter(max_fails=10, window_s=300)
    principal._last_used.clear()
    audit._failed_rows.clear()
    async with db.get_engine().begin() as conn:
        await conn.run_sync(Base.metadata.create_all)

    root = tmp_path / "photos"
    async with db.session_factory()() as s:
        for dev in (A, B):
            mt = dev.removeprefix("cb-")
            rel = f"{mt}/20261104/101010_1_pir.jpg"
            (root / mt / "20261104").mkdir(parents=True)
            (root / rel).write_bytes(b"jpg")
            s.add(
                Photo(
                    device_id=dev,
                    seq=1,
                    day="20261104",
                    rel_path=rel,
                    size=3,
                    trigger="pir",
                    taken="20261104101010",
                )
            )
        await s.commit()

    app = create_app()
    registry = Registry()
    for d in (A, B):
        registry.device(d)
    bus = Bus()
    mqtt = FakeMqtt(get_settings(), registry, bus)
    app.state.registry, app.state.bus, app.state.mqtt = registry, bus, mqtt
    app.state.enroll_service = None
    transport = httpx.ASGITransport(app=app, client=("127.0.0.1", 5000))
    async with httpx.AsyncClient(transport=transport, base_url="https://t") as c:
        yield SimpleNamespace(c=c, app=app, mqtt=mqtt, bus=bus, registry=registry, root=root)
    await db.get_engine().dispose()
    get_settings.cache_clear()


async def login(w) -> None:
    r = await w.c.post("/api/login", json={"password": "right-horse"})
    assert r.status_code == 200


async def mint(w, **body) -> str:
    """A token minted the way the SPA does (session + CSRF headers)."""
    body = {"name": "t", "scope": "control", **body}
    r = await w.c.post("/api/tokens", json=body, headers=HDR)
    assert r.status_code == 201, r.text
    return r.json()["token"]


def bearer(tok: str) -> dict[str, str]:
    return {"Authorization": f"Bearer {tok}"}


def ws_headers(tok: str) -> dict[str, str]:
    return {"authorization": f"Bearer {tok}"}  # a real WebSocket's headers are case-insensitive


async def anon(w) -> httpx.AsyncClient:
    """The same app, no cookies."""
    return httpx.AsyncClient(transport=w.c._transport, base_url="https://t")


async def audit_rows(w, operation: str) -> list[AuditLog]:
    async with db.session_factory()() as s:
        return list(
            (await s.scalars(select(AuditLog).where(AuditLog.operation == operation))).all()
        )


async def test_revoke_all_of_a_user(world):
    w = world
    await login(w)
    t1, t2 = await mint(w, name="a"), await mint(w, name="b")
    c = await anon(w)
    assert (await c.get("/api/devices", headers=bearer(t1))).status_code == 200
    assert (await w.c.post("/api/tokens/revoke-all", json={})).status_code == 403  # CSRF
    r = await w.c.post("/api/tokens/revoke-all", json={}, headers=HDR)
    assert r.status_code == 200 and r.json() == {"revoked": 2}
    for t in (t1, t2):
        assert (await c.get("/api/devices", headers=bearer(t))).status_code == 401
    # a token cannot do it, and a second run finds nothing
    assert (await w.c.post("/api/tokens/revoke-all", json={}, headers=HDR)).json() == {"revoked": 0}
    t3 = await mint(w, scope="control")
    r = await c.post("/api/tokens/revoke-all", json={}, headers={**bearer(t3), **HDR})
    assert r.status_code == 403
    # by owner_sub (another user's tokens)
    listed = (await w.c.get("/api/tokens")).json()["tokens"]
    sub = next(t for t in listed if t["status"] == "active")
    r = await w.c.post("/api/tokens/revoke-all", json={"owner_sub": sub["owner_sub"]}, headers=HDR)
    assert r.json() == {"revoked": 1}


# --- issuing ---------------------------------------------------------------


async def test_issue_needs_session_csrf_and_the_switch(world, monkeypatch):
    w = world
    assert (await w.c.post("/api/tokens", json={"name": "x"}, headers=HDR)).status_code == 401
    await login(w)
    # no CSRF header / foreign origin
    assert (await w.c.post("/api/tokens", json={"name": "x"})).status_code == 403
    r = await w.c.post("/api/tokens", json={"name": "x"}, headers={**HDR, "Origin": "https://evil"})
    assert r.status_code == 403
    r = await w.c.post(
        "/api/tokens",
        json={"name": "x"},
        headers={"X-CB-CSRF": "1"},  # no Origin at all
    )
    assert r.status_code == 403
    # off by default
    monkeypatch.setenv("CB_API_TOKENS", "off")
    get_settings.cache_clear()
    assert (await w.c.post("/api/tokens", json={"name": "x"}, headers=HDR)).status_code == 403
    # never in auth mode "off"
    monkeypatch.setenv("CB_API_TOKENS", "on")
    monkeypatch.setenv("CB_AUTH_MODE", "off")
    get_settings.cache_clear()
    assert (await w.c.post("/api/tokens", json={"name": "x"}, headers=HDR)).status_code == 403


async def test_expiry_is_mandatory_and_capped(world):
    w = world
    await login(w)
    r = await w.c.post("/api/tokens", json={"name": "x"}, headers=HDR)
    assert r.status_code == 201
    days = (
        __import__("datetime").datetime.fromisoformat(r.json()["expires_at"].rstrip("Z")) - utcnow()
    ).days
    assert 88 <= days <= 90
    assert (
        await w.c.post("/api/tokens", json={"name": "x", "days": 366}, headers=HDR)
    ).status_code == 422
    assert (
        await w.c.post("/api/tokens", json={"name": "x", "days": 0}, headers=HDR)
    ).status_code == 422
    assert (
        await w.c.post("/api/tokens", json={"name": "x", "scope": "danger"}, headers=HDR)
    ).status_code == 422


async def test_secret_is_shown_once_and_stored_hashed(world, caplog):
    w = world
    await login(w)
    caplog.set_level(logging.INFO)
    r = await w.c.post("/api/tokens", json={"name": "ci"}, headers=HDR)
    tok = r.json()["token"]
    assert r.headers["cache-control"] == "no-store"
    listing = (await w.c.get("/api/tokens")).json()
    assert tok not in json.dumps(listing) and "token" not in listing["tokens"][0]
    async with db.session_factory()() as s:
        row = await s.scalar(select(ApiToken))
        assert row.secret_hash != tok and tok not in row.secret_hash and len(row.secret_hash) == 64
        rows = (await s.scalars(select(AuditLog))).all()
    assert tok not in caplog.text
    assert all(tok not in json.dumps(r.detail or "") for r in rows)
    assert row.owner_iss == "password" and row.owner_sub == "operator"


# --- bearer rules ----------------------------------------------------------


async def test_cookie_plus_bearer_bearer_wins_and_never_falls_back(world):
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    # cookie + valid token: the token is who is acting (and read cannot write)
    r = await w.c.get("/api/whoami", headers=bearer(tok))
    assert r.json()["kind"] == "token"
    r = await w.c.post(f"/api/devices/{A}/command/photo", headers=bearer(tok))
    assert r.status_code == 403  # scope read; the cookie's operator rights do not apply
    # cookie + BAD token: 401, not the cookie's session
    bad = "cbt_" + "0" * 10 + "_" + "A" * 43
    assert (await w.c.get("/api/whoami", headers=bearer(bad))).status_code == 401
    # Basic is not a token attempt: ignored (cookie works), nothing counted
    n0 = len(await audit_rows(w, "auth.bearer"))
    for _ in range(12):  # past the limiter's 10 failures
        r = await w.c.get("/api/devices", headers={"Authorization": "Basic abc"})
        assert r.status_code == 200
    anon_c = await anon(w)
    assert (
        await anon_c.get("/api/devices", headers={"Authorization": "Basic abc"})
    ).status_code == 401  # no cookie: plain "not authenticated", not 429
    assert len(await audit_rows(w, "auth.bearer")) == n0
    # cookie alone still works
    assert (await w.c.get("/api/whoami")).json()["kind"] == "session"


async def test_revoked_expired_unknown_all_look_the_same(world):
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    tid = tok.split("_")[1]
    c = await anon(w)
    assert (await c.get("/api/devices", headers=bearer(tok))).status_code == 200
    r = await w.c.delete(f"/api/tokens/{tid}", headers=HDR)
    assert r.status_code == 200 and r.json()["status"] == "revoked"
    a = await c.get("/api/devices", headers=bearer(tok))
    b = await c.get("/api/devices", headers=bearer("cbt_" + "1" * 10 + "_" + "B" * 43))
    assert a.status_code == b.status_code == 401 and a.json() == b.json()
    # expired
    tok2 = await mint(w, scope="read")
    async with db.session_factory()() as s:
        row = await s.get(ApiToken, tok2.split("_")[1])
        row.expires_at = utcnow() - timedelta(seconds=1)
        await s.commit()
    assert (await c.get("/api/devices", headers=bearer(tok2))).status_code == 401


async def test_tokens_off_refuses_a_valid_token(world, monkeypatch):
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    monkeypatch.setenv("CB_API_TOKENS", "off")
    get_settings.cache_clear()
    c = await anon(w)
    assert (await c.get("/api/devices", headers=bearer(tok))).status_code == 401


async def _no_rows(operation_prefix: str = "") -> int:
    async with db.session_factory()() as s:
        rows = (await s.scalars(select(AuditLog).where(AuditLog.actor_kind == "token"))).all()
    return len([r for r in rows if r.operation.startswith(operation_prefix)])


async def test_outside_the_allowed_networks_looks_like_an_invalid_token(world, monkeypatch):
    """A leaked token must not be confirmable as live from the internet: same
    401 as for a made-up token, no database lookup, no audit row."""
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    monkeypatch.setenv("CB_API_ALLOW_NETS", "10.0.0.0/8")
    get_settings.cache_clear()
    c = await anon(w)
    good = await c.get("/api/devices", headers=bearer(tok))
    fake = await c.get("/api/devices", headers=bearer("cbt_" + "4" * 10 + "_" + "E" * 43))
    assert good.status_code == fake.status_code == 401 and good.json() == fake.json()
    assert good.headers.get("www-authenticate") == fake.headers.get("www-authenticate")
    assert await _no_rows() == 0
    # the operator's browser session is not subject to the token network rule
    assert (await w.c.get("/api/devices")).status_code == 200


async def test_tokens_off_skips_the_bearer_path_entirely(world, monkeypatch):
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    monkeypatch.setenv("CB_API_TOKENS", "off")
    get_settings.cache_clear()

    async def boom(*a, **k):
        raise AssertionError("the token table was touched while tokens are off")

    monkeypatch.setattr(principal.tokens, "lookup", boom)
    c = await anon(w)
    assert (await c.get("/api/devices", headers=bearer(tok))).status_code == 401
    assert await _no_rows() == 0


async def test_switching_tokens_off_closes_open_connections(world, monkeypatch):
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    async with db.session_factory()() as s:
        assert await tokens_mod.is_live(s, tok.split("_")[1])
        monkeypatch.setenv("CB_API_TOKENS", "off")
        get_settings.cache_clear()
        assert not await tokens_mod.is_live(s, tok.split("_")[1])


async def test_failed_bearer_attempts_back_off_and_fold_into_one_audit_row(world):
    w = world
    c = await anon(w)
    bad = "cbt_" + "2" * 10 + "_" + "C" * 43
    codes = [(await c.get("/api/devices", headers=bearer(bad))).status_code for _ in range(12)]
    assert codes[:10] == [401] * 10 and codes[10:] == [429, 429]
    async with db.session_factory()() as s:
        rows = (await s.scalars(select(AuditLog).where(AuditLog.operation == "auth.bearer"))).all()
    assert len(rows) == 1 and json.loads(rows[0].detail)["count"] == 10


# --- two boards ------------------------------------------------------------


async def test_token_for_board_a_sees_nothing_of_board_b(world):
    w = world
    await login(w)
    tok = await mint(w, devices=[A])
    c = await anon(w)
    h = bearer(tok)
    assert [d["device_id"] for d in (await c.get("/api/devices", headers=h)).json()] == [A]
    assert (await c.get(f"/api/devices/{A}", headers=h)).status_code == 200
    for path in (f"/api/devices/{B}", f"/api/devices/{B}/config", f"/api/devices/{B}/photo/latest"):
        assert (await c.get(path, headers=h)).status_code == 404, path
    g = (await c.get("/api/gallery", headers=h)).json()
    assert {p["device_id"] for p in g["photos"]} == {A} and g["devices"] == [A] and g["total"] == 1
    assert (await c.get("/api/gallery", params={"device": B}, headers=h)).status_code == 404
    pa = g["photos"][0]["url"]
    assert (await c.get(pa, headers=h)).status_code == 200
    assert (await c.get(pa.replace("aaaaaa", "bbbbbb"), headers=h)).status_code == 404
    assert (await c.post(f"/api/devices/{B}/command/photo", headers=h)).status_code == 404
    assert (
        await c.put(f"/api/devices/{B}/config/vad_enabled", json={"value": "1"}, headers=h)
    ).status_code == 404
    assert (await c.patch(f"/api/devices/{B}", json={"name": "x"}, headers=h)).status_code == 404
    assert not [t for t, _ in w.mqtt.sent if t.startswith(B)]
    # the operator still sees both
    assert len((await w.c.get("/api/devices")).json()) == 2
    # a request for board A works and is audited with the token
    assert (await c.post(f"/api/devices/{A}/command/photo", headers=h)).status_code == 202
    assert (A + "/cmd/photo", "") in w.mqtt.sent


async def test_allow_list_applies_to_every_websocket_message(world):
    w = world
    await login(w)
    tok = await mint(w, devices=[A], scope="read")

    class FakeWS:
        def __init__(self, headers):
            self.headers, self.cookies, self.client = headers, {}, SimpleNamespace(host="127.0.0.1")
            self.app = w.app
            self.sent, self.closed = [], None

        async def accept(self):
            pass

        async def send_json(self, m):
            self.sent.append(m)

        async def close(self, code=1000):
            self.closed = code

    sock = FakeWS(ws_headers(tok))
    task = asyncio.create_task(ws_mod.ws(sock))
    await asyncio.sleep(0.3)
    if task.done():
        task.result()
    assert sock.sent[0] == {"t": "hello", "devices": [A]}
    w.bus.publish("device", id=B, patch={"status": "x"})
    w.bus.publish("device", id=A, patch={"status": "ok"})
    w.bus.publish("version", note="no device")  # no device: never to a token
    await asyncio.sleep(0.05)
    assert [m["id"] for m in sock.sent[1:]] == [A]
    task.cancel()
    # a connection with a bad bearer is refused, whatever cookie it has
    bad = FakeWS(ws_headers("cbt_" + "3" * 10 + "_" + "D" * 43))
    await ws_mod.ws(bad)
    assert bad.closed == 4401


async def test_revocation_closes_an_open_websocket(world, monkeypatch):
    w = world
    await login(w)
    tok = await mint(w, scope="read")
    monkeypatch.setattr(ws_mod, "RECHECK_S", 0.05)

    class FakeWS:
        headers = ws_headers(tok)
        cookies = MappingProxyType({})
        client = SimpleNamespace(host="127.0.0.1")
        app = w.app

        def __init__(self):
            self.closed = None

        async def accept(self):
            pass

        async def send_json(self, m):
            pass

        async def close(self, code=1000):
            self.closed = code

    sock = FakeWS()
    task = asyncio.create_task(ws_mod.ws(sock))
    await asyncio.sleep(0.1)
    assert not task.done()
    assert (await w.c.delete(f"/api/tokens/{tok.split('_')[1]}", headers=HDR)).status_code == 200
    await asyncio.wait_for(task, 2)
    assert sock.closed == 4401


# --- what a token can never do --------------------------------------------


async def test_session_only_operations_refuse_a_token(world):
    w = world
    await login(w)
    tok = await mint(w, scope="control")
    c = await anon(w)
    h = bearer(tok)
    calls = [
        ("GET", f"/api/devices/{A}/web-login", None),
        ("POST", f"/api/devices/{A}/web-login", {}),
        ("POST", "/api/fleet/web-login", {}),
        ("PUT", "/api/fleet/order", {"order": []}),
        ("POST", f"/api/devices/{A}/log", None),
        ("GET", f"/api/devices/{A}/local-link", None),
        ("GET", "/api/enroll/pending", None),
        ("POST", f"/api/enroll/{A}/approve", None),
        ("DELETE", f"/api/devices/{A}?confirm={A}", None),
        ("DELETE", "/api/photos/1?confirm=" + A, None),
        ("PUT", f"/api/devices/{A}/prusa", {}),
        ("POST", f"/api/devices/{A}/wifi", {"action": "x"}),
        ("POST", f"/api/devices/{A}/cert", {}),
        ("PUT", f"/api/devices/{A}/config", {"items": []}),
        ("GET", f"/api/devices/{A}/live", None),
        ("GET", "/api/tokens", None),
        ("POST", "/api/tokens", {"name": "x"}),
        ("DELETE", f"/api/tokens/{tok.split('_')[1]}", None),
        ("GET", "/api/audit", None),
    ]
    for method, path, body in calls:
        r = await c.request(method, path, json=body, headers={**h, **HDR})
        assert r.status_code == 403, (method, path, r.status_code, r.text)
    assert w.mqtt.sent == []


async def test_forbidden_commands_and_keys_with_a_token(world):
    w = world
    await login(w)
    tok = await mint(w, scope="control")
    c = await anon(w)
    h = bearer(tok)
    for name in ("ota", "reboot", "alarm", "pcm", "cfg_reset", "factory_reset"):
        r = await c.post(f"/api/devices/{A}/command/{name}", json={"confirm": A}, headers=h)
        assert r.status_code == 403, name
    for key in ("pin_d4_fn", "pin_x10_pwr", "sd_enabled", "board", "uart_baud", "pwr1_mode"):
        r = await c.put(
            f"/api/devices/{A}/config/{key}", json={"value": "1", "confirm": A}, headers=h
        )
        assert r.status_code in (403, 404), key  # 404: key unknown in this registry
    assert w.mqtt.sent == []


async def test_direct_calls_past_the_http_layer_are_checked_too(world):
    """What an MCP tool does: no router, straight to the service."""
    w = world
    p = authz.Principal(
        kind="token", subject="token:mcp", token_id="x", scope="control", devices=frozenset({A})
    )
    for name in ("ota", "reboot", "factory_reset"):
        with pytest.raises(HTTPException) as e:
            await w.mqtt.command(A, name, principal=p)
        assert e.value.status_code == 403
    with pytest.raises(HTTPException) as e:
        await w.mqtt.command(B, "photo", principal=p)
    assert e.value.status_code == 404
    with pytest.raises(HTTPException) as e:
        await w.mqtt.set_cfg(A, "pin_d4_fn", "i2c0_sda", principal=p)
    assert e.value.status_code == 403
    read_only = authz.Principal(kind="token", subject="token:ro", scope="read")
    with pytest.raises(HTTPException) as e:
        await w.mqtt.command(A, "photo", principal=read_only)
    assert e.value.status_code == 403
    assert w.mqtt.sent == []
    await w.mqtt.command(A, "photo", principal=p)  # allowed: control, board A, safe command
    assert w.mqtt.sent == [(f"{A}/cmd/photo", "")]


# --- public / cache / classification --------------------------------------


async def test_version_stays_public_and_protected_responses_are_not_public_cache(world):
    w = world
    c = await anon(w)
    r = await c.get("/api/version")
    assert r.status_code == 200 and "private" not in r.headers.get("cache-control", "")
    assert (await c.get("/healthz")).status_code == 200
    assert (await c.get("/api/devices")).status_code == 401
    await login(w)
    for path in ("/api/devices", "/api/gallery", f"/api/devices/{A}", "/api/tokens", "/api/whoami"):
        cc = (await w.c.get(path)).headers["cache-control"]
        assert "no-store" in cc or "private" in cc, path
    g = (await w.c.get("/api/gallery")).json()["photos"][0]["url"]
    cc = (await w.c.get(g)).headers["cache-control"]
    assert "private" in cc and "public" not in cc


async def test_every_authenticated_route_is_classified(world):
    """Find the routes behind the operator login by asking each one without a
    credential (they answer 401 "not authenticated"), then require every one
    to be either in TOKEN_ROUTES or in SESSION_ONLY. A new route fails here
    until someone decides."""
    c = await anon(world)
    seen = set()
    for path, ops in world.app.openapi()["paths"].items():
        url = path.replace("{", "").replace("}", "")  # any value fits a path parameter
        for method in ops:
            if method.upper() not in {"GET", "POST", "PUT", "PATCH", "DELETE"}:
                continue
            r = await c.request(method.upper(), url, json={} if method != "get" else None)
            if r.status_code == 401 and r.json() == {"detail": "not authenticated"}:
                seen.add((method.upper(), path))
    classified = set(authz.TOKEN_ROUTES) | set(authz.SESSION_ONLY)
    assert not set(authz.TOKEN_ROUTES) & set(authz.SESSION_ONLY)
    assert seen, "found no authenticated routes: the probe is broken"
    assert seen - classified == set(), (
        f"unclassified authenticated routes: {sorted(seen - classified)}"
    )
    # (a route that only exists for the WebSocket or the SPA mount is not in the OpenAPI schema)
    stale = classified - seen - {("GET", "/api/events")}
    assert stale == set(), f"stale entries: {sorted(stale)}"
    for op in authz.TOKEN_ROUTES.values():
        assert op in authz.OPS


async def test_writes_and_refusals_are_audited_with_the_token_not_the_secret(world):
    w = world
    await login(w)
    tok = await mint(w, devices=[A], name="ci-smoke")
    c = await anon(w)
    await c.post(f"/api/devices/{A}/command/photo", headers=bearer(tok))
    await c.post(f"/api/devices/{A}/command/ota", headers=bearer(tok))
    await c.post(f"/api/devices/{B}/command/photo", headers=bearer(tok))
    async with db.session_factory()() as s:
        rows = (await s.scalars(select(AuditLog).where(AuditLog.actor == "token:ci-smoke"))).all()
    got = {(r.operation, r.device_id, r.result) for r in rows}
    assert ("command.send", A, "202") in got
    assert ("command.send", A, "403") in got
    assert ("command.send", B, "404") in got
    assert all(tok not in json.dumps([r.detail, r.operation, r.actor]) for r in rows)
    ok = next(r for r in rows if r.result == "202")
    assert json.loads(ok.detail) == {"command": "photo"} and ok.token_id == tok.split("_")[1]


def test_session_identity_cookie_roundtrip(world):
    st = get_settings()
    from budka_manager.auth import make_session, session_identity

    assert session_identity(st, make_session(st, "alice", "https://kc/realms/x", "uuid-1")) == (
        "https://kc/realms/x",
        "uuid-1",
    )
    assert check_session(st, make_session(st, "alice", "https://kc/realms/x", "uuid-1")) == "alice"
    assert session_identity(st, make_session(st, "operator")) == ("password", "operator")


async def test_config_writes_by_tokens_are_a_positive_allow_list(world):
    w = world
    p = authz.Principal(kind="token", subject="token:cfg", token_id="x", scope="control")
    for key in (
        "vad_enabled",
        "cam_quality",
        "mjpg_quality",
        "ir_agc_thresh",
        "oled_enabled",
        "status_led_en",
        "tlapse_min",
        "power_profile",
        "ui_lang",
        "cap_beep_en",
    ):
        res = await w.mqtt.set_cfg(A, key, "1", principal=p)
        assert res["value"] == "1", key
    sent = len(w.mqtt.sent)
    for key in (
        "bq_ichg_ma",
        "bat_cut_mv",
        "pump_dose_s",
        "pump1_on",
        "ota_enabled",
        "ble_enabled",
        "ds_sleep_s",
        "ds_wake_s",
        "sd_keep_days",
        "sd_autoprune",
        "cam_enabled",
        "pin_d4_fn",
        "pwr1_mode",
        "board",
        "wifi_listen_iv",
        "oled_sleep_s",
        "something_new_and_unlisted",
    ):
        with pytest.raises(HTTPException) as e:
            await w.mqtt.set_cfg(A, key, "1", principal=p)
        assert e.value.status_code == 403, key
    assert len(w.mqtt.sent) == sent


async def test_a_token_cannot_force_a_config_value(world):
    w = world
    await login(w)
    tok = await mint(w, scope="control")
    c = await anon(w)
    r = await c.put(
        f"/api/devices/{A}/config/vad_enabled",
        json={"value": "99", "force": True},
        headers=bearer(tok),
    )
    assert r.status_code == 403
    assert w.mqtt.sent == []
    p = authz.Principal(kind="token", subject="token:cfg", token_id="x", scope="control")
    with pytest.raises(HTTPException) as e:
        authz.authorize_config(p, A, "vad_enabled", force=True)
    assert e.value.status_code == 403


async def test_token_policy_runs_before_the_danger_gate(world, caplog):
    """No danger-gate answer and no "by token" log line for a command or key a
    token may not use (the gate would otherwise tell it which boards are
    danger devices)."""
    w = world
    await login(w)
    tok = await mint(w, scope="control")
    c = await anon(w)
    caplog.set_level(logging.INFO)
    r = await c.post(f"/api/devices/{A}/command/factory_reset", json={}, headers=bearer(tok))
    assert r.status_code == 403 and "not available to API tokens" in r.text
    r = await c.put(f"/api/devices/{A}/config/pin_d4_fn", json={"value": "x"}, headers=bearer(tok))
    assert r.status_code == 403 and "not available to API tokens" in r.text
    assert "factory_reset by" not in caplog.text and "cfg pin_d4_fn" not in caplog.text


async def test_audit_is_pruned_while_running(world, monkeypatch):
    monkeypatch.setenv("CB_AUDIT_MAX_ROWS", "5")
    get_settings.cache_clear()
    monkeypatch.setattr(audit, "PRUNE_EVERY", 3)
    audit._inserts = 0
    for i in range(12):
        await audit.record(actor_kind="session", actor="op", operation=f"op{i}", result="200")
    await asyncio.sleep(0.5)
    async with db.session_factory()() as s:
        n = len((await s.scalars(select(AuditLog))).all())
    assert n <= 8, n  # the cap is 5; a prune runs every 3 inserts, so a little can be pending
