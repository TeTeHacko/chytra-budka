"""Destructive device ops are gated server-side (CB_UI_DANGER_DEVICES + a
retyped device id), not just hidden in the UI."""

from __future__ import annotations

import asyncio
import base64
import json
from datetime import UTC, datetime, timedelta
from types import SimpleNamespace

import httpx
import pytest
from budka_manager.api import devices
from budka_manager.mqtt.client import EchoTimeout
from budka_manager.registry import Registry
from budka_manager.settings import get_settings
from fastapi import FastAPI

BENCH = "cb-005301"
FIELD = "cb-005302"


@pytest.fixture
async def client(monkeypatch):
    monkeypatch.setenv("CB_AUTH_MODE", "off")
    monkeypatch.setenv("CB_UI_DANGER_DEVICES", BENCH)
    monkeypatch.setattr(devices, "LATE_ECHO_S", 0.6)
    get_settings.cache_clear()

    sent: list[tuple[str, str, object]] = []

    async def command(device_id, name, payload="", **_):
        sent.append((device_id, name, payload))

    async def request(device_id, cmd, payload, answer):
        sent.append((device_id, cmd, json.loads(payload)))
        return {"status": "ok", "answer": answer}

    async def publish_raw(device_id, cmd, payload):
        sent.append((device_id, cmd, payload))

    async def set_cfg(device_id, key, value, **_):
        sent.append((device_id, "cfg", (key, value)))
        if value in ("silently-refused", "slow-board"):  # the board's refusal = no echo
            raise EchoTimeout()
        return {"value": value, "clamped": False}

    app = FastAPI()
    app.include_router(devices.router)
    registry = Registry()
    registry.device(BENCH)
    registry.device(FIELD)
    app.state.registry = registry
    app.state.mqtt = SimpleNamespace(
        command=command, request=request, publish_raw=publish_raw, set_cfg=set_cfg
    )
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        yield SimpleNamespace(post=c.post, put=c.put, sent=sent, registry=registry)
    get_settings.cache_clear()


async def test_factory_reset_refused_for_unlisted_device(client):
    r = await client.post(f"/api/devices/{FIELD}/command/factory_reset", json={"confirm": FIELD})
    assert r.status_code == 403
    assert client.sent == []


async def test_factory_reset_needs_the_retyped_id(client):
    r = await client.post(f"/api/devices/{BENCH}/command/factory_reset", json={})
    assert r.status_code == 422
    r = await client.post(f"/api/devices/{BENCH}/command/cfg_reset", json={"confirm": FIELD})
    assert r.status_code == 422
    assert client.sent == []
    r = await client.post(f"/api/devices/{BENCH}/command/factory_reset", json={"confirm": BENCH})
    assert r.status_code == 202
    assert client.sent == [(BENCH, "factory_reset", "")]


async def test_safe_commands_need_no_gate(client):
    r = await client.post(f"/api/devices/{FIELD}/command/alarm", json={"payload": "stop"})
    assert r.status_code == 202
    r = await client.post(f"/api/devices/{FIELD}/cert", json={"action": "show"})
    assert r.json() == {"status": "ok", "answer": "net"}
    r = await client.post(f"/api/devices/{FIELD}/endpoint", json={"action": "show"})
    assert r.status_code == 200
    r = await client.post(f"/api/devices/{FIELD}/oled-logo", json={"action": "test"})
    assert r.status_code == 202


@pytest.mark.parametrize(
    "path,body",
    [
        ("cert", {"action": "renew"}),
        ("endpoint", {"action": "clear"}),
        ("endpoint", {"action": "set", "set": {"ota_url": "https://x/"}}),
        ("wifi", {"action": "join", "ssid": "x", "password": "12345678"}),
        ("wifi", {"action": "revert"}),
        ("oled-logo", {"action": "clear"}),
    ],
)
async def test_gated_ops_refused_for_unlisted_device(client, path, body):
    r = await client.post(f"/api/devices/{FIELD}/{path}", json={**body, "confirm": FIELD})
    assert r.status_code == 403
    assert client.sent == []


