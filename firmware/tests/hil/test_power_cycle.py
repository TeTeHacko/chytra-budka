"""
test_power_cycle — cmd/power cycle: off at once, back to the state the rail
had before the cycle after 2 s, and both changes visible on state/power
without waiting for the 10 s tick (#209).

A rail forced on over an `off` mode (the rev4 7-seg rails) must come back
on, still forced: the cycle used to end in "no override", which left it off
for good (owner report, #209).

The restore runs on the esp_timer task, which leaves the publish to the main
loop; it used to wait for the 10 s sensor tick, so the manager showed the
end of a cycle up to 10 s late. Needs a mapped rail that is ON by its mode
(on / awake / lowbat without a cut-off) so the restore is visible — on the
rev4 boards power.1 (TCA P7, MESH_EN; no radio fitted, safe to toggle).
"""

from __future__ import annotations

import json
import re
import time

import hil_board
import pytest

CYCLE_OFF_S = 2.0
PUBLISH_SLACK_S = 2.0  # MQTT round-trip + a few main-loop passes, well under 10 s
# The command's own way in: the first cmd/* after the session's restore reboot
# took over 2 s on ex05 (the board is still busy coming up). That isn't what
# #209 is about — the off is published by the command handler itself. The
# strict bound is on the restore: off → back on within CYCLE_OFF_S + slack.
CMD_SLACK_S = 10.0


def _rail_on(payload: bytes, ch: int) -> bool | None:
    for r in json.loads(payload).get("rails", []):
        if r.get("ch") == ch:
            return bool(r.get("on"))
    return None


def _rail(payload: bytes, ch: int) -> dict | None:
    for r in json.loads(payload).get("rails", []):
        if r.get("ch") == ch:
            return r
    return None


def _mapped_rails() -> list[int]:
    """Mapped rails, minus relay rails that switch another board (#213)."""
    b = hil_board.current()
    relays = hil_board.relay_rails(b)
    return sorted(
        ch
        for k, v in b.cfg.items()
        if k.startswith("pin_") and v.startswith("power.")
        for ch in [int(v.split(".", 1)[1])]
        if ch not in relays
    )


SETTLE_S = 30.0  # the session's restore reboots the board; rails settle after


def _wait_rail(mqtt_rec, bench_id: str, ok) -> int | None:
    """The first mapped rail for which ok(rail) holds, waiting up to SETTLE_S
    for a state/power that has one. The first message alone isn't enough: it
    can be the one from right after the session's restore reboot, before the
    rails settled — the test then skipped (or failed and reran) on ex05
    while power.1 was there all along (#209)."""
    chans = _mapped_rails()

    def pick(p: bytes) -> int | None:
        return next((c for c in chans if ok(_rail(p, c) or {})), None)

    try:
        raw = mqtt_rec.wait_for(
            f"{bench_id}/state/power", lambda p: pick(p) is not None, timeout=SETTLE_S
        )
    except TimeoutError:
        return None
    return pick(raw)


def _a_rail_on_by_mode(mqtt_rec, bench_id: str) -> int | None:
    return _wait_rail(mqtt_rec, bench_id, lambda r: bool(r.get("on")) and r.get("ovr") == "none")


def test_cycle_end_shows_without_the_10s_tick(board_wired, mqtt_rec, bench_id):
    ch = _a_rail_on_by_mode(mqtt_rec, bench_id)
    if ch is None:
        pytest.skip("no mapped power rail that is on by its mode")
    topic = f"{bench_id}/state/power"
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps({"ch": ch, "op": "cycle"}), qos=1)
    try:
        mqtt_rec.wait_for(topic, lambda p: _rail_on(p, ch) is False, timeout=CMD_SLACK_S, since=t0)
        t_off = time.time()
        mqtt_rec.wait_for(
            topic,
            lambda p: _rail_on(p, ch) is True,
            timeout=CYCLE_OFF_S + PUBLISH_SLACK_S,
            since=t_off,
        )
    except TimeoutError:
        pytest.fail(
            f"power.{ch} cycle: state/power didn't show off within {CMD_SLACK_S:.0f} s of the "
            f"command, or back on within {CYCLE_OFF_S + PUBLISH_SLACK_S:.0f} s of the off — "
            "the restore waits for the 10 s tick again (#209)"
        )
    t_on = time.time()
    print(
        f"\n[hil] power.{ch} cycle: off seen {t_off - t0:.1f} s after the command, "
        f"back on {t_on - t_off:.1f} s after that"
    )


