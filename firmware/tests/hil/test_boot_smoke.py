"""
test_boot_smoke — verify the bench's basic post-boot state.

Doesn't flash anything; assumes the bench is already up and on WiFi.
Future iteration will add a `pytest-embedded` variant that drives
a clean flash+boot cycle and asserts these same things against a
fresh image.
"""

from __future__ import annotations

import json
import time

import hil_board
import pytest


def test_selftest_returns_200(http):
    """/selftest returns a JSON body with the expected sensor keys."""
    r = http.get("/selftest")
    assert r.status_code == 200, f"/selftest HTTP {r.status_code}: {r.text}"
    body = r.json()

    # The summary string drives the dashboard's red/green badge.
    assert "summary" in body and isinstance(body["summary"], str)
    assert body["summary"].startswith(("ok", "degraded")), body["summary"]

    # Every sensor key must be present (true/false depending on wiring),
    # not silently missing. This catches a build regression that drops
    # an entire selftest row.
    expected = {
        "battery",
        "sht41",
        "sht41_ext",
        "ina226",
        "sd",
        "camera",
        "pir",
        "reed",
        "mic",
        "wifi",
        "mqtt",
    }
    assert expected.issubset(body.keys()), f"missing keys: {expected - set(body)}"


def test_homepage_serves_html(http):
    """`/` renders the dashboard HTML."""
    r = http.get("/")
    assert r.status_code == 200, r.text
    body = r.text
    assert "Chytrá Budka" in body
    assert "<table" in body  # the sensor/selftest tables (class="kv" since #90)


def test_mqtt_availability_online(mqtt_rec, bench_id):
    """LWT `state/availability` retained payload reads 'online'."""
    # The topic is retained; the subscribe in the mqtt_rec fixture
    # already triggered a replay, so the value should be there.
    payload = mqtt_rec.wait_for(
        f"{bench_id}/state/availability",
        lambda p: p in (b"online", b"offline"),
        timeout=5.0,
    )
    assert payload == b"online", (
        f"bench published availability={payload!r}; expected 'online' from a healthy board."
    )


def test_mqtt_fw_version_published_once(mqtt_rec, bench_id):
    """`state/fw_version` retained payload parses as JSON with expected keys.

    Per the Q11 follow-up, the function is now once-per-boot guarded
    internally so this topic should reflect the running app exactly.
    """
    payload = mqtt_rec.wait_for(
        f"{bench_id}/state/fw_version",
        lambda p: p.startswith(b"{"),
        timeout=5.0,
    )
    body = json.loads(payload)
    for key in ("version", "project_name", "date", "time", "idf_ver", "sha"):
        assert key in body, f"{key!r} missing from fw_version payload: {body}"
    assert body["project_name"] == "chytra-budka"


def test_required_modules_in_selftest_green(http, board_detected):
    """wifi + mqtt, plus every module the wiring manifest says is attached
    (camera, mic, sd, sht41, ina226), must be true in the selftest.
    Anything the manifest doesn't list may be false. Catches a regression
    that breaks a module the board really has (#131).

    Not "pir": the selftest's pir is pir_ready() = some channel likely_present,
    which is seeded only by a line read LOW at boot and otherwise needs 3
    motion edges. A reboot while the sensor is still holding HIGH (motion, or
    its retrigger window) leaves it false for a long time on a healthy PIR, so
    it flaked here at the end of long runs. board_detected checks the PIRs
    against /debug/pir instead (motion counts, level changes), and
    test_wiring reports one that never shows life."""
    body = http.get("/selftest").json()
    board = hil_board.current()
    gaps, _ = board_detected  # declared-but-missing is test_wiring's one red
    required = ["wifi", "mqtt"] + [
        m for m in ("camera", "mic", "sd", "sht41", "ina226") if board.has(m) and m not in gaps
    ]
    failing = [m for m in required if not body.get(m)]
    assert not failing, f"selftest failing on required modules: {failing}; full body: {body}"


def test_uptime_increases(http):
    """`state/uptime_s` (via the / homepage Uptime row) advances over 2s.

    Sanity check that the device's clock is actually running — a
    hung scheduler would freeze this. The homepage renders Uptime the
    human way (fmt_uptime: "42 s", "3 min 5 s", "1 h 2 min", "2 d 3 h 4 min"); we turn
    it into seconds and check it advanced. From 1 h on the text has no
    seconds, so a 2.5 s wait can't show progress — skip then (the HIL
    session factory-resets the board, so normally it is minutes old).
    """
    import re

    unit = {"d": 86400, "h": 3600, "min": 60, "s": 1}

    def fetch_uptime() -> tuple[int, bool]:
        html = http.get("/").text
        m = re.search(r'<td class="k">Uptime</td><td[^>]*>([^<]+)</td>', html)
        assert m, f"Uptime row not found in homepage HTML: {html[:300]}"
        parts = re.findall(r"(\d+)\s*(d|h|min|s)\b", m.group(1))
        assert parts, f"unparseable uptime {m.group(1)!r}"
        return sum(int(n) * unit[u] for n, u in parts), any(u == "s" for _, u in parts)

    a, a_has_s = fetch_uptime()
    time.sleep(2.5)
    b, b_has_s = fetch_uptime()
    if not (a_has_s and b_has_s):
        pytest.skip(f"uptime past 1 h shows no seconds ({a} s) — can't see 2.5 s of progress")
    assert b > a, f"uptime did not advance: {a} → {b} after 2.5 s wait"
