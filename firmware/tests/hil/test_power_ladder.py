"""
test_power_ladder — the battery-driven tier ladder, with a simulated cell (#202).

No board on the desk has a cell (owner, 2026-11-10), so the SOC ladder only
ever ran as "no battery → active". GET /debug/battery?soc=&mv= (debug builds,
RAM only) makes every battery accessor report a fake discharging cell, and
power_profile=auto then walks the real ladder:

    soc 90 → max, 50 → active, 35 → eco, 15 → sentinel,
    25 stays sentinel (hysteresis), 70 climbs back to max, clear → active.

At every tier the board must still do its job: a cmd/photo publishes. Eco and
Sentinel run with automatic light-sleep (#202 item 1), so there the photo
publish (TLS) and an HTTPS request are the light-sleep-under-load check, and
after the descent PIR must not be wedged (the known light-sleep failure).

Default thresholds (app_config): max 65, active 45, eco 28; leave = enter − 10
/ −7 / −6; soc_hib_en 0 keeps the auto ladder above hibernate.
"""

from __future__ import annotations

import time

import pytest

TIER_WAIT_S = 12.0  # profile_tick ~1 Hz; light-sleep tiers add DTIM latency
PHOTO_WAIT_S = 30.0


def _sim(http, **q) -> str:
    r = http.get("/debug/battery", params=q, timeout=15.0)
    assert r.status_code == 200, f"/debug/battery {q}: {r.status_code} {r.text[:120]}"
    return r.text


def _tier(mqtt_rec, bench_id, want: str, since: float) -> None:
    topic = f"{bench_id}/state/profile"
    try:
        mqtt_rec.wait_for(
            topic, lambda p: p.decode().lower() == want, timeout=TIER_WAIT_S, since=since
        )
    except TimeoutError:
        last = mqtt_rec.latest(topic)
        if last is None or last.decode().lower() != want:
            pytest.fail(f"tier {want!r} not reached; state/profile={last!r}")


def _photo_publishes(mqtt_rec, bench_id, tier: str) -> None:
    """Any event/photo received after the command counts. Not "seq > the last
    retained seq": seq is a per-boot RAM counter, so a retained one from an
    earlier boot can be higher than every photo of this boot (#206)."""
    topic = f"{bench_id}/event/photo"
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/photo", "1", qos=1)
    try:
        mqtt_rec.wait_for(topic, lambda p: True, timeout=PHOTO_WAIT_S, since=sent)
    except TimeoutError:
        pytest.fail(f"in {tier}: cmd/photo published nothing within {PHOTO_WAIT_S:.0f} s")


@pytest.mark.needs("camera")
def test_ladder_walks_with_a_simulated_cell(board_wired, http, https, mqtt_rec, cfg, bench_id):
    cfg("power_profile", "auto")
    try:
        steps = [(90, "max"), (50, "active"), (35, "eco"), (15, "sentinel")]
        for soc, tier in steps:
            t0 = time.time()
            body = _sim(http, soc=soc, mv=3700)
            assert "sim=1" in body, body
            _tier(mqtt_rec, bench_id, tier, t0)
            _photo_publishes(mqtt_rec, bench_id, tier)
            if tier in ("eco", "sentinel"):
                # light-sleep tier: TLS still serves
                r = https.get("/selftest", timeout=20.0)
                assert r.status_code == 200, f"HTTPS /selftest in {tier}: {r.status_code}"

        # hysteresis: 25 % is under eco's enter (28) — stays sentinel
        _sim(http, soc=25, mv=3650)
        time.sleep(5.0)
        last = mqtt_rec.latest(f"{bench_id}/state/profile")
        assert last is not None and last.decode().lower() == "sentinel", (
            f"25 % left sentinel (hysteresis broken): {last!r}"
        )

        # charged back up: climbs to max
        t0 = time.time()
        _sim(http, soc=70, mv=4000)
        _tier(mqtt_rec, bench_id, "max", t0)
        _photo_publishes(mqtt_rec, bench_id, "max (after the climb)")

        # after the light-sleep tiers: PIR not wedged (#202 item 1)
        body = http.get("/selftest", timeout=20.0).json()
        assert body.get("pir_wedged") is not True, f"PIR wedged after light-sleep: {body}"
    finally:
        try:
            t0 = time.time()
            _sim(http, clear=1)
            _tier(mqtt_rec, bench_id, "active", t0)  # no cell again → auto = active
        finally:
            cfg("power_profile", "active")
