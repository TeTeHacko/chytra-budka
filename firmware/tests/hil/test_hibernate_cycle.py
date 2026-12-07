"""
test_hibernate_cycle — a whole hibernate duty cycle, not just its entry (#202).

Until now only test_pump_safe_off entered hibernate (and checked the pump).
Here the board has to live through it and keep working:

  1. power_profile=hibernate, ds_sleep_s=60, ds_wake_s=40:
     sleep → timer wake → back on MQTT (state/ds reason=timer, wake_count+1)
     → a cmd/photo in the wake window publishes → it goes back to sleep.
  2. the rev4 low-battery cut-off, driven by the simulated cell
     (/debug/battery mv below bat_cut_mv): the board hibernates by itself, the
     wake clears the simulation (RAM only) and it is back to `active` with a
     working camera — the "battery low → safe → back" path without a cell.

  3. rev4 (#57 item 3): through a timer-wake cycle the expander rails stay at
     their modes' levels (power.1 = TCA P7 lowbat, plus a rail set to `on`
     and one to `awake`), read back from the TCA9534's input register via
     /debug/pins, and bus0 answers again after the wake (diag/i2c lists every
     live manifest chip, drivers ok).

PIR/button EXT1 wakes need a physical trigger the rig doesn't have; the
timer wake exercises the same wake path (ds_capture_wake → MQTT → photo).

BLE on blocks deep sleep (cb_ds.c), so it is switched off for the test.

The timer-wake test switches the PIR off too (#220): someone walking past the
desk must not fail a test of the timer. The button stays armed whenever it is
mapped, so a button wake fails the test with the wiring named. state/ds
reason says which source it was (timer / pir / button / reed / pin, #220).
"""

from __future__ import annotations

import json
import re
import time

import hil_board
import pytest
from test_persistence import _peek_retained
from test_pump_rail import _Knobs, _reboot
from test_pump_safe_off import _set_until_echo

SLEEP_S = 60  # ds_sleep_s minimum
WAKE_S = 40


def _ds(p: bytes) -> dict:
    try:
        return json.loads(p)
    except ValueError:
        return {}


def _photo_in_window(mqtt_rec, bench_id: str, timeout: float = 25.0) -> None:
    """cmd/photo during a wake window must publish. cmd/* is not retained and
    state/ds sleeping:false goes out on connect, a moment before the board has
    subscribed to cmd/#: wait 3 s first, and send once more if the first is
    still unanswered after 10 s (the manager's button is a human, not a race).

    Any event/photo RECEIVED after the command counts. Not "seq > the last
    seq": event/photo is retained and its seq is a per-boot RAM counter, so
    after a deep-sleep wake (= a reboot) it starts at 1 again. A session that
    had taken more photos before (test_power_ladder: one per tier) left a
    retained seq the first wake photo could never pass — the first try failed
    every time and only the rerun, with a low retained seq, passed (#206)."""
    topic = f"{bench_id}/event/photo"
    time.sleep(3.0)
    sent = time.time()
    for attempt in (1, 2):
        mqtt_rec._client.publish(f"{bench_id}/cmd/photo", "1", qos=1)
        try:
            mqtt_rec.wait_for(
                topic,
                lambda p: True,
                timeout=10.0 if attempt == 1 else timeout,
                since=sent,
            )
            return
        except TimeoutError:
            pass
    pytest.fail(f"cmd/photo in the wake window published nothing within {timeout + 10:.0f} s")


def _prep(mqtt_rec, bench_id, cfg, *, pir_off: bool = False) -> _Knobs:
    k = _Knobs(mqtt_rec, bench_id, cfg)
    if pir_off:
        k.set("pir_enabled", "OFF")
    try:
        if _peek_retained(mqtt_rec, f"{bench_id}/state/cfg/ble_enabled") == "ON":
            k.set("ble_enabled", "OFF")
    except TimeoutError:
        pass
    k.set("ds_sleep_s", str(SLEEP_S))
    k.set("ds_wake_s", str(WAKE_S))
    return k


