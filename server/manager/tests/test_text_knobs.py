"""T_STR knobs (pin map v2, #84): the board publishes pin_<slot> as an HA
`text` entity with `pattern` + `max` (app_config.c). The editor schema and
validate() take both from discovery; a dead key's empty discovery drops it."""

import json

from budka_manager.discovery import parse_discovery
from budka_manager.registry import Registry

DEV = "cb-0a1b2c"
# exactly what app_config.c publishes (PM_FN_MAX - 1 = 15)
PATTERN = r"^[a-z0-9_]+(\.[1-8])?$"


def _text(key: str, **extra) -> bytes:
    return json.dumps(
        {
            "name": f"Pin {key}",
            "uniq_id": f"{DEV}_cfg_{key}",
            "stat_t": f"{DEV}/state/cfg/{key}",
            "cmd_t": f"{DEV}/cmd/cfg/{key}",
            "pattern": PATTERN,
            "max": 15,
            "icon": "mdi:gpio",
            "avty_t": f"{DEV}/state/availability",
            "dev": {"ids": [DEV]},
            "ent_cat": "config",
            **extra,
        }
    ).encode()


def _reg(key: str = "pin_d4", value: bytes = b"i2c0_sda", **extra) -> Registry:
    reg = Registry()
    e = parse_discovery("text", f"cfg_{key}", _text(key, **extra))
    assert e is not None
    reg.on_discovery(DEV, e, f"cfg_{key}")
    reg.on_state(DEV, f"cfg/{key}", value)
    return reg


def test_text_entity_becomes_a_text_item():
    item = _reg().devices[DEV].config_items()["pin_d4"]
    assert item.type == "text"
    assert item.value == "i2c0_sda"
    assert item.pattern == PATTERN
    assert item.max == 15
    assert item.command_topic == f"{DEV}/cmd/cfg/pin_d4"


def test_validate_uses_pattern_and_length():
    item = _reg().devices[DEV].config_items()["pin_d4"]
    for ok in ("none", "soil", "soil.2", "pump.1", "i2c0_sda", "capture_led"):
        assert item.validate(ok) is None, ok
    for bad in ("Soil", "soil.9", "soil.", "soil 2", "", "pump.1;x"):
        assert item.validate(bad) is not None, bad
    assert "longer than 15" in (item.validate("a" * 16) or "")


def test_text_without_pattern_checks_length_only():
    reg = Registry()
    raw = json.loads(_text("note"))
    del raw["pattern"]
    e = parse_discovery("text", "cfg_note", json.dumps(raw).encode())
    assert e is not None
    reg.on_discovery(DEV, e, "cfg_note")
    item = reg.devices[DEV].config_items()["note"]
    assert item.pattern is None
    assert item.validate("Anything Goes") is None
    assert item.validate("x" * 16) is not None


def test_uncompilable_pattern_is_left_to_the_board():
    item = _reg(pattern="(unclosed").devices[DEV].config_items()["pin_d4"]
    assert item.validate("whatever") is None


def test_dead_key_tombstone_drops_the_item():
    # an unmapped slot / unconfigured expander: empty retained discovery
    reg = _reg("pin_x10", b"pump.1")
    assert "pin_x10" in reg.devices[DEV].config_items()
    reg.on_discovery(DEV, None, "cfg_pin_x10")
    assert "pin_x10" not in reg.devices[DEV].config_items()


def test_public_entity_carries_the_pattern():
    e = parse_discovery("text", "cfg_pin_d4", _text("pin_d4"))
    assert e is not None
    assert e.public()["pattern"] == PATTERN