async def test_pin_map_config_is_gated(client):
    items = {
        k: SimpleNamespace(key=k, validate=lambda v: None) for k in ("pin_d4_fn", "cam_quality")
    }
    for dev in (BENCH, FIELD):
        client.registry.device(dev).config_items = lambda: items
    r = await client.put(
        f"/api/devices/{FIELD}/config/pin_d4_fn", json={"value": "3", "confirm": FIELD}
    )
    assert r.status_code == 403
    r = await client.put(f"/api/devices/{BENCH}/config/pin_d4_fn", json={"value": "3"})
    assert r.status_code == 422
    r = await client.put(f"/api/devices/{FIELD}/config/cam_quality", json={"value": "10"})
    assert r.status_code == 200  # ordinary keys stay ungated
    r = await client.put(
        f"/api/devices/{BENCH}/config/pin_d4_fn", json={"value": "3", "confirm": BENCH}
    )
    assert r.status_code == 200
    assert client.sent == [
        (FIELD, "cfg", ("cam_quality", "10")),
        (BENCH, "cfg", ("pin_d4_fn", "3")),
    ]


async def test_wifi_join_payload(client):
    r = await client.post(
        f"/api/devices/{BENCH}/wifi",
        json={"action": "join", "ssid": "Budka-IoT", "password": "tajneheslo", "confirm": BENCH},
    )
    assert r.json()["answer"] == "wifi"
    assert client.sent == [(BENCH, "wifi", {"ssid": "Budka-IoT", "password": "tajneheslo"})]


async def test_endpoint_refuses_mixed_and_unknown_fields(client):
    for fields in ({"mqtt_uri": "mqtts://b:8883", "ota_url": "https://o/"}, {"nope": "x"}):
        r = await client.post(
            f"/api/devices/{BENCH}/endpoint",
            json={"action": "set", "set": fields, "confirm": BENCH},
        )
        assert r.status_code == 422
    assert client.sent == []


async def test_oled_logo_size_checked(client):
    bad = base64.b64encode(b"x" * 10).decode()
    r = await client.post(
        f"/api/devices/{BENCH}/oled-logo",
        json={"action": "set", "data_b64": bad, "confirm": BENCH},
    )
    assert r.status_code == 422
    good = base64.b64encode(bytes(1024)).decode()
    r = await client.post(
        f"/api/devices/{BENCH}/oled-logo",
        json={"action": "set", "data_b64": good, "confirm": BENCH},
    )
    assert r.status_code == 202
    assert client.sent == [(BENCH, "oled_logo", bytes(1024))]


def test_danger_keys_cover_pin_map_v1_and_v2():
    # #84 / PINMAP_V2 §8.7: a v2 board must not lose the confirm prompt
    from budka_manager.api.devices import DANGER_CFG_RE

    gated = [
        "pin_d4_fn",
        "pin_d0",
        "pin_d10",
        "pin_x10",
        "pin_x47",
        "pin_d3_inv",
        "pin_x12_pwr",
        "xp1_type",
        "xp2_addr",
        "xp1_irq",
        "xp_poll_ms",
        "sd_enabled",
        "oled_pwr",
        "pwr1_mode",
        "pwr2_mode",
        "pwr8_mode",
        "mc_pwr",
        "uart_baud",
        "board",
    ]
    free = [
        "cam_quality",
        "sd_min_free",
        "sd_keep_days",
        "oled_enabled",
        "pir_enabled",
        "pin_d4_fnx",
        "xp1_name",
        "pin_y1",
        "pump_dose_s",
        "pump_gap_min",
        "pump_max_on",
        "pump_max_s",
        "pwr1_name",
    ]
    assert [k for k in gated if not DANGER_CFG_RE.match(k)] == []
    assert [k for k in free if DANGER_CFG_RE.match(k)] == []


def _knobs(client, *keys, refuse=(), current=None):
    current = current or {}
    items = {
        k: SimpleNamespace(
            key=k, value=current.get(k), validate=lambda v, k=k: "bad" if k in refuse else None
        )
        for k in keys
    }
    for dev in (BENCH, FIELD):
        client.registry.device(dev).config_items = lambda: items


async def test_config_batch_is_gated_once(client):
    _knobs(client, "pin_d4", "cam_quality")
    batch = {"items": [{"key": "pin_d4", "value": "reed.1"}], "confirm": FIELD}
    r = await client.put(f"/api/devices/{FIELD}/config", json=batch)
    assert r.status_code == 403
    r = await client.put(f"/api/devices/{BENCH}/config", json={"items": batch["items"]})
    assert r.status_code == 422
    # ordinary keys alone need no gate, on any board
    r = await client.put(
        f"/api/devices/{FIELD}/config", json={"items": [{"key": "cam_quality", "value": "10"}]}
    )
    assert r.status_code == 200
    assert client.sent == [(FIELD, "cfg", ("cam_quality", "10"))]


