"""#209: cmd/power from the manager — session yes, API token no, payload checked."""

from __future__ import annotations

import json
from types import SimpleNamespace

import httpx
import pytest
from budka_manager import authz
from budka_manager.api import devices
from budka_manager.mqtt.client import ALLOWED_COMMANDS, DANGER_COMMANDS
from budka_manager.registry import Registry
from budka_manager.settings import get_settings
from fastapi import FastAPI, HTTPException

DEV = "cb-0a1b2c"


@pytest.fixture
async def client(monkeypatch):
    monkeypatch.setenv("CB_AUTH_MODE", "off")
    get_settings.cache_clear()
    app = FastAPI()
    app.include_router(devices.router)
    app.state.registry = Registry()
    app.state.registry.device(DEV)
    sent: list[tuple[str, str, str]] = []

    async def command(device_id, name, payload="", principal=None):
        sent.append((device_id, name, payload))

    app.state.mqtt = SimpleNamespace(command=command)
    app.state.sent = sent
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        yield c, sent


def test_power_is_a_safe_command_not_a_danger_one():
    assert "power" in ALLOWED_COMMANDS and "power" not in DANGER_COMMANDS


@pytest.mark.parametrize("op", ["on", "off", "cycle"])
async def test_a_session_can_switch_a_rail(client, op):
    c, sent = client
    pl = json.dumps({"ch": 3, "op": op})
    r = await c.post(f"/api/devices/{DEV}/command/power", json={"payload": pl})
    assert r.status_code == 202
    assert sent == [(DEV, "power", pl)]


@pytest.mark.parametrize(
    "payload",
    [
        None,
        "",
        "on",
        "{}",
        '{"ch":0,"op":"on"}',
        '{"ch":9,"op":"on"}',
        '{"ch":"2","op":"on"}',
        '{"ch":true,"op":"on"}',
        '{"ch":2,"op":"toggle"}',
        '{"ch":2,"op":"on","x":1}',
        "not json",
    ],
)
async def test_a_bad_payload_is_refused_before_publishing(client, payload):
    c, sent = client
    r = await c.post(f"/api/devices/{DEV}/command/power", json={"payload": payload})
    assert r.status_code == 422
    assert sent == []


def test_an_api_token_may_not_switch_power():
    tok = authz.Principal(kind="token", subject="t", token_id="x", scope="control")
    with pytest.raises(HTTPException) as e:
        authz.authorize_command(tok, DEV, "power", '{"ch":1,"op":"on"}')
    assert e.value.status_code == 403
    assert "power" not in authz.TOKEN_COMMANDS
