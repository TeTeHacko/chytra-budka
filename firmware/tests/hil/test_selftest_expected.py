"""#192: the selftest counts only the parts this board is supposed to have.

A check is true (there), false (expected here but missing → "degraded") or
null (absent by design: not on this board family, or not configured — not
counted). The rev4 field board was "degraded (10/15)" only because it
was scored against the classic SHT41 it doesn't carry. The verdict logic is
native-tested (test_selftest_core.c, rev3 + rev4 snapshots); here the rev3
bench must stay "ok" with its real wiring, and absent optional parts are null.
"""

from __future__ import annotations

import re

import pytest

CLASSIC = (
    "battery",
    "sht41",
    "sht41_ext",
    "bmp388",
    "ina226",
    "sd",
    "camera",
    "pir",
    "reed",
    "mic",
    "audio_task",
    "cam_worker",
    "wifi",
    "mqtt",
    "uart_servo",
)
ONBOARD = ("sht40_in", "spl07", "charger")
SUMMARY = re.compile(r"^(ok|degraded) \((\d+)/(\d+)\)$")


def _selftest(http) -> dict:
    r = http.get("/selftest", timeout=20.0)
    assert r.status_code == 200, r.text[:200]
    return r.json()


def _consistent(body: dict) -> tuple[str, int, int]:
    keys = CLASSIC + (ONBOARD if "board" in body else ())
    for k in keys:
        assert k in body and body[k] in (True, False, None), f"{k}: {body.get(k)!r}"
    m = SUMMARY.match(body["summary"])
    assert m, body["summary"]
    verdict, ok, counted = m.group(1), int(m.group(2)), int(m.group(3))
    assert ok == sum(body[k] is True for k in keys), body
    assert counted == sum(body[k] is not None for k in keys), body
    assert (verdict == "ok") == all(body[k] is not False for k in keys), body
    return verdict, ok, counted


def test_bench_summary_ok_with_its_wiring(board_rewired, http, board_detected):
    gaps, _ = board_detected
    if gaps:
        pytest.skip(f"the bench is missing parts its manifest declares: {gaps}")
    body = _selftest(http)
    verdict, _, _ = _consistent(body)
    # Every core part is expected everywhere: never n/a.
    for k in ("camera", "mic", "audio_task", "cam_worker", "wifi", "mqtt"):
        assert body[k] is not None, f"{k} reported n/a: {body}"
    assert verdict == "ok", f"rev3 bench degraded with its real wiring: {body}"


def test_absent_optional_parts_are_na(http):
    """The optional parts (battery, outside/pressure sensors, shunt, UART,
    rev4 chips on a classic board) never degrade: true when there, else null."""
    body = _selftest(http)
    _consistent(body)
    for k in ("battery", "sht41_ext", "bmp388", "ina226", "uart_servo"):
        assert body[k] is not False, f"optional {k} counted as a failure: {body}"
    if "board" not in body:
        for k in ONBOARD:
            assert k not in body, f"rev4 chip {k} listed on a classic board: {body}"
