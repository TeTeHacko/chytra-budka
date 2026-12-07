"""
test_ha_discovery — the wiring keys are read-only in Home Assistant (#134).

The cfg keys that rewire the board (pin_*, xpK_*, pwrN_mode, board, … — the
manager's DANGER_CFG_RE) must not be editable from HA: they are published as
diagnostic `sensor`s with no command topic, and their old editable entity is
cleared. The manager builds its editor from `meta/cfg/<key>` instead, so every
live key's meta carries its schema (`t`, plus range / options / pattern).
"""

from __future__ import annotations

import json
import time

import pytest

pytestmark = [pytest.mark.sta_mode]

EDITABLE = ("switch", "text", "number", "select")
TYPES = {"bool", "int", "float", "select", "text"}


def _latest(mqtt_rec, match) -> dict[str, bytes]:
    out: dict[str, bytes] = {}
    with mqtt_rec._lock:
        for t, p, _ts in mqtt_rec._messages:
            if match(t):
                out[t] = p
    return {t: p for t, p in out.items() if p}


def test_wiring_keys_are_read_only_in_ha(mqtt_rec, bench_id):
    disc = f"homeassistant/+/{bench_id}/+/config"
    mqtt_rec._client.subscribe(disc)
    time.sleep(3.0)  # retained replay
    try:
        metas = _latest(mqtt_rec, lambda t: t.startswith(f"{bench_id}/meta/cfg/"))
        configs = _latest(mqtt_rec, lambda t: t.startswith("homeassistant/") and bench_id in t)
    finally:
        mqtt_rec._client.unsubscribe(disc)
    assert metas, "no retained meta/cfg/* from the board"

    wiring, bad_schema = [], []
    for topic, raw in metas.items():
        key = topic.rsplit("/", 1)[1]
        m = json.loads(raw.decode())
        if m.get("t") not in TYPES:
            bad_schema.append(f"{key}: t={m.get('t')!r}")
        elif m["t"] == "select" and not m.get("opt"):
            bad_schema.append(f"{key}: select without opt")
        elif m["t"] in ("int", "float") and not all(f in m for f in ("min", "max", "step")):
            bad_schema.append(f"{key}: {m['t']} without min/max/step")
        elif m["t"] == "text" and not m.get("re"):
            bad_schema.append(f"{key}: text without re")
        if m.get("w"):
            wiring.append(key)
    assert not bad_schema, "meta/cfg without a usable schema: " + "; ".join(bad_schema)
    assert "board" in wiring and any(k.startswith("pin_") for k in wiring), wiring

    problems = []
    for key in wiring:
        sensor = configs.get(f"homeassistant/sensor/{bench_id}/cfg_{key}/config")
        if sensor is None:
            problems.append(f"{key}: no read-only sensor")
        elif "cmd_t" in json.loads(sensor.decode()):
            problems.append(f"{key}: sensor has a cmd_t")
        for comp in EDITABLE:
            if f"homeassistant/{comp}/{bench_id}/cfg_{key}/config" in configs:
                problems.append(f"{key}: still an editable HA {comp}")
    assert not problems, "\n".join(problems)

    # an ordinary knob stays editable
    assert f"homeassistant/switch/{bench_id}/cfg_vad_enabled/config" in configs
