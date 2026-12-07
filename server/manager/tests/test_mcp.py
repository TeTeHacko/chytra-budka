"""MCP endpoint (#141 phase 2): the same tokens and policy as REST, over
streamable HTTP. The fixture and helpers are the token tests' (two boards, a
fake broker, a real MqttService)."""

from __future__ import annotations

import asyncio
import io
import json
from types import SimpleNamespace

import pytest
from budka_manager import authz, db, mcp_endpoint
from budka_manager.models import AuditLog, Photo
from PIL import Image
from sqlalchemy import select
from test_api_tokens import HDR, A, B, anon, bearer, login, mint
from test_api_tokens import world as _world  # noqa: F401  (the fixture)

H = {"Accept": "application/json, text/event-stream", "Content-Type": "application/json"}


@pytest.fixture
async def world(_world):  # noqa: F811
    """The token tests' world plus the running MCP session manager."""
    w = _world

    def item(key, bad=None):
        return SimpleNamespace(
            key=key, value="1", validate=lambda v, bad=bad: "out of range" if v == bad else None
        )

    for d in w.registry.devices.values():
        d.config_items = lambda: {
            "cam_quality": item("cam_quality", bad="99"),
            "vad_enabled": item("vad_enabled"),
            "ota_enabled": item("ota_enabled"),
            "board": item("board"),
        }
    # the manager's task group must be entered and left in one task, which a
    # fixture's setup and teardown are not: give it a task of its own
    up, stop = asyncio.Event(), asyncio.Event()

    async def runner():
        async with w.app.state.mcp.manager.run():
            up.set()
            await stop.wait()

    task = asyncio.create_task(runner())
    await asyncio.wait_for(up.wait(), 5)
    yield w
    stop.set()
    await task


_id = 0


async def rpc(c, tok, method, params=None, headers=None):
    global _id
    _id += 1
    body = {"jsonrpc": "2.0", "id": _id, "method": method, "params": params or {}}
    return await c.post(
        "/mcp", content=json.dumps(body), headers={**H, **bearer(tok), **(headers or {})}
    )


async def call(c, tok, tool, **args):
    r = await rpc(c, tok, "tools/call", {"name": tool, "arguments": args})
    assert r.status_code == 200, (r.status_code, r.text)
    return r.json()["result"]


def text(result) -> str:
    return result["content"][0]["text"]


async def audit_mcp(w) -> list[AuditLog]:
    async with db.session_factory()() as s:
        return list(
            (
                await s.scalars(
                    select(AuditLog).where(AuditLog.surface == "mcp").order_by(AuditLog.id)
                )
            ).all()
        )


async def setup(w, **mint_args):
    await login(w)
    tok = await mint(w, **mint_args)
    return tok, await anon(w)


# --- the gate ---------------------------------------------------------------


async def test_no_token_wrong_method_foreign_origin_and_cookie_only(world):
    w = world
    c = await anon(w)
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list"})
    r = await c.post("/mcp", content=body, headers=H)
    assert r.status_code == 401 and r.headers["www-authenticate"] == "Bearer"
    await login(w)  # the operator's cookie is not a credential here
    assert (await w.c.post("/mcp", content=body, headers=H)).status_code == 401
    tok = await mint(w)
    assert (await c.get("/mcp", headers=bearer(tok))).status_code == 405
    assert (await c.delete("/mcp", headers=bearer(tok))).status_code == 405
    r = await rpc(c, tok, "tools/list", headers={"Origin": "https://evil.example"})
    assert r.status_code == 403
    r = await rpc(c, tok, "tools/list", headers={"Origin": "https://t"})  # this site: fine
    assert r.status_code == 200
    # a made-up token: 401 exactly like REST, and /mcp/ answers like /mcp
    bad = "cbt_" + "0" * 10 + "_" + "A" * 43
    assert (await rpc(c, bad, "tools/list")).status_code == 401
    assert (await c.post("/mcp/", content=body, headers={**H, **bearer(tok)})).status_code == 200


