"""
test_pump_rail — pin map v2 §9.5 on native pins (#87): a pump and a
demand-mode power rail, checked electrically through /debug/pins (the pad
level read back, not just the logical state).

Slots come from the board's wiring manifest (boards/<id>.toml, #131):
  [attached] pump1 = { slot = "dN", dry = true }   test_pump_on_native_slot
             rail1 = { slot = "dN", dry = true }   test_demand_rail, with
             soil1 = { slot = "dN" }               the soil input on its rail
HIL drives a pump or a rail only when the manifest marks it dry (nothing real
on it). The bench has had no pump/rail stand-in since #129: these skip there
and show under "not covered on cb-ex01".

soil1 = { slot = "dN", probe = true } adds the electrical proof that a
consumer really hangs on the rail: a capacitive soil probe with VCC on the
rail pad and SIG on the soil pad reads a real value through the demand rail
and ~0 with the rail forced off.

Each test records the live values of every knob it touches and restores
them (then reboots), so the operator's map survives a run.
"""

from __future__ import annotations

import json
import re
import time

import hil_board
import pytest
from test_persistence import _peek_retained, _send_reboot, _wait_back_online

_BOARD = hil_board.current()
PUMP_SLOT = _BOARD.dry_slot("pump1") or ""
RAIL_SLOT = _BOARD.dry_slot("rail1") or ""
SOIL_SLOT = _BOARD.dry_slot("soil1") or ""
RAIL_PROBE = bool(_BOARD.attached.get("soil1", {}).get("probe"))

pytestmark = [pytest.mark.sta_mode, pytest.mark.state_change]


def _pad(http, slot: str) -> int:
    """Pad level of a native slot from /debug/pins ("d2 gpio=3 lvl=1")."""
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    m = re.search(rf"^{re.escape(slot)} gpio=-?\d+ lvl=(-?\d+)$", r.text, re.M)
    assert m, f"{slot} missing in /debug/pins:\n{r.text}"
    return int(m.group(1))


def _wait_pad(http, slot: str, want: int, timeout: float) -> int:
    end = time.time() + timeout
    lvl = _pad(http, slot)
    while lvl != want and time.time() < end:
        time.sleep(0.3)
        lvl = _pad(http, slot)
    return lvl


def _reboot(mqtt_rec, bench_id: str) -> float:
    sent = _send_reboot(mqtt_rec, bench_id)
    _wait_back_online(mqtt_rec, bench_id, sent)
    time.sleep(8)  # HTTP up + the on-connect sync settles
    return sent


class _Knobs:
    """Set knobs, remember the originals, restore them all at the end."""

    def __init__(self, mqtt_rec, bench_id, cfg):
        self.rec, self.id, self.cfg, self.saved = mqtt_rec, bench_id, cfg, {}

    def set(self, key: str, value: str) -> None:
        if key not in self.saved:
            try:
                self.saved[key] = _peek_retained(self.rec, f"{self.id}/state/cfg/{key}")
            except TimeoutError:
                self.saved[key] = ""  # not published (unmapped knob): nothing to restore
        assert self.cfg(key, value) == value, f"{key}={value} refused"

    def restore(self) -> None:
        # Pin functions last-in-first-out: undo the map in reverse so a
        # singleton freed by one slot is free again before the next takes it.
        for key in reversed(list(self.saved)):
            val = self.saved[key]
            if val != "":
                try:
                    self.cfg(key, val)
                except Exception:
                    pass


def _pump(mqtt_rec, bench_id: str, body: dict) -> float:
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/pump", json.dumps(body), qos=1, retain=False)
    return sent


def _wait_state(mqtt_rec, topic: str, want: str, since: float, timeout: float) -> None:
    mqtt_rec.wait_for(topic, lambda p: p.decode() == want, timeout=timeout, since=since)


