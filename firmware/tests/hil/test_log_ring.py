"""#177: the last log lines over MQTT.

1. cmd/log_dump → diag/log carries a warning the board just logged.
2. A task-watchdog panic → after the reboot, the retained diag/log_prev
   carries a line logged right before the panic (RTC copy).

The marker line comes from cmd/log itself: a malformed payload makes the
board log `cmd/log: want "<tag>=<level>", got "<payload>"` at warning level.
"""

from __future__ import annotations

import secrets
import time

import pytest
from test_crash_loop import REBOOT_WINDOW, _current_consecutive_crashes


def _mark(mqtt_rec, bench_id) -> str:
    marker = f"logring-{secrets.token_hex(4)}"
    mqtt_rec._client.publish(f"{bench_id}/cmd/log", marker, qos=1, retain=False)
    time.sleep(1.5)
    return marker


def test_log_dump_has_a_fresh_warning(mqtt_rec, bench_id):
    marker = _mark(mqtt_rec, bench_id)
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/log_dump", "1", qos=1, retain=False)
    body = mqtt_rec.wait_for(
        f"{bench_id}/diag/log", lambda p: marker.encode() in p, timeout=15.0, since=sent
    )
    text = body.decode(errors="replace")
    assert "\x1b[" not in text, "ANSI colour codes left in diag/log"
    line = next(ln for ln in text.splitlines() if marker in ln)
    assert line.startswith("W ("), f"not a whole warning line: {line!r}"


def test_log_prev_after_a_panic(http, mqtt_rec, bench_id):
    count = _current_consecutive_crashes(mqtt_rec, bench_id)
    if count is None or count >= 2:
        pytest.skip(f"crash counter {count} — not chaining another panic now")
    marker = _mark(mqtt_rec, bench_id)
    sent = time.time()
    r = http.get("/debug/hang?ms=55000&confirm=yes", timeout=10.0)
    if r.status_code == 404:
        pytest.skip("debug endpoints not compiled in")
    mqtt_rec.wait_for(
        f"{bench_id}/state/availability",
        lambda p: p == b"online",
        timeout=REBOOT_WINDOW + 60.0,
        since=sent,
    )
    prev = mqtt_rec.wait_for(f"{bench_id}/diag/log_prev", timeout=30.0, since=sent)
    assert marker.encode() in prev, (
        f"diag/log_prev lacks the line logged before the panic: {prev[-400:]!r}"
    )
