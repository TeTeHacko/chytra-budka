"""
test_pump_safe_off — #88 on the bench: a pump that is running when the board
reboots or hibernates is off from the next boot on, and so is a supply rail
(the garden board's Grove supplies are demand rails like this one).

Slots come from the board's wiring manifest (boards/<id>.toml, #131):
  pump1   = { slot = "dN", dry = true }   the pump
  supply1 = { slot = "dN", dry = true }   a Grove-style supply rail (power.1);
            on the bench the capture LED's pad d7. It is forced on before the
            event so "off afterwards" means something.
Both must be marked dry. The bench has had no pump stand-in since #129, so
these skip there and show under "not covered on cb-ex01".

What the bench can't show: a pump on the garden board's TCA9534. Its latches
survive an ESP reset, which native pads don't, so there the shutdown handler
and the sleep hook are what turns the pump off. That, and an expander that is
missing at boot, are on the garden bring-up list (firmware/REV4_PORT.md §9).
Here the pads are native: the test proves that nothing turns the pump or the
supply back on after the reboot or the wake, that the pump's hold through the
deep sleep is released at boot, and that the state topics say OFF from the
first publish after boot.
"""

from __future__ import annotations

import json
import time

import hil_board
import pytest
from test_persistence import _peek_retained
from test_pump_rail import _Knobs, _pad, _pump, _reboot, _wait_pad, _wait_state

_BOARD = hil_board.current()
PUMP_SLOT = _BOARD.dry_slot("pump1") or ""
SUPPLY_SLOT = _BOARD.dry_slot("supply1") or ""

pytestmark = [
    pytest.mark.sta_mode,
    pytest.mark.state_change,
    pytest.mark.needs("pump1", "supply1"),
]

SLEEP_S = 60  # ds_sleep_s minimum


def _arm(http, mqtt_rec, bench_id, k: _Knobs) -> None:
    """Map the pump and the supply, then start a 60 s run and force the
    supply on; both seen high on their pads."""
    k.set(f"pin_{PUMP_SLOT}", "pump.1")
    k.set(f"pin_{SUPPLY_SLOT}", "power.1")
    k.set("pump_max_s", "120")
    _reboot(mqtt_rec, bench_id)
    assert _pad(http, PUMP_SLOT) == 0, "pump pad high after boot"
    assert _pad(http, SUPPLY_SLOT) == 0, "demand supply high at idle"

    t = _pump(mqtt_rec, bench_id, {"n": 1, "s": 60})
    _wait_state(mqtt_rec, f"{bench_id}/state/pump1", "ON", t, 10)
    assert _wait_pad(http, PUMP_SLOT, 1, 3) == 1, "pump ON but its pad is low"
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps({"ch": 1, "op": "on"}), qos=1)
    assert _wait_pad(http, SUPPLY_SLOT, 1, 5) == 1, "forced-on supply pad is low"


def _assert_off_since(http, mqtt_rec, bench_id: str, since: float) -> None:
    """Pump and supply off, on the topics and the pads, since `since`."""
    st = f"{bench_id}/state/pump1"
    _wait_state(mqtt_rec, st, "OFF", since, 30)
    with mqtt_rec._lock:
        on = [ts for t, p, ts in mqtt_rec._messages if t == st and ts >= since and p == b"ON"]
    assert not on, f"state/pump1 went ON after boot ({len(on)}×)"
    assert _pad(http, PUMP_SLOT) == 0, "pump pad high after boot"
    assert _pad(http, SUPPLY_SLOT) == 0, "supply pad high after boot"

    def rail1(p: bytes):
        rails = {r["ch"]: r for r in json.loads(p.decode()).get("rails", [])}
        return rails.get(1)

    raw = mqtt_rec.wait_for(
        f"{bench_id}/state/power", lambda p: rail1(p) is not None, timeout=30, since=since
    )
    r = rail1(raw)
    assert r is not None
    assert r["ovr"] == "none" and r["refs"] == 0, f"supply rail after boot: {r}"


def test_pump_off_after_reboot_mid_run(http, mqtt_rec, bench_id, cfg):
    """(a) + (c): a 60 s run and a forced-on supply, then cmd/reboot."""
    k = _Knobs(mqtt_rec, bench_id, cfg)
    try:
        _arm(http, mqtt_rec, bench_id, k)
        booted = _reboot(mqtt_rec, bench_id)
        _assert_off_since(http, mqtt_rec, bench_id, booted)
    finally:
        _pump(mqtt_rec, bench_id, {"stop": True})
        k.restore()
        _reboot(mqtt_rec, bench_id)


def _set_until_echo(mqtt_rec, bench_id: str, key: str, value: str, timeout: float) -> bool:
    """cmd/cfg is not retained: a board in a short wake window may miss one.
    Repeat until the echo arrives (or give up)."""
    end = time.time() + timeout
    while time.time() < end:
        t = time.time()
        mqtt_rec._client.publish(f"{bench_id}/cmd/cfg/{key}", value, qos=1)
        try:
            mqtt_rec.wait_for(
                f"{bench_id}/state/cfg/{key}", lambda p: p.decode() == value, timeout=3, since=t
            )
            return True
        except TimeoutError:
            pass
    return False


def test_pump_off_after_hibernate_mid_run(http, mqtt_rec, bench_id, cfg):
    """(b) + (c): the same with power_profile hibernate. The board sleeps
    with the pump running; on the timer wake both must be off."""
    k = _Knobs(mqtt_rec, bench_id, cfg)
    profile = _peek_retained(mqtt_rec, f"{bench_id}/state/cfg/power_profile")
    ble = _peek_retained(mqtt_rec, f"{bench_id}/state/cfg/ble_enabled")
    if ble == "ON":
        k.set("ble_enabled", "OFF")  # BLE on blocks deep sleep (cb_ds.c)
    k.set("ds_sleep_s", str(SLEEP_S))
    k.set("ds_wake_s", "20")
    hibernating = False
    try:
        _arm(http, mqtt_rec, bench_id, k)
        t = time.time()
        assert _set_until_echo(mqtt_rec, bench_id, "power_profile", "hibernate", 15)
        hibernating = True
        mqtt_rec.wait_for(
            f"{bench_id}/state/ds", lambda p: b'"sleeping":true' in p, timeout=90, since=t
        )
        slept = time.time()
        mqtt_rec.wait_for(
            f"{bench_id}/state/availability",
            lambda p: p == b"online",
            timeout=SLEEP_S + 90,
            since=slept + 5,
        )
        woke = time.time()
        # Stay awake: out of hibernate inside the wake window.
        assert _set_until_echo(mqtt_rec, bench_id, "power_profile", profile, 18), (
            "could not leave hibernate inside the wake window"
        )
        hibernating = False
        time.sleep(5)  # HTTP up
        _assert_off_since(http, mqtt_rec, bench_id, woke - 5)
    finally:
        if hibernating:
            # Catch a wake window (up to a sleep period plus a boot).
            _set_until_echo(mqtt_rec, bench_id, "power_profile", profile, SLEEP_S + 120)
        _pump(mqtt_rec, bench_id, {"stop": True})
        k.restore()
        _reboot(mqtt_rec, bench_id)