@pytest.mark.needs("pump1")
def test_pump_on_native_slot(http, mqtt_rec, bench_id, cfg):
    """pump.1 on a native pad: off at boot, a timed run, the max-run cap,
    stop, and off again after a reboot mid-run — each seen on the pad."""
    k = _Knobs(mqtt_rec, bench_id, cfg)
    st = f"{bench_id}/state/pump1"
    try:
        k.set(f"pin_{PUMP_SLOT}", "pump.1")
        k.set("pump_max_s", "4")
        _reboot(mqtt_rec, bench_id)
        assert _pad(http, PUMP_SLOT) == 0, "pump pad not low after boot (§3.5 rule 1)"

        # timed run
        t = _pump(mqtt_rec, bench_id, {"n": 1, "s": 2})
        _wait_state(mqtt_rec, st, "ON", t, 10)
        assert _wait_pad(http, PUMP_SLOT, 1, 3) == 1, "state ON but the pad is low"
        _wait_state(mqtt_rec, st, "OFF", t, 10)
        assert _wait_pad(http, PUMP_SLOT, 0, 3) == 0, "state OFF but the pad is high"

        # the hard cap: a 600 s request stops at pump_max_s (4 s)
        t = _pump(mqtt_rec, bench_id, {"n": 1, "s": 600})
        _wait_state(mqtt_rec, st, "ON", t, 10)
        _wait_state(mqtt_rec, st, "OFF", t, 12)
        ran = time.time() - t
        assert ran < 11, f"pump ran {ran:.1f} s, cap is 4 s"
        assert _wait_pad(http, PUMP_SLOT, 0, 3) == 0

        # explicit stop
        k.set("pump_max_s", "60")
        t = _pump(mqtt_rec, bench_id, {"n": 1, "s": 50})
        _wait_state(mqtt_rec, st, "ON", t, 10)
        t = _pump(mqtt_rec, bench_id, {"stop": True})
        _wait_state(mqtt_rec, st, "OFF", t, 5)
        assert _wait_pad(http, PUMP_SLOT, 0, 3) == 0

        # reboot while running → comes back off
        t = _pump(mqtt_rec, bench_id, {"n": 1, "s": 50})
        _wait_state(mqtt_rec, st, "ON", t, 10)
        assert _wait_pad(http, PUMP_SLOT, 1, 3) == 1
        sent = _reboot(mqtt_rec, bench_id)
        _wait_state(mqtt_rec, st, "OFF", sent, 20)
        assert _pad(http, PUMP_SLOT) == 0, "pump pad high after a reboot mid-run"
    finally:
        _pump(mqtt_rec, bench_id, {"stop": True})
        k.restore()
        _reboot(mqtt_rec, bench_id)


def _power(mqtt_rec, bench_id: str, since: float = 0.0) -> dict:
    raw = mqtt_rec.wait_for(
        f"{bench_id}/state/power", lambda p: b"rails" in p, timeout=15, since=since
    )
    rails = json.loads(raw.decode())["rails"]
    return {r["ch"]: r for r in rails}


def _next_soil_mv(mqtt_rec, bench_id: str, since: float, timeout: float) -> float:
    raw = mqtt_rec.wait_for(
        f"{bench_id}/state/soil_mv", lambda p: len(p) > 0, timeout=timeout, since=since
    )
    return float(raw.decode())


def _power_cmd(mqtt_rec, bench_id: str, op: str) -> float:
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps({"ch": 1, "op": op}), qos=1)
    return sent