async def test_config_batch_applies_in_the_boards_order(client):
    # x10's knobs are not announced yet: xp1_type comes first in the same batch
    _knobs(client, "pin_d4", "pin_d4_inv", "sd_enabled", "xp1_type", "board", "oled_pwr")
    items = [
        ("pin_x10_pwr", "2"),
        ("pin_x10", "pump.1"),
        ("oled_pwr", "1"),
        ("pin_d4", "reed.1"),
        ("pin_d4_inv", "ON"),
        ("sd_enabled", "OFF"),
        ("xp1_type", "1"),
        ("board", "1"),
    ]
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={"items": [{"key": k, "value": v} for k, v in items], "confirm": BENCH},
    )
    assert r.status_code == 200
    assert [s[2][0] for s in client.sent] == [
        "board",
        "xp1_type",
        "sd_enabled",
        "pin_d4_inv",
        "pin_x10",
        "pin_d4",
        "pin_x10_pwr",
        "oled_pwr",
    ]
    body = r.json()
    assert body["failed"] is None and body["not_sent"] == [] and len(body["applied"]) == 8


async def test_config_batch_stops_at_the_first_refusal(client):
    _knobs(client, "xp1_type", "pin_d4", "pin_d5", "pin_d6")
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [
                {"key": "pin_d5", "value": "none"},
                {"key": "pin_d4", "value": "silently-refused"},
                {"key": "pin_d6", "value": "buzzer"},
                {"key": "xp1_type", "value": "1"},
            ],
            "confirm": BENCH,
        },
    )
    assert r.status_code == 200
    body = r.json()
    assert [s[2][0] for s in client.sent] == ["xp1_type", "pin_d5", "pin_d4"]
    assert [a["key"] for a in body["applied"]] == ["xp1_type", "pin_d5"]
    assert body["failed"] == {"key": "pin_d4", "value": "silently-refused", "error": "no_echo"}
    assert body["not_sent"] == ["pin_d6=buzzer"]


async def test_config_batch_validates_everything_before_sending(client):
    _knobs(client, "pin_d4", "cam_quality", refuse=("cam_quality",))
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [{"key": "pin_d4", "value": "reed.1"}, {"key": "cam_quality", "value": "x"}],
            "confirm": BENCH,
        },
    )
    assert r.status_code == 422
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={"items": [{"key": "nope", "value": "1"}], "confirm": BENCH},
    )
    assert r.status_code == 404
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [{"key": "pin_d4", "value": "a"}, {"key": "pin_d4", "value": "b"}],
            "confirm": BENCH,
        },
    )
    assert r.status_code == 422
    assert client.sent == []


def _sent_steps(client):
    return [s[2] for s in client.sent]


async def test_config_batch_expander_type_and_address_change(client):
    # fw review #125: tca9534@0x20 -> pcf8574a@0x38 is refused in either order
    # (each set is checked against the cached other half) -> none, addr, type
    _knobs(
        client, "xp1_type", "xp1_addr", "pin_x10", current={"xp1_type": "tca9534", "xp1_addr": "32"}
    )
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [
                {"key": "pin_x10", "value": "reed.1"},
                {"key": "xp1_type", "value": "pcf8574a"},
                {"key": "xp1_addr", "value": "56"},
            ],
            "confirm": BENCH,
        },
    )
    assert r.status_code == 200 and r.json()["failed"] is None
    assert _sent_steps(client) == [
        ("xp1_type", "none"),
        ("xp1_addr", "56"),
        ("xp1_type", "pcf8574a"),
        ("pin_x10", "reed.1"),
    ]


async def test_config_batch_expander_address_swap(client):
    cur = {"xp1_type": "tca9534", "xp1_addr": "32", "xp2_type": "pcf8574", "xp2_addr": "33"}
    _knobs(client, *cur, current=cur)
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [{"key": "xp1_addr", "value": "33"}, {"key": "xp2_addr", "value": "32"}],
            "confirm": BENCH,
        },
    )
    assert r.status_code == 200
    assert _sent_steps(client) == [
        ("xp1_type", "none"),
        ("xp2_type", "none"),
        ("xp1_addr", "33"),
        ("xp2_addr", "32"),
        ("xp1_type", "tca9534"),  # unchanged types come back after the addresses
        ("xp2_type", "pcf8574"),
    ]


