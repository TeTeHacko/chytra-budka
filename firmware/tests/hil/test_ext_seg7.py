"""
test_ext_seg7 — a 7-segment display on expander outputs, driven as power
rails by tools/seg7.py (cb-ex05's J10 strip: BS-A554RD, common anode).

[attached] seg7 = { a = "x1?", …, g = "x1?" } names each segment's slot as wired;
its rail is the slot's pin_<slot> = power.N, with _inv ON and mode off. For every digit 0..9 and "off" the test sends the
tool's own cmd/power payloads and reads all seven pins back from the TCA9534
input register (/debug/pins): a lit segment's pin is LOW, a dark one HIGH.
That proves the driver, the pins and the digit table end to end; it can't
prove the glass lights (no light sensor on the rig — the owner's eyes, or the
ex04 camera, do that).
"""

from __future__ import annotations

import importlib.util
import json
import re
import time
from pathlib import Path

import hil_board
import pytest

TOOL = Path(__file__).resolve().parents[3] / "tools" / "seg7.py"


def _seg7_tool():
    spec = importlib.util.spec_from_file_location("seg7_tool", TOOL)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _wiring() -> dict | None:
    v = hil_board.current().attached.get("seg7")
    return v if isinstance(v, dict) and all(v.get(x) for x in "abcdefg") else None


def _levels(http, slots: list[str]) -> list[int]:
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    out = []
    for s in slots:
        m = re.search(rf"^{re.escape(s)} lvl=(-?\d+)$", r.text, re.M)
        assert m, f"{s} missing in /debug/pins:\n{r.text}"
        out.append(int(m.group(1)))
    return out


def test_every_digit_drives_its_segments(board_wired, http, mqtt_rec, bench_id):
    w = _wiring()
    if w is None:
        pytest.skip("no [attached] seg7 on this board")
    tool = _seg7_tool()
    seg_ch = tool.wiring(w, hil_board.current().cfg)  # segment → rail, as wired
    slots = [w[x] for x in tool.SEGMENTS]  # segment → slot, a..g
    try:
        for digit in [*"0123456789", "off"]:
            for payload in tool.commands(digit, seg_ch):
                mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps(payload), qos=1)
            want = [0 if lit else 1 for lit in tool.segments(digit).values()]
            end = time.time() + 5.0
            got = _levels(http, slots)
            while got != want and time.time() < end:
                time.sleep(0.3)
                got = _levels(http, slots)
            assert got == want, (
                f"digit {digit!r}: pins a..g read {got}, want {want} (0 = segment lit, active-low)"
            )
    finally:
        for payload in tool.commands("off", seg_ch):
            mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps(payload), qos=1)