@pytest.mark.needs("rail1", "soil1")
def test_demand_rail(http, mqtt_rec, bench_id, cfg):
    """power.1 in demand mode with a soil consumer bound to it: off at idle
    and after each reading, forced on/off seen on the pad, a mode write
    clears the override, mode `on` comes up high after a reboot."""
    k = _Knobs(mqtt_rec, bench_id, cfg)
    try:
        k.set(f"pin_{RAIL_SLOT}", "power.1")
        k.set(f"pin_{SOIL_SLOT}", "soil.1")
        k.set(f"pin_{SOIL_SLOT}_pwr", "1")
        k.set("soil_enabled", "ON")
        k.set("soil_poll_s", "5")
        # soil is published on the telemetry tick: shortest period of each tier
        k.set("tlm_mid_s", "30")
        k.set("tlm_max_s", "10")
        booted = _reboot(mqtt_rec, bench_id)
        # pwrN_mode is live (and published) only once power.N is mapped,
        # which a pin change applies at the next boot. Its default is demand;
        # setting the same value is a no-op without an echo, so read it.
        # (select knobs are published and set by label)
        # (since the reboot: the broker may still hold a value from before it)
        mode = mqtt_rec.wait_for(
            f"{bench_id}/state/cfg/pwr1_mode", lambda p: len(p) > 0, timeout=15, since=booted
        ).decode()
        assert mode == "demand", f"pwr1_mode after mapping power.1: {mode!r}, want demand"

        # the first state/power after the reboot command can still be the
        # pre-reboot one (no rails yet): wait for one that lists power.1
        raw = mqtt_rec.wait_for(
            f"{bench_id}/state/power", lambda p: b'"ch":1' in p, timeout=20, since=booted
        )
        rail = {r["ch"]: r for r in json.loads(raw.decode())["rails"]}[1]
        assert rail["mode"] == "demand" and rail["s"] == RAIL_SLOT, rail
        assert _wait_pad(http, RAIL_SLOT, 0, 5) == 0, "demand rail high at idle"

        # readings through the rail; the rail is released after each
        t_read = time.time()
        powered = [_next_soil_mv(mqtt_rec, bench_id, t_read, 75) for _ in range(2)]
        assert _wait_pad(http, RAIL_SLOT, 0, 5) == 0, "rail left on after a reading"

        # a state/power published since the readings began (so after the
        # reboot: `t - 30` could reach back to the pre-reboot {"rails":[]},
        # v0.19.3 gate) that lists power.1 released
        def released(p: bytes) -> bool:
            rails = {r["ch"]: r for r in json.loads(p.decode()).get("rails", [])}
            return 1 in rails and rails[1]["refs"] == 0

        mqtt_rec.wait_for(f"{bench_id}/state/power", released, timeout=30, since=t_read)
        if RAIL_PROBE:
            assert min(powered) > 200, f"probe reads {powered} mV through the demand rail"

        # forced off: pad low; with a probe, the reading collapses
        t = _power_cmd(mqtt_rec, bench_id, "off")
        assert _power(mqtt_rec, bench_id, t)[1]["ovr"] == "off"
        assert _wait_pad(http, RAIL_SLOT, 0, 3) == 0
        if RAIL_PROBE:
            dark = [_next_soil_mv(mqtt_rec, bench_id, t + 1, 75) for _ in range(2)]
            assert max(dark) < 0.25 * min(powered), (
                f"forced-off rail still gives {dark} mV (powered: {powered}) — "
                "is the probe's VCC really on the rail pad?"
            )

        # forced on: pad high and it stays high across a reading
        t = _power_cmd(mqtt_rec, bench_id, "on")
        assert _power(mqtt_rec, bench_id, t)[1]["ovr"] == "on"
        assert _wait_pad(http, RAIL_SLOT, 1, 3) == 1, "forced-on rail pad is low"
        _next_soil_mv(mqtt_rec, bench_id, time.time(), 75)
        assert _pad(http, RAIL_SLOT) == 1, "a reading released a forced-on rail"

        # a mode write clears the override: demand again, low at idle
        k.set("pwr1_mode", "off")
        k.set("pwr1_mode", "demand")
        assert _wait_pad(http, RAIL_SLOT, 0, 10) == 0, "override survived a mode write"

        # mode `on`: high, and high again straight after a reboot
        k.set("pwr1_mode", "on")
        assert _wait_pad(http, RAIL_SLOT, 1, 5) == 1, "mode on, pad low"
        _reboot(mqtt_rec, bench_id)
        assert _pad(http, RAIL_SLOT) == 1, "mode-on rail low after a reboot"
    finally:
        k.restore()
        _reboot(mqtt_rec, bench_id)