@pytest.mark.needs("camera")
@pytest.mark.state_change
def test_timer_wake_cycle_does_its_job(board_wired, mqtt_rec, bench_id, cfg):
    ds = f"{bench_id}/state/ds"
    k = _prep(mqtt_rec, bench_id, cfg, pir_off=True)
    profile = _peek_retained(mqtt_rec, f"{bench_id}/state/cfg/power_profile")
    hibernating = False
    try:
        t = time.time()
        assert _set_until_echo(mqtt_rec, bench_id, "power_profile", "hibernate", 15)
        hibernating = True
        slept = _ds(
            mqtt_rec.wait_for(
                ds, lambda p: _ds(p).get("sleeping") is True, timeout=WAKE_S + 60, since=t
            )
        )
        t_sleep = time.time()

        awake = _ds(
            mqtt_rec.wait_for(
                ds,
                lambda p: _ds(p).get("sleeping") is False,
                timeout=SLEEP_S + 90,
                since=t_sleep + 5,
            )
        )
        reason = awake.get("reason")
        if reason == "button":
            pytest.fail(
                f"woke for the button, not the timer: the button line was at its wake "
                f"level during the sleep (floating, loose or shorted after re-cabling?) "
                f"— check the pin mapped to 'button' in {bench_id}'s manifest: {awake}"
            )
        assert reason == "timer", f"woke for {reason!r}, not the timer (PIR is off): {awake}"
        assert awake.get("wake_count", 0) >= slept.get("wake_count", 0) + 1, (slept, awake)

        _photo_in_window(mqtt_rec, bench_id)

        # …and the duty cycle continues: the next sleep
        t2 = time.time()
        mqtt_rec.wait_for(
            ds, lambda p: _ds(p).get("sleeping") is True, timeout=WAKE_S + 60, since=t2
        )
        t_sleep2 = time.time()
        mqtt_rec.wait_for(
            ds, lambda p: _ds(p).get("sleeping") is False, timeout=SLEEP_S + 90, since=t_sleep2 + 5
        )
        assert _set_until_echo(mqtt_rec, bench_id, "power_profile", profile, 18), (
            "could not leave hibernate inside the second wake window"
        )
        hibernating = False
    finally:
        if hibernating:
            _set_until_echo(mqtt_rec, bench_id, "power_profile", profile, SLEEP_S + 120)
        k.restore()
        _reboot(mqtt_rec, bench_id)


@pytest.mark.needs("camera")
@pytest.mark.state_change
def test_low_battery_cutoff_hibernates_and_recovers(board_wired, http, mqtt_rec, bench_id, cfg):
    ds = f"{bench_id}/state/ds"
    k = _prep(mqtt_rec, bench_id, cfg)
    k.set("power_profile", "auto")
    try:
        cut = int(_peek_retained(mqtt_rec, f"{bench_id}/state/cfg/bat_cut_mv"))
    except (TimeoutError, ValueError):
        cut = 3500
    try:
        t = time.time()
        r = http.get("/debug/battery", params={"soc": 5, "mv": cut - 200}, timeout=15.0)
        assert r.status_code == 200 and "sim=1" in r.text, r.text
        mqtt_rec.wait_for(
            f"{bench_id}/state/profile",
            lambda p: p.decode().lower() == "hibernate",
            timeout=15,
            since=t,
        )
        mqtt_rec.wait_for(
            ds, lambda p: _ds(p).get("sleeping") is True, timeout=WAKE_S + 60, since=t
        )
        t_sleep = time.time()
        # the wake reboots the chip: the simulated cell is gone, no cell → active
        mqtt_rec.wait_for(
            ds, lambda p: _ds(p).get("sleeping") is False, timeout=SLEEP_S + 90, since=t_sleep + 5
        )
        mqtt_rec.wait_for(
            f"{bench_id}/state/profile",
            lambda p: p.decode().lower() == "active",
            timeout=30,
            since=t_sleep + 5,
        )
        _photo_in_window(mqtt_rec, bench_id)
    finally:
        k.restore()
        _reboot(mqtt_rec, bench_id)


def _slot_of(rail: int) -> str | None:
    for k, v in hil_board.current().cfg.items():
        if k.startswith("pin_") and v == f"power.{rail}":
            return k[4:]
    return None


def _debug_levels(http, slots: list[str]) -> dict[str, int]:
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    out = {}
    for s in slots:
        m = re.search(rf"^{re.escape(s)} lvl=(-?\d+)$", r.text, re.M)
        assert m, f"{s} missing in /debug/pins:\n{r.text}"
        out[s] = int(m.group(1))
    return out


