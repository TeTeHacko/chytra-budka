"""The #211 BQ25798 debug tools ship OFF and stay out of NVS.

A board that never gets a cmd/bq_debug must run exactly the shipped driver:
the driver's debug state starts as bq_dbg_off() (everything 0, dis1 -1),
nothing of it is a persisted knob, the bus0-quiet flag starts false, and a
retained cmd/bq_debug is ignored (it would re-run on every connect).
Checked at the source; the parsing and formats are in
tests/native/test_bq25798_dbg.c."""

from __future__ import annotations

import re
from pathlib import Path

MAIN = Path(__file__).resolve().parents[2] / "main"
DRV = (MAIN / "bq25798.c").read_text()
DBG = (MAIN / "bq25798_dbg.h").read_text()
MQTT = (MAIN / "mqtt.c").read_text()
BUS = (MAIN / "i2c_bus.c").read_text()
CFG = (MAIN / "app_config.c").read_text()


def test_driver_state_starts_off():
    assert "static bq_dbg_t s_dbg = {.dis1 = -1};" in DRV
    off = DBG[DBG.index("static inline bq_dbg_t bq_dbg_off(void)") :]
    off = off[: off.index("\n}\n")]
    assert "memset(&d, 0, sizeof(d));" in off and "d.dis1 = -1;" in off
    # every other field defaults to 0 = off: no initialiser sets one
    assert not re.search(r"s_dbg\s*=\s*\{[^}]*(no_writes|bus0_quiet|poll_ms|i2c_khz)", DRV)


def test_bus0_quiet_starts_false():
    assert re.search(r"static volatile bool s_quiet;", BUS)


def test_not_a_persisted_knob():
    for key in ("no_writes", "bus0_quiet", "read_single", "restart_mode", "i2c_khz", "bq_poll"):
        assert f'"{key}"' not in CFG, key


def test_retained_command_ignored():
    body = MQTT[MQTT.index("static void handle_cmd_bq_debug(") :]
    body = body[: body.index("\n}\n")]
    assert "if (retained)" in body and body.index("if (retained)") < body.index("bq25798_debug_cmd")


def test_ovp_charge_off_is_never_held_back():
    body = DRV[DRV.index("static esp_err_t chg_off(void) {") :]
    body = body[: body.index("\n}\n")]
    assert "s_force_wr = true;" in body and "s_force_wr = false;" in body


def test_led_hold_is_bounded():
    """Owner: never an unlimited LED on (ex04's white LEDs, ≈160 mA). The
    hold is one cycle of led_ms (≤ 30 s by the parser), auto-off by the LED
    task, with a cool-down before the next."""
    body = MQTT[MQTT.index("static void handle_cmd_bq_debug(") :]
    body = body[: body.index("\n}\n")]
    assert 'camera_debug_led("ir", (uint8_t)c.led, (uint32_t)c.led_ms, 0, 1)' in body
    assert "bq_dbg_led_may_start(" in body
    assert "#define BQ_DBG_LED_MS_MAX  30000" in DBG