async def test_config_batch_new_and_removed_expanders(client):
    # a fresh expander needs no detour; one switched off is sent once
    cur = {"xp1_type": "none", "xp2_type": "tca9534"}
    _knobs(client, "xp1_type", "xp1_addr", "xp2_type", "board", current=cur)
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [
                {"key": "xp2_type", "value": "none"},
                {"key": "xp1_addr", "value": "39"},
                {"key": "xp1_type", "value": "tca9534"},
                {"key": "board", "value": "classic"},
            ],
            "confirm": BENCH,
        },
    )
    assert r.status_code == 200
    assert _sent_steps(client) == [
        ("board", "classic"),
        ("xp2_type", "none"),
        ("xp1_addr", "39"),
        ("xp1_type", "tca9534"),
    ]


async def test_config_batch_counts_a_late_echo_as_applied(client):
    """A slow board confirms after the echo timeout: the retained echo shows up
    during the grace period, so the batch goes on instead of failing (#164)."""
    _knobs(client, "pin_d1", "pin_d2")
    items = client.registry.device(BENCH).config_items()

    async def late():
        await asyncio.sleep(0.2)
        items["pin_d1"].value = "slow-board"

    task = asyncio.create_task(late())
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={
            "items": [
                {"key": "pin_d1", "value": "slow-board"},
                {"key": "pin_d2", "value": "pir.1"},
            ],
            "confirm": BENCH,
        },
    )
    await task
    body = r.json()
    assert body["failed"] is None and body["not_sent"] == []
    assert [a["key"] for a in body["applied"]] == ["pin_d1", "pin_d2"]
    assert body["applied"][0]["late"] is True


async def test_config_batch_refused_while_the_bench_lock_is_held(client):
    _knobs(client, "pin_d4")
    dev = client.registry.device(BENCH)
    body = {"items": [{"key": "pin_d4", "value": "reed.1"}], "confirm": BENCH}
    now = datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
    p = client.registry.on_state(
        BENCH,
        "lock",
        f'{{"held":true,"who":"fw HIL","since":"{now}","host":"server-host"}}'.encode(),
    )
    assert p == {"lock": dev.lock} and dev.lock["who"] == "fw HIL"
    r = await client.put(f"/api/devices/{BENCH}/config", json=body)
    assert r.status_code == 409 and "fw HIL" in r.json()["detail"]
    assert client.sent == []
    client.registry.on_state(BENCH, "lock", b"")  # released: retained topic cleared
    assert dev.lock is None
    assert (await client.put(f"/api/devices/{BENCH}/config", json=body)).status_code == 200


async def test_a_stale_bench_lock_does_not_block(client):
    _knobs(client, "pin_d4")
    old = (datetime.now(UTC) - timedelta(hours=4)).strftime("%Y-%m-%dT%H:%M:%SZ")
    client.registry.on_state(
        BENCH, "lock", f'{{"held":true,"who":"dead run","since":"{old}"}}'.encode()
    )
    r = await client.put(
        f"/api/devices/{BENCH}/config",
        json={"items": [{"key": "pin_d4", "value": "reed.1"}], "confirm": BENCH},
    )
    assert r.status_code == 200


async def test_the_lock_heartbeat_decides_staleness(client):
    _knobs(client, "pin_d4")
    body = {"items": [{"key": "pin_d4", "value": "reed.1"}], "confirm": BENCH}
    fmt = "%Y-%m-%dT%H:%M:%SZ"
    started = (datetime.now(UTC) - timedelta(hours=5)).strftime(fmt)
    beat = (datetime.now(UTC) - timedelta(minutes=2)).strftime(fmt)
    # a five-hour run that still beats: held
    client.registry.on_state(
        BENCH,
        "lock",
        f'{{"held":true,"who":"long run","since":"{started}","heartbeat":"{beat}"}}'.encode(),
    )
    assert (await client.put(f"/api/devices/{BENCH}/config", json=body)).status_code == 409
    # the beat froze 20 minutes ago: a dead holder
    dead = (datetime.now(UTC) - timedelta(minutes=20)).strftime(fmt)
    client.registry.on_state(
        BENCH,
        "lock",
        f'{{"held":true,"who":"killed","since":"{started}","heartbeat":"{dead}"}}'.encode(),
    )
    assert (await client.put(f"/api/devices/{BENCH}/config", json=body)).status_code == 200