def test_cycle_of_a_forced_on_rail_comes_back_on(board_wired, mqtt_rec, bench_id):
    topic = f"{bench_id}/state/power"
    ch = _wait_rail(mqtt_rec, bench_id, lambda r: r.get("mode") == "off")
    if ch is None:
        pytest.skip("no mapped power rail in mode off")
    cmd = f"{bench_id}/cmd/power"
    try:
        t0 = time.time()
        mqtt_rec._client.publish(cmd, json.dumps({"ch": ch, "op": "on"}), qos=1)
        mqtt_rec.wait_for(
            topic,
            lambda p: (
                (_rail(p, ch) or {}).get("on") is True and (_rail(p, ch) or {}).get("ovr") == "on"
            ),
            timeout=PUBLISH_SLACK_S + 3.0,
            since=t0,
        )
        t1 = time.time()
        mqtt_rec._client.publish(cmd, json.dumps({"ch": ch, "op": "cycle"}), qos=1)
        mqtt_rec.wait_for(topic, lambda p: _rail_on(p, ch) is False, timeout=CMD_SLACK_S, since=t1)
        t_off = time.time()
        try:
            raw = mqtt_rec.wait_for(
                topic,
                lambda p: _rail_on(p, ch) is True,
                timeout=CYCLE_OFF_S + PUBLISH_SLACK_S,
                since=t_off,
            )
        except TimeoutError:
            pytest.fail(
                f"power.{ch} (mode off, forced on) stayed off after a cycle — the cycle "
                "dropped the override instead of restoring it (#209)"
            )
        assert (_rail(raw, ch) or {}).get("ovr") == "on", (
            f"power.{ch} after the cycle: {_rail(raw, ch)} — want the `on` override back"
        )
    finally:
        # as test_ext_seg7 leaves its rails: forced off (= the mode's off);
        # the next reset/reboot drops the override
        mqtt_rec._client.publish(cmd, json.dumps({"ch": ch, "op": "off"}), qos=1)


# ── #213: cycle with off_s, a second cycle refused, a reboot mid-cycle ─────
# The relay rails (another board's supply) use exactly this path; here it
# runs on a rail that switches nothing (power.1 = TCA P7 on ex05, no radio
# fitted), its pin read back from the chip via /debug/pins.


def _pin_level(http, slot: str) -> int:
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    m = re.search(rf"^{re.escape(slot)}(?: gpio=\d+)? lvl=(-?\d+)$", r.text, re.M)
    assert m, f"{slot} missing in /debug/pins:\n{r.text}"
    return int(m.group(1))


def _cycle_off_phase(mqtt_rec, bench_id, ch: int, off_s, during=None) -> float:
    """Send cycle (off_s or none); return seconds from 'off' to 'on' on
    state/power. `during(t_off)` runs inside the off phase."""
    topic = f"{bench_id}/state/power"
    body = {"ch": ch, "op": "cycle"}
    if off_s is not None:
        body["off_s"] = off_s
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps(body), qos=1)
    mqtt_rec.wait_for(topic, lambda p: _rail_on(p, ch) is False, timeout=CMD_SLACK_S, since=t0)
    t_off = time.time()
    if during:
        during(t_off)
    mqtt_rec.wait_for(
        topic,
        lambda p: _rail_on(p, ch) is True,
        timeout=(off_s or CYCLE_OFF_S) + 30 + PUBLISH_SLACK_S,
        since=t_off,
    )
    return time.time() - t_off