async def test_outside_the_networks_or_with_tokens_off_is_the_same_401(world, monkeypatch):
    from budka_manager.settings import get_settings

    w = world
    tok, c = await setup(w)
    monkeypatch.setenv("CB_API_ALLOW_NETS", "10.0.0.0/8")
    get_settings.cache_clear()
    assert (await rpc(c, tok, "tools/list")).status_code == 401
    monkeypatch.setenv("CB_API_ALLOW_NETS", "127.0.0.0/8")
    monkeypatch.setenv("CB_API_TOKENS", "off")
    get_settings.cache_clear()
    assert (await rpc(c, tok, "tools/list")).status_code == 401
    assert await audit_mcp(w) == []


async def test_oversized_and_malformed_bodies(world):
    w = world
    tok, c = await setup(w)
    big = json.dumps(
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"x": "y" * 70_000}}
    )
    assert (await c.post("/mcp", content=big, headers={**H, **bearer(tok)})).status_code == 413
    assert (await c.post("/mcp", content=b"{nope", headers={**H, **bearer(tok)})).status_code == 400
    batch = json.dumps([{"jsonrpc": "2.0", "id": 1, "method": "tools/list"}])
    assert (await c.post("/mcp", content=batch, headers={**H, **bearer(tok)})).status_code == 400


# --- what a token sees --------------------------------------------------------


async def test_tool_list_follows_the_scope(world):
    w = world
    rtok, c = await setup(w, scope="read")
    ctok = await mint(w, scope="control")
    r = await rpc(c, rtok, "tools/list")
    read = {t["name"] for t in r.json()["result"]["tools"]}
    assert read == {"list_devices", "get_device", "get_gallery", "get_photo"}
    r = await rpc(c, ctok, "tools/list")
    full = {t["name"] for t in r.json()["result"]["tools"]}
    assert full == set(authz.TOOLS)
    assert all(
        t["inputSchema"]["additionalProperties"] is False for t in r.json()["result"]["tools"]
    )


async def test_a_read_token_cannot_call_a_write_tool(world):
    w = world
    tok, c = await setup(w, scope="read")
    for name, args in (
        ("take_photo", {"device_id": A}),
        ("send_command", {"device_id": A, "command": "beep"}),
        ("set_config", {"device_id": A, "key": "vad_enabled", "value": "1"}),
    ):
        r = await rpc(c, tok, "tools/call", {"name": name, "arguments": args})
        assert r.status_code == 403, name  # a plain 403 from the gate
    # a tool that does not exist is the same 403
    r = await rpc(c, tok, "tools/call", {"name": "reboot", "arguments": {"device_id": A}})
    assert r.status_code == 403
    assert w.mqtt.sent == []
    rows = await audit_mcp(w)
    assert [r.result for r in rows] == ["403"] * 4 and rows[0].operation == "mcp.take_photo"
    assert all(r.token_id == tok.split("_")[1] for r in rows)


async def test_handlers_check_again_when_the_gate_is_skipped(world):
    """The policy is not the gate's alone: a handler reached directly refuses
    the same calls (a call that bypasses the HTTP layer, #141 review)."""
    w = world
    p = authz.Principal(kind="token", subject="token:r", token_id="x", scope="read")
    app = SimpleNamespace(state=w.app.state)
    for fn, args in (
        (mcp_endpoint._take_photo, {"device_id": A}),
        (mcp_endpoint._send_command, {"device_id": A, "command": "beep"}),
        (mcp_endpoint._set_config, {"device_id": A, "key": "vad_enabled", "value": "1"}),
    ):
        with pytest.raises(Exception) as e:
            await fn(app, p, args)
        assert getattr(e.value, "status_code", getattr(e.value, "status", None)) == 403
    assert w.mqtt.sent == []


