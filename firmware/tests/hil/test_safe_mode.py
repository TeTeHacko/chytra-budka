"""#174: crash-loop safe mode skips the optional I²C drivers and still gets the
board onto MQTT.

The field unit panicked in the I2C ISR on every boot and never reached WiFi:
safe mode (5 consecutive crashes) used to skip only camera + audio, so the
crashing I²C sensors still ran. This drives the bench into safe mode with
five /debug/hang task-watchdog panics, then checks that the board is online
and that the I²C sensor registry and the gauge did not come up (selftest
sht41 / battery false, camera false), and lets the 180 s clean run clear it.

Manual (≈ 15 min, five panics): `run.sh -m manual -k safe_mode`. It is kept
out of the release gate for its length, not because it needs hands.
"""

from __future__ import annotations

import json
import time

import pytest
from conftest import _reboot_and_wait
from test_crash_loop import REBOOT_WINDOW, _current_consecutive_crashes

THRESHOLD = 5  # DIAG_CRASH_LOOP_THRESHOLD (diag.c)


@pytest.mark.manual
def test_safe_mode_skips_optional_i2c(http, mqtt_rec, bench_id, mqtt_creds):
    avail = f"{bench_id}/state/availability"
    selftest = f"{bench_id}/diag/selftest"
    count = _current_consecutive_crashes(mqtt_rec, bench_id)
    if count is None:
        pytest.skip("no retained diag/boot yet")
    while count < THRESHOLD:
        sent = time.time()
        r = http.get("/debug/hang?ms=55000&confirm=yes", timeout=10.0)
        assert r.status_code == 200, r.text[:200]
        mqtt_rec.wait_for(avail, lambda p: p == b"online", timeout=REBOOT_WINDOW + 60.0, since=sent)
        time.sleep(8.0)
        count = _current_consecutive_crashes(mqtt_rec, bench_id) or 0

    # In safe mode now, and online (the point of #174's ask 3).
    sent = time.time()
    raw = mqtt_rec.wait_for(selftest, timeout=60.0, since=sent - 30.0)
    body = json.loads(raw)
    assert body.get("mqtt") is True, body
    assert body.get("camera") is False, f"camera came up in safe mode: {body}"
    # An optional part the board doesn't report is null since #192 (the classic
    # SHT41 too, c76ee6f), so "not up" is anything but True.
    assert body.get("sht41") is not True, f"the I²C sensors came up in safe mode: {body}"
    assert body.get("battery") is not True, f"the fuel gauge came up in safe mode: {body}"

    # Leave the bench clean: the 180 s clean run clears the crash counter,
    # then one reboot brings everything back.
    time.sleep(200.0)
    _reboot_and_wait(bench_id, mqtt_creds)
