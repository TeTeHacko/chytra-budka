"""#180: diag/boot carries "power_loop"; a normal bench boot is never one.

The positive case needs real power-on starts: the power_cycle fixture cuts the
board's supply through a relay another board drives (#213; cb-ex04's
12 V J1 with no cell is exactly the #180 case). BJ_LOOP_BOOTS short power-on
starts in a row (each < BJ_LOOP_SHORT_S, none reaching UP) make the last of
them start low-power: diag/boot "power_loop":true, camera off, still on MQTT.
A soft reboot (reset reason esp_restart) ends the pattern. The decision itself
is native-tested on #2's real journal (test_boot_journal)."""

from __future__ import annotations

import json
import time

import pytest
from test_pump_rail import _reboot

BJ_LOOP_BOOTS = 4  # boot_journal_core.h: this boot + the 3 before it
ON_S = 8  # each short boot: long enough to journal itself, far below 90 s
OFF_S = 3  # the target's 3V3 needs ~2 s to fall (hw, #213)


def test_normal_boot_is_not_a_power_loop(mqtt_rec, bench_id):
    raw = mqtt_rec.latest(f"{bench_id}/diag/boot") or mqtt_rec.wait_for(
        f"{bench_id}/diag/boot", timeout=30.0
    )
    d = json.loads(raw)
    assert d.get("power_loop") is False, d


def _loop_flag(p: bytes) -> bool | None:
    try:
        return json.loads(p).get("power_loop")
    except ValueError:
        return None


@pytest.mark.state_change
def test_power_on_loop_starts_low_power(board_wired, power_cycle, mqtt_rec, bench_id):
    t0 = time.time()
    in_loop = False
    try:
        # BJ_LOOP_BOOTS cuts → that many power-on starts; the last one sees
        # the 3 short ones before it and itself as a power-on start.
        for _ in range(BJ_LOOP_BOOTS - 1):
            power_cycle(OFF_S)
            time.sleep(ON_S)
        t_last = time.time()
        power_cycle(OFF_S)
        in_loop = True

        boot = json.loads(
            mqtt_rec.wait_for(
                f"{bench_id}/diag/boot",
                lambda p: _loop_flag(p) is not None,
                timeout=150,
                since=t_last,
            )
        )
        print(f"diag/boot {time.time() - t_last:.0f} s after the last cut: {boot}")
        assert boot.get("power_loop") is True, f"no low-power start after the loop: {boot}"
        assert boot.get("reset") == "poweron", boot

        boots = json.loads(mqtt_rec.wait_for(f"{bench_id}/diag/boots", timeout=30, since=t_last))[
            "boots"
        ]
        last = boots[-BJ_LOOP_BOOTS:]
        assert all(b["start"] == "poweron" for b in last), last
        assert all(b["up_s"] < 90 and "up" not in b["stages"] for b in last[:-1]), last
        assert all(b["t"] == 0 or b["t"] >= t0 - 60 for b in last[1:]), (
            f"the loop isn't this test's cuts: {last}"
        )

        st = json.loads(mqtt_rec.wait_for(f"{bench_id}/diag/selftest", timeout=60, since=t_last))
        assert st.get("camera") is not True, f"camera started in a low-power start: {st}"

        # a soft reboot ends it
        sent = _reboot(mqtt_rec, bench_id)
        in_loop = False
        after = json.loads(
            mqtt_rec.wait_for(
                f"{bench_id}/diag/boot",
                lambda p: _loop_flag(p) is not None,
                timeout=60,
                since=sent,
            )
        )
        assert after.get("power_loop") is False, after
    finally:
        if in_loop:
            _reboot(mqtt_rec, bench_id)