async def test_one_board_token_cannot_touch_another(world):
    w = world
    tok, c = await setup(w, scope="control", devices=[A])
    r = json.loads(text(await call(c, tok, "list_devices")))
    assert [d["device_id"] for d in r["devices"]] == [A]
    for name, args in (
        ("get_device", {"device_id": B}),
        ("take_photo", {"device_id": B}),
        ("send_command", {"device_id": B, "command": "beep", "payload": "440,100"}),
        ("set_config", {"device_id": B, "key": "vad_enabled", "value": "1"}),
        ("get_gallery", {"device_id": B}),
        ("get_photo", {"device_id": B}),
    ):
        res = await call(c, tok, name, **args)
        assert res["isError"] and text(res).startswith("error 404"), name
    assert w.mqtt.sent == []
    # the gallery without a filter shows only A; a photo id of B is "not found"
    g = json.loads(text(await call(c, tok, "get_gallery")))
    assert {p["device_id"] for p in g["photos"]} == {A} and g["total"] == 1
    async with db.session_factory()() as s:
        b_id = await s.scalar(select(Photo.id).where(Photo.device_id == B))
    res = await call(c, tok, "get_photo", id=b_id)
    assert res["isError"] and text(res).startswith("error 404")
    # and A works
    assert not (await call(c, tok, "take_photo", device_id=A))["isError"]
    assert w.mqtt.sent == [(f"{A}/cmd/photo", "")]


# --- the tools -----------------------------------------------------------------


async def test_read_tools(world):
    w = world
    tok, c = await setup(w, scope="read")
    d = json.loads(text(await call(c, tok, "get_device", device_id=A)))
    assert d["device_id"] == A and d["config"]["cam_quality"] == "1"
    assert "web_pass" not in json.dumps(d) and "security" not in d
    g = json.loads(text(await call(c, tok, "get_gallery", per_page=1)))
    assert g["total"] == 2 and len(g["photos"]) == 1 and g["pages"] == 2
    assert set(g["photos"][0]) == {"id", "device_id", "taken_at", "trigger", "size"}
    res = await call(c, tok, "get_photo", device_id=A)
    img, meta = res["content"]
    assert img["type"] == "image" and img["mimeType"] == "image/jpeg"
    assert json.loads(meta["text"])["device_id"] == A
    # arguments are validated: unknown field, bad id, bad range
    for bad in ({"device_id": A, "x": 1}, {"device_id": "nope"}, {"per_page": 999}):
        res = await call(c, tok, "get_gallery", **bad)
        assert res["isError"] and "422" in text(res), bad
    assert (await call(c, tok, "get_device", device_id="cb-ffffff"))["isError"]


async def test_a_big_photo_is_downscaled_under_the_cap(world):
    w = world
    tok, c = await setup(w, scope="read")
    import os

    noise = Image.frombytes("RGB", (2000, 1500), os.urandom(2000 * 1500 * 3))
    buf = io.BytesIO()
    noise.save(buf, "JPEG", quality=95)
    assert len(buf.getvalue()) > mcp_endpoint.MAX_PHOTO_BYTES
    async with db.session_factory()() as s:
        row = await s.scalar(select(Photo).where(Photo.device_id == A))
    (w.root / row.rel_path).write_bytes(buf.getvalue())
    res = await call(c, tok, "get_photo", id=row.id)
    import base64

    raw = base64.b64decode(res["content"][0]["data"])
    assert len(raw) <= mcp_endpoint.MAX_PHOTO_BYTES
    assert Image.open(io.BytesIO(raw)).format == "JPEG"