def _rails_on(payload: bytes) -> dict[int, bool]:
    return {r["ch"]: bool(r.get("on")) for r in json.loads(payload).get("rails", [])}


@pytest.mark.needs("tca9534")
@pytest.mark.state_change
def test_rev4_wake_keeps_rails_and_bus(board_rewired, http, mqtt_rec, bench_id, cfg):
    """#57 item 3: the expander and bus0 come back from a timer wake with the
    rails at their modes' levels — power.1 (P7, lowbat: on with no cut-off),
    a rail in mode `on` and one in mode `awake` — read from the chip itself."""
    from test_rev4 import _I2C0_ADDR_KEYS, _manifest_i2c0

    rails = {1: "lowbat"}
    relays = hil_board.relay_rails(hil_board.current())
    for ch, mode in ((2, "on"), (3, "awake")):
        if _slot_of(ch) and ch not in relays:
            rails[ch] = mode
    slots = {ch: _slot_of(ch) for ch in rails}
    if slots[1] is None:
        pytest.skip("power.1 not mapped on this board")
    ds = f"{bench_id}/state/ds"
    k = _prep(mqtt_rec, bench_id, cfg)
    for ch, mode in rails.items():
        if ch != 1:
            k.set(f"pwr{ch}_mode", mode)
    profile = _peek_retained(mqtt_rec, f"{bench_id}/state/cfg/power_profile")
    hibernating = False
    try:
        t0 = time.time()
        on = _rails_on(
            mqtt_rec.wait_for(
                f"{bench_id}/state/power",
                lambda p: all(_rails_on(p).get(c) for c in rails),
                timeout=30,
                since=t0 - 20,
            )
        )
        before = _debug_levels(http, list(slots.values()))
        assert all(v in (0, 1) for v in before.values()), f"no readback: {before}"
        print(f"rails {rails} on={on} chip levels before sleep {before}")

        t = time.time()
        assert _set_until_echo(mqtt_rec, bench_id, "power_profile", "hibernate", 15)
        hibernating = True
        mqtt_rec.wait_for(
            ds, lambda p: _ds(p).get("sleeping") is True, timeout=WAKE_S + 60, since=t
        )
        t_sleep = time.time()
        awake = _ds(
            mqtt_rec.wait_for(
                ds,
                lambda p: _ds(p).get("sleeping") is False,
                timeout=SLEEP_S + 90,
                since=t_sleep + 5,
            )
        )
        t_wake = time.time()
        assert awake.get("reason") == "timer", awake

        # bus0: diag/i2c of this boot lists every live manifest chip, ok
        d = json.loads(mqtt_rec.wait_for(f"{bench_id}/diag/i2c", timeout=25, since=t_sleep + 5))
        bus = d["bus0"]
        acks = {int(a, 16) for a in bus["ack"]}
        unpowered = hil_board.current().unpowered()
        want = {a: n for a, n in _manifest_i2c0().items() if n not in unpowered}
        assert set(want) <= acks, (
            f"after the wake, missing ACKs {sorted(map(hex, set(want) - acks))}"
        )
        chips = {c["id"]: c for c in bus["chips"]}
        for a, n in want.items():
            cid = _I2C0_ADDR_KEYS.get(n)
            if cid:
                assert chips.get(cid, {}).get("ok") is True, (
                    f"{n} @0x{a:02x} after wake: {chips.get(cid)}"
                )

        # rails: logically on, and the chip's pins where they were before the sleep
        p = mqtt_rec.wait_for(
            f"{bench_id}/state/power",
            lambda p: all(_rails_on(p).get(c) for c in rails),
            timeout=20,
            since=t_sleep + 5,
        )
        assert all(_rails_on(p).get(c) for c in rails), p
        after = _debug_levels(http, list(slots.values()))
        print(f"chip levels after the wake ({time.time() - t_wake:.1f} s in) {after}")
        assert after == before, f"rail levels changed across the wake: {before} → {after}"

        assert _set_until_echo(mqtt_rec, bench_id, "power_profile", profile, 18), (
            "could not leave hibernate inside the wake window"
        )
        hibernating = False
    finally:
        if hibernating:
            _set_until_echo(mqtt_rec, bench_id, "power_profile", profile, SLEEP_S + 120)
        k.restore()
        _reboot(mqtt_rec, bench_id)
