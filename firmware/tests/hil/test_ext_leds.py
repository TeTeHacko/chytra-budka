"""
test_ext_leds — LEDs on expander outputs, switched as power rails (cb-ex05's
J10 strip, 2026-11-10).

Each LED in the manifest's [attached] leds = [{slot, ch, colour}] sits on a
TCA9534 output mapped to power.<ch> with mode off and pin_<slot>_inv = ON (the
owner wired 3.3 V → resistor → LED → GP pin, so the TCA sinks: on = pin LOW).
The test switches each rail with cmd/power and reads the pin back from the
expander's input register (/debug/pins "x10 lvl=0"), which follows the pin
even as an output. That proves the driver and the pin; it can NOT prove the
LED lights — there is no light sensor on the rig, the owner's eyes did that.
"""

from __future__ import annotations

import json
import re
import time

import hil_board
import pytest


def _leds() -> list[dict]:
    return list(hil_board.current().attached.get("leds") or [])


def _xp_level(http, slot: str) -> int:
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    m = re.search(rf"^{re.escape(slot)} lvl=(-?\d+)$", r.text, re.M)
    assert m, f"{slot} missing in /debug/pins (firmware without the expander readback?):\n{r.text}"
    return int(m.group(1))


def _wait_level(http, slot: str, want: int, timeout: float = 5.0) -> int:
    end = time.time() + timeout
    lvl = _xp_level(http, slot)
    while lvl != want and time.time() < end:
        time.sleep(0.3)
        lvl = _xp_level(http, slot)
    return lvl


def _power(mqtt_rec, bench_id: str, ch: int, op: str) -> None:
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps({"ch": ch, "op": op}), qos=1)


@pytest.mark.parametrize("led", _leds() or [None], ids=lambda d: d["colour"] if d else "none")
def test_led_rail_drives_its_pin(board_wired, http, mqtt_rec, bench_id, led):
    if led is None:
        pytest.skip("no [attached] leds on this board")
    slot, ch = led["slot"], int(led["ch"])
    try:
        # off after the wiring (mode off): an active-low LED is dark = pin HIGH
        assert _wait_level(http, slot, 1) == 1, f"{led['colour']} ({slot}) not high/dark while off"
        _power(mqtt_rec, bench_id, ch, "on")
        assert _wait_level(http, slot, 0) == 0, (
            f"power.{ch} on, but {slot} is not LOW — the {led['colour']} LED (active-low) "
            "would stay dark"
        )
        _power(mqtt_rec, bench_id, ch, "off")
        assert _wait_level(http, slot, 1) == 1, f"power.{ch} off, but {slot} stays LOW (LED lit)"
    finally:
        _power(mqtt_rec, bench_id, ch, "off")