async def test_commands_payloads_and_config_policy(world):
    w = world
    tok, c = await setup(w, scope="control")
    ok = await call(c, tok, "send_command", device_id=A, command="beep", payload="440,100")
    assert not ok["isError"] and (f"{A}/cmd/beep", "440,100") in w.mqtt.sent
    await call(c, tok, "send_command", device_id=A, command="melody", payload="523:150,659")
    # not allowed for a token: schema enum refuses the name before any policy
    for cmd in ("reboot", "ota", "factory_reset", "pcm", "alarm"):
        res = await call(c, tok, "send_command", device_id=A, command=cmd)
        assert res["isError"] and "422" in text(res), cmd
    # payload validation: melody / sfx / photo / beep
    n = len(w.mqtt.sent)
    for cmd, payload in (
        ("melody", ",".join(["440:100"] * 41)),  # > 40 notes
        ("melody", "440:5001"),  # too long a note
        ("melody", "440:5000," * 7 + "440:5000"),  # 40 s
        ("melody", "99999"),  # frequency
        ("melody", "a:b"),
        ("sfx", ""),
        ("photo", "x"),
        ("snapshot", "{}"),
        ("beep", "440,99999"),
        ("beep", "loud"),
    ):
        res = await call(c, tok, "send_command", device_id=A, command=cmd, payload=payload)
        assert res["isError"] and text(res).startswith("error 422"), (cmd, payload)
    assert len(w.mqtt.sent) == n
    # config: allow-list, validation, no danger keys
    assert not (await call(c, tok, "set_config", device_id=A, key="vad_enabled", value="1"))[
        "isError"
    ]
    for key in ("ota_enabled", "board", "pin_d4_fn", "cam_enabled", "unlisted_key"):
        res = await call(c, tok, "set_config", device_id=A, key=key, value="1")
        assert res["isError"] and text(res).startswith("error 403"), key
    res = await call(c, tok, "set_config", device_id=A, key="cam_quality", value="99")
    assert res["isError"] and "422" in text(res)


async def test_payload_limits_apply_to_rest_tokens_too(world):
    w = world
    tok, c = await setup(w, scope="control")
    r = await c.post(
        f"/api/devices/{A}/command/melody", json={"payload": "440:9999"}, headers=bearer(tok)
    )
    assert r.status_code == 422
    r = await c.post(
        f"/api/devices/{A}/command/melody", json={"payload": "440:100"}, headers=bearer(tok)
    )
    assert r.status_code == 202
    # the operator's session keeps the board's own clamping
    await login(w)
    r = await w.c.post(f"/api/devices/{A}/command/melody", json={"payload": "440:9999"})
    assert r.status_code == 202


# --- revocation and audit ----------------------------------------------------------


async def test_revoking_a_token_mid_session_stops_the_next_call(world):
    w = world
    tok, c = await setup(w, scope="control")
    assert not (await call(c, tok, "list_devices"))["isError"]
    tid = tok.split("_")[1]
    assert (await w.c.delete(f"/api/tokens/{tid}", headers=HDR)).status_code == 200
    r = await rpc(c, tok, "tools/call", {"name": "list_devices", "arguments": {}})
    assert r.status_code == 401
    assert (await rpc(c, tok, "tools/list")).status_code == 401
    # revoke-all does the same for every token of the user
    t2, t3 = await mint(w), await mint(w)
    assert (await w.c.post("/api/tokens/revoke-all", json={}, headers=HDR)).json()["revoked"] == 2
    for t in (t2, t3):
        assert (await rpc(c, t, "tools/list")).status_code == 401


