"""#134: the config list comes from the board's retained meta/cfg/<key> (t +
range/options/pattern) when it sends one — wiring keys are read-only sensors in
HA discovery now — and from discovery for firmware without `t` (v0.19.x)."""

import json

from budka_manager.discovery import parse_discovery
from budka_manager.registry import Registry

DEV = "cb-0a1b2c"
PATTERN = r"^[a-z0-9_]+(\.[1-8])?$"


def _meta(reg: Registry, key: str, **m) -> None:
    reg.on_meta(DEV, f"cfg/{key}", json.dumps({"g": "pins", "o": 1, "en": key, **m}).encode())


def _sensor(reg: Registry, key: str, value: bytes) -> None:
    """what fw publishes for a wiring key: read-only sensor, same object_id, no cmd_t"""
    raw = json.dumps(
        {
            "name": f"Pin {key}",
            "uniq_id": f"{DEV}_cfg_{key}",
            "stat_t": f"{DEV}/state/cfg/{key}",
            "ent_cat": "diagnostic",
            "avty_t": f"{DEV}/state/availability",
            "dev": {"ids": [DEV]},
        }
    ).encode()
    e = parse_discovery("sensor", f"cfg_{key}", raw)
    assert e is not None
    reg.on_discovery(DEV, e, f"cfg_{key}")
    reg.on_state(DEV, f"cfg/{key}", value)


def test_wiring_text_key_comes_from_meta_with_its_value():
    reg = Registry()
    _sensor(reg, "pin_d4", b"i2c0_sda")
    _meta(reg, "pin_d4", t="text", re=PATTERN, len=15, w=True)
    item = reg.device(DEV).config_items()["pin_d4"]
    assert (item.type, item.value, item.pattern, item.max) == ("text", "i2c0_sda", PATTERN, 15)
    assert item.command_topic == f"{DEV}/cmd/cfg/pin_d4"
    assert item.validate("pir.2") is None
    assert item.validate("Bad Name") is not None


def test_wiring_bool_select_int_from_meta():
    reg = Registry()
    _meta(reg, "pin_d0_inv", t="bool", w=True)
    _meta(reg, "board", t="select", opt=["auto", "classic", "rev4", "garden"], w=True)
    _meta(reg, "pwr1_mode", t="int", min=0, max=4, step=1, w=True)
    items = reg.device(DEV).config_items()
    assert items["pin_d0_inv"].type == "bool" and items["pin_d0_inv"].validate("ON") is None
    assert items["board"].options == ["auto", "classic", "rev4", "garden"]
    assert items["board"].validate("rev4") is None and items["board"].validate("x") is not None
    assert items["pwr1_mode"].type == "number" and items["pwr1_mode"].validate("9") is not None


def test_meta_only_device_still_lists_the_pins():
    reg = Registry()
    for k in ("pin_d0", "pin_d1", "xp1_type"):
        _meta(
            reg,
            k,
            t="text" if k.startswith("pin") else "select",
            re=PATTERN,
            len=15,
            opt=["none", "tca9534"],
        )
    assert set(reg.device(DEV).config_items()) == {"pin_d0", "pin_d1", "xp1_type"}


def test_meta_beats_discovery_and_old_firmware_keeps_discovery():
    reg = Registry()
    # editable switch from discovery (non-wiring key), meta says the same → one item
    raw = json.dumps(
        {
            "name": "VAD",
            "uniq_id": f"{DEV}_cfg_vad_enabled",
            "stat_t": f"{DEV}/state/cfg/vad_enabled",
            "cmd_t": f"{DEV}/cmd/cfg/vad_enabled",
            "dev": {"ids": [DEV]},
            "ent_cat": "config",
        }
    ).encode()
    e = parse_discovery("switch", "cfg_vad_enabled", raw)
    assert e is not None
    reg.on_discovery(DEV, e, "cfg_vad_enabled")
    reg.on_state(DEV, "cfg/vad_enabled", b"ON")
    # old firmware: meta without `t` (g/o/labels only) → discovery item stays untouched
    _meta(reg, "vad_enabled", g="audio")
    item = reg.device(DEV).config_items()["vad_enabled"]
    assert (item.type, item.value, item.name) == ("bool", "ON", "VAD")
    # new firmware: the same key with t → meta schema, value still from the entity
    _meta(reg, "vad_enabled", t="bool")
    item = reg.device(DEV).config_items()["vad_enabled"]
    assert (item.type, item.value) == ("bool", "ON")


def test_empty_meta_drops_the_key():
    reg = Registry()
    _meta(reg, "pin_d9", t="text", re=PATTERN, len=15)
    assert "pin_d9" in reg.device(DEV).config_items()
    reg.on_meta(DEV, "cfg/pin_d9", b"")
    assert "pin_d9" not in reg.device(DEV).config_items()


def test_select_without_options_is_not_offered():
    reg = Registry()
    _meta(reg, "board", t="select")
    assert "board" not in reg.device(DEV).config_items()


def test_def_and_description_pass_through_untouched():
    """#187: the UI reads def/dcs/den straight from the retained meta."""
    reg = Registry()
    _meta(reg, "ir_agc_thresh", t="int", min=0, max=99, **{"def": 30, "dcs": "cs", "den": "en"})
    m = reg.device(DEV).cfg_meta["ir_agc_thresh"]
    assert (m["def"], m["dcs"], m["den"]) == (30, "cs", "en")
