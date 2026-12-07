"""The pin-map guard undoes only the bad change (#203).

The guard (#164) rejects a boot whose pin map lost bus0 and puts a known map
back. It used to put back the *last good* map, the one stored after 120 s of
uptime, and that wrote back every boot key of it. A valid change made since
(sd_enabled here; in #181 the whole rev4 wiring after a re-wire) was rolled
back along with the one bad pin. In #181 that showed up as a board that came
back mid-run on factory config.

Here: let the wired map become last good, flip sd_enabled and reboot (the new map boots fine), then, well inside
those 120 s, unmap bus0's SDA and reboot. The guard must restore SDA and
leave sd_enabled at its new value.
"""

from __future__ import annotations

import json
import os
import re
import time

import pytest

REBOOT_WINDOW = 120.0
GOOD_AFTER_S = 120  # PMG_GOOD_AFTER_S: uptime after which the map is "last good"
GUARD_WINDOW = 150.0  # rejected boot + the guard's own reboot + reconnect


def _reboot(mqtt_rec, bench_id: str) -> float:
    sent_at = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/reboot", "1", qos=1, retain=False)
    mqtt_rec.wait_for(
        f"{bench_id}/state/availability",
        lambda p: p == b"online",
        timeout=REBOOT_WINDOW,
        since=sent_at,
    )
    return sent_at


def _bus0_sda_slot(mqtt_rec, bench_id: str) -> str:
    """The pin_<slot> key that holds i2c0_sda right now (D4 on the classic
    bench, D6 on rev4)."""
    deadline = time.time() + 10
    pat = re.compile(rf"^{re.escape(bench_id)}/state/cfg/(pin_d\d+)$")
    while time.time() < deadline:
        with mqtt_rec._lock:
            seen = {t: p for t, p, _ in mqtt_rec._messages}  # latest per topic
        for topic, payload in seen.items():
            m = pat.match(topic)
            if m and payload.decode().strip() == "i2c0_sda":
                return m.group(1)
        time.sleep(0.5)
    pytest.skip("no pin_* slot holds i2c0_sda on this board — bus0 not mapped")


# No rerun: the guard rejects a candidate once and runs it the second time
# (#164), so a rerun within the same session would see no fallback at all.
# Across sessions it repeats without an erase: the session's factory reset
# makes the guard forget the rejected hash ("tried", #210).
@pytest.mark.flaky(reruns=0)
def test_rejected_pin_keeps_other_boot_keys(mqtt_rec, bench_id, cfg):
    if os.environ.get("CB_HIL_NO_RESET"):
        pytest.skip(
            "CB_HIL_NO_RESET: no factory reset this session, so the guard may still "
            "hold this candidate as already rejected (#210)"
        )
    sda = _bus0_sda_slot(mqtt_rec, bench_id)
    sd_topic = f"{bench_id}/state/cfg/sd_enabled"
    sd_pre = mqtt_rec.wait_for(sd_topic, lambda p: len(p) > 0, timeout=10).decode()
    sd_new = "OFF" if sd_pre == "ON" else "ON"
    try:
        # 0. Make the wired map the guard's last good one: it is stored once a
        #    boot has run GOOD_AFTER_S. Without this, last good is whatever ran
        #    that long last (after the session's factory reset: the default
        #    map, which has no bus0 pin keys, so the guard never trips).
        _reboot(mqtt_rec, bench_id)
        time.sleep(GOOD_AFTER_S + 15)

        # 1. A valid boot-key change; the board boots it fine.
        assert cfg("sd_enabled", sd_new) == sd_new
        _reboot(mqtt_rec, bench_id)

        # 2. Within the guard's 120 s: break bus0, reboot. The guard rejects
        #    that boot, restores a map and reboots on its own.
        assert cfg(sda, "none") == "none"
        sent_at = _reboot(mqtt_rec, bench_id)
        try:
            rep = mqtt_rec.wait_for(
                f"{bench_id}/diag/pinmap",
                lambda p: b'"fallback":true' in p,
                timeout=GUARD_WINDOW,
                since=sent_at,
            )
        except Exception as e:
            pytest.fail(
                f"no guard fallback after unmapping {sda}: {e}. The session's factory "
                "reset should have cleared the guard's once-per-candidate memory (#210); "
                "firmware older than that keeps it — re-run with run.sh --flash"
            )
        report = json.loads(rep)
        mqtt_rec.wait_for(
            f"{bench_id}/state/availability", lambda p: p == b"online", timeout=REBOOT_WINDOW
        )
        time.sleep(5)  # the retained state/cfg/* republish after connect

        got_sda = mqtt_rec.latest(f"{bench_id}/state/cfg/{sda}").decode()
        got_sd = mqtt_rec.latest(sd_topic).decode()
        assert got_sda == "i2c0_sda", f"guard did not restore {sda}: {got_sda!r} ({report})"
        assert got_sd == sd_new, (
            f"the guard rolled sd_enabled back to {got_sd!r} along with the bad {sda} — "
            f"it restored an older map, not the previous boot's (#203); report {report}"
        )
        assert report.get("to") == "previous_boot", report
    finally:
        # Put the board back the way the run found it (sd_enabled is a boot key).
        if mqtt_rec.latest(f"{bench_id}/state/cfg/{sda}") != b"i2c0_sda":
            cfg(sda, "i2c0_sda")
        if mqtt_rec.latest(sd_topic) != sd_pre.encode():
            cfg("sd_enabled", sd_pre)
        _reboot(mqtt_rec, bench_id)