async def test_audit_rows_for_tool_calls_carry_no_content(world):
    w = world
    tok, c = await setup(w, scope="control", devices=[A])
    await call(c, tok, "take_photo", device_id=A)
    await call(c, tok, "send_command", device_id=A, command="melody", payload="523:150")
    await call(c, tok, "set_config", device_id=A, key="vad_enabled", value="7")
    await call(c, tok, "get_device", device_id=B)  # refused: 404
    await call(c, tok, "send_command", device_id=A, command="beep", payload="1,1")
    rows = await audit_mcp(w)
    got = [(r.operation, r.device_id, r.result) for r in rows]
    assert got == [
        ("mcp.take_photo", A, "ok"),
        ("mcp.send_command", A, "ok"),
        ("mcp.set_config", A, "ok"),
        ("mcp.get_device", B, "404"),
        ("mcp.send_command", A, "422"),  # beep 1,1: a note shorter than 10 ms
    ]
    blob = json.dumps([[r.operation, r.actor, r.detail, r.device_id, r.ip] for r in rows])
    assert tok not in blob and "523:150" not in blob and '"7"' not in blob
    assert json.loads(rows[1].detail) == {"tool": "send_command", "command": "melody"}
    assert json.loads(rows[2].detail) == {"tool": "set_config", "key": "vad_enabled"}
    assert all(r.actor_kind == "token" and r.token_id == tok.split("_")[1] for r in rows)
    # the operator can read them over REST, a token cannot
    api = (await w.c.get("/api/audit")).json()
    assert any(a["surface"] == "mcp" and a["operation"] == "mcp.take_photo" for a in api)


async def test_every_tool_has_an_operation_and_the_scope_table_agrees(world):
    assert set(mcp_endpoint.TOOL_DEFS) == set(authz.TOOLS) == set(mcp_endpoint._HANDLERS)
    for tool, op in authz.TOOLS.items():
        assert op in authz.OPS, tool
        ro = mcp_endpoint.TOOL_DEFS[tool].annotations.readOnlyHint
        assert ro == (authz.OPS[op] == "read"), tool


# --- review findings (#141) -------------------------------------------------------


async def test_origin_is_compared_to_the_public_url_not_to_a_spoofed_host(world, monkeypatch):
    from budka_manager.settings import get_settings

    w = world
    tok, c = await setup(w)
    monkeypatch.setenv("CB_PUBLIC_BASE_URL", "https://cb.example")
    get_settings.cache_clear()
    ok = {"Origin": "https://cb.example", "Host": "cb.example"}
    assert (await rpc(c, tok, "tools/list", headers=ok)).status_code == 200
    # DNS rebinding: the attacker's name in both Origin and Host
    evil = {"Origin": "https://evil.example", "Host": "evil.example"}
    assert (await rpc(c, tok, "tools/list", headers=evil)).status_code == 403
    # right host, wrong scheme
    http = {"Origin": "http://cb.example", "Host": "cb.example"}
    assert (await rpc(c, tok, "tools/list", headers=http)).status_code == 403
    # the REST CSRF check shares the rule
    await login(w)
    r = await w.c.post(
        "/api/tokens",
        json={"name": "x"},
        headers={**HDR, "Origin": "https://evil.example", "Host": "evil.example"},
    )
    assert r.status_code == 403


async def test_audit_fields_are_bounded_and_responses_are_not_cached(world):
    w = world
    tok, c = await setup(w)
    r = await rpc(c, tok, "tools/list")
    assert r.headers["cache-control"] == "private, no-store"
    r = await rpc(
        c, tok, "tools/call", {"name": "x" * 5000, "arguments": {"device_id": "d" * 5000}}
    )
    assert r.status_code == 403 and r.headers["cache-control"] == "private, no-store"
    res = await call(c, tok, "get_device", device_id="d" * 5000)  # fails validation, still audited
    assert res["isError"]
    for row in await audit_mcp(w):
        assert len(row.operation) <= 96 and (row.device_id is None or len(row.device_id) <= 16)
        assert len(json.dumps(row.detail)) < 400


async def test_get_photo_does_not_tell_an_unknown_board_from_a_missing_photo(world):
    w = world
    tok, c = await setup(w, devices=[A])
    msgs = set()
    for dev in (B, "cb-ffffff"):  # outside the allow-list, and not a board at all
        res = await call(c, tok, "get_photo", device_id=dev)
        assert res["isError"]
        msgs.add(text(res))
    assert msgs == {"error 404: no such photo"}
