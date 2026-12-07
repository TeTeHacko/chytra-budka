"""Retained state and retained discovery arrive in no fixed order after a
manager (re)start — a config value that beats its entity must not be lost."""

import json

from budka_manager.discovery import parse_discovery
from budka_manager.registry import Registry

DEV = "cb-0a1b2c"


def _select(key: str) -> bytes:
    return json.dumps(
        {
            "name": key,
            "uniq_id": f"{DEV}_{key}",
            "obj_id": f"{DEV}_{key}",
            "stat_t": f"{DEV}/state/cfg/{key}",
            "cmd_t": f"{DEV}/cmd/cfg/{key}",
            "ops": ["none", "button", "i2c0_sda"],
            "ent_cat": "config",
            "dev": {"ids": [DEV]},
        }
    ).encode()


def _discover(reg: Registry, key: str) -> None:
    # Real topic: homeassistant/select/<dev>/cfg_<key>/config
    e = parse_discovery("select", f"cfg_{key}", _select(key))
    assert e is not None
    reg.on_discovery(DEV, e, f"cfg_{key}")


def test_state_before_discovery_is_kept():
    reg = Registry()
    reg.on_state(DEV, "cfg/pin_d4_fn", b"i2c0_sda")
    _discover(reg, "pin_d4_fn")
    item = reg.devices[DEV].config_items()["pin_d4_fn"]
    assert item.value == "i2c0_sda"


def test_discovery_before_state_still_works():
    reg = Registry()
    _discover(reg, "pin_d3_fn")
    reg.on_state(DEV, "cfg/pin_d3_fn", b"button")
    assert reg.devices[DEV].config_items()["pin_d3_fn"].value == "button"


def test_cfg_state_does_not_leak_into_scalars():
    reg = Registry()
    reg.on_state(DEV, "cfg/pin_d4_fn", b"i2c0_sda")
    assert "cfg/pin_d4_fn" not in reg.devices[DEV].scalars


def _sensor(obj: str, stat: str, attr: str | None = None):
    cfg = {"name": obj, "uniq_id": f"{DEV}_{obj}", "stat_t": stat, "dev": {"ids": [DEV]}}
    if attr:
        cfg["json_attr_t"] = attr
    return parse_discovery("sensor", obj, json.dumps(cfg).encode())


def test_claimed_state_leaves_scalars():
    # #90: state before discovery landed in scalars and stayed there next to
    # the entity — the overview showed "Motion events" twice.
    reg = Registry()
    reg.on_state(DEV, "motion_count", b"53")
    reg.on_discovery(DEV, _sensor("motion_count", f"{DEV}/state/motion_count"), "motion_count")
    dev = reg.devices[DEV]
    assert "motion_count" not in dev.scalars
    assert dev.entities[f"{DEV}_motion_count"].value == "53"


def test_state_and_attributes_on_one_topic_update_the_value():
    # #90: fw_version uses one topic for both; the value froze at the first one.
    reg = Registry()
    t = f"{DEV}/state/fw_version"
    reg.on_discovery(DEV, _sensor("fw_version", t, t), "fw_version")
    reg.on_state(DEV, "fw_version", b'{"version":"v0.17.1-91"}')
    reg.on_state(DEV, "fw_version", b'{"version":"v0.18.1"}')
    e = reg.devices[DEV].entities[f"{DEV}_fw_version"]
    assert e.attributes == {"version": "v0.18.1"}
    assert "v0.18.1" in (e.value or "")


def test_stale_sleeping_marker_does_not_beat_online():
    # #90: firmware before the awake marker left {"sleeping":true} retained.
    reg = Registry()
    reg.on_state(DEV, "ds", b'{"sleeping":true,"next_wake_s":900}')
    reg.on_state(DEV, "availability", b"online")
    assert reg.devices[DEV].status == "online"
    reg.on_state(DEV, "availability", b"offline")
    assert reg.devices[DEV].status == "sleeping"
    reg.on_state(DEV, "ds", b'{"sleeping":false,"next_wake_s":0}')
    assert reg.devices[DEV].status == "offline"


def test_cleared_retained_state_drops_the_key():
    # #139: the board clears the retained state of a pir.N that is gone with an
    # empty payload; the overview listed "motion_3" blank forever.
    reg = Registry()
    reg.on_state(DEV, "motion_3", b"off")
    reg.on_state(DEV, "motion_4", b"off")
    assert set(reg.devices[DEV].scalars) == {"motion_3", "motion_4"}
    reg.on_state(DEV, "motion_3", b"")
    assert set(reg.devices[DEV].scalars) == {"motion_4"}
    assert f"{DEV}/state/motion_3" not in reg.devices[DEV].unclaimed
    # a claimed entity loses its value too
    reg.on_discovery(
        DEV, _sensor("motion_count_2", f"{DEV}/state/motion_count_2"), "motion_count_2"
    )
    reg.on_state(DEV, "motion_count_2", b"14")
    reg.on_state(DEV, "motion_count_2", b"")
    assert reg.devices[DEV].entities[f"{DEV}_motion_count_2"].value is None
    # a text knob may legitimately be empty: cfg/ is not cleared
    reg.on_state(DEV, "cfg/stream_url", b"")
    assert reg.devices[DEV].unclaimed[f"{DEV}/state/cfg/stream_url"] == ""


def test_diag_charger_kept_and_cleared():
    # fw #168: retained diag/charger JSON; an empty payload retracts it
    reg = Registry()
    body = {"input": "J1", "adc_ok": False, "vbus_mv": None, "chg": "idle"}
    reg.on_diag(DEV, "charger", json.dumps(body).encode())
    assert reg.device(DEV).charger == body
    reg.on_diag(DEV, "charger", b"")
    assert reg.device(DEV).charger is None
    reg.on_diag(DEV, "charger", b"not json")
    assert reg.device(DEV).charger is None