def test_cycle_off_s_is_timed_and_not_extended(board_wired, http, mqtt_rec, bench_id):
    ch = _a_rail_on_by_mode(mqtt_rec, bench_id)
    if ch is None:
        pytest.skip("no mapped power rail that is on by its mode")
    slot = (_rail(mqtt_rec.latest(f"{bench_id}/state/power"), ch) or {}).get("s")
    lvl_on = _pin_level(http, slot)
    seen = {}

    def during(t_off):
        seen["pin"] = _pin_level(http, slot)
        # a second cycle inside the off phase: refused, the end stays put
        mqtt_rec._client.publish(
            f"{bench_id}/cmd/power", json.dumps({"ch": ch, "op": "cycle", "off_s": 30}), qos=1
        )

    off = _cycle_off_phase(mqtt_rec, bench_id, ch, 5, during)
    print(f"\n[hil] power.{ch} ({slot}) off_s 5: off for {off:.1f} s, pin {lvl_on}→{seen['pin']}")
    assert seen["pin"] == 1 - lvl_on, f"{slot}: the pin didn't change during the cut"
    assert 4.0 <= off <= 5 + PUBLISH_SLACK_S + 1.0, (
        f"off phase {off:.1f} s for off_s 5 — a second cycle extended it?"
    )
    time.sleep(1.0)
    assert _pin_level(http, slot) == lvl_on, f"{slot}: not back after the cycle"


def test_cycle_off_s_is_clamped(board_wired, mqtt_rec, bench_id):
    ch = _a_rail_on_by_mode(mqtt_rec, bench_id)
    if ch is None:
        pytest.skip("no mapped power rail that is on by its mode")
    off = _cycle_off_phase(mqtt_rec, bench_id, ch, 1)  # → 2 s
    assert 1.5 <= off <= 2 + PUBLISH_SLACK_S + 1.0, f"off_s 1 gave {off:.1f} s, want ~2"
    off = _cycle_off_phase(mqtt_rec, bench_id, ch, None)  # default 2 s
    assert 1.5 <= off <= 2 + PUBLISH_SLACK_S + 1.0, f"default cycle {off:.1f} s, want ~2"


def test_reboot_mid_cycle_restores_the_rail(board_wired, http, mqtt_rec, bench_id):
    """off_s 99 → clamped to 30 s; a reboot 3 s in: the expander keeps its
    outputs through an ESP reset, so the new boot must write the rail's level
    back (pins_init), not wait out the cut (#213)."""
    ch = _a_rail_on_by_mode(mqtt_rec, bench_id)
    if ch is None:
        pytest.skip("no mapped power rail that is on by its mode")
    topic = f"{bench_id}/state/power"
    slot = (_rail(mqtt_rec.latest(topic), ch) or {}).get("s")
    lvl_on = _pin_level(http, slot)
    t0 = time.time()
    body = json.dumps({"ch": ch, "op": "cycle", "off_s": 99})
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", body, qos=1)
    mqtt_rec.wait_for(topic, lambda p: _rail_on(p, ch) is False, timeout=CMD_SLACK_S, since=t0)
    assert _pin_level(http, slot) == 1 - lvl_on
    time.sleep(3)
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/reboot", "1", qos=1)
    mqtt_rec.wait_for(
        f"{bench_id}/state/availability", lambda p: p == b"online", timeout=120, since=sent + 1
    )
    mqtt_rec.wait_for(topic, lambda p: _rail_on(p, ch) is True, timeout=30, since=sent + 1)
    time.sleep(5)  # HTTP up
    assert _pin_level(http, slot) == lvl_on, f"{slot} still cut after the reboot"
    assert time.time() - t0 < 30, "checked after the 30 s cut would have ended anyway"
