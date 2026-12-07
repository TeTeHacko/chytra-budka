"""
test_multi_pir — two PIRs on one board are told apart by channel (#130).

pir.1 publishes on state/motion (+ state/motion_count) and triggers a photo
"pir"; pir.N (N > 1) uses state/motion_N / state/motion_count_N / "pir_N".
Each channel's event must show up on its own topics only.

The motion is injected with the debug build's /debug/pir?inject=<ch>: that
covers the event → MQTT → photo-trigger path, not the GPIO. The GPIO side is
a manual check (wave at each sensor, watch /debug/pir).

The PIR channels come from the board's own state/pins, so the test follows
the wiring: fewer than two mapped PIRs → skip.

Caveat: a real person moving in front of the bench during the test can fire
the other channel and fail the "only its own topic" check — rerun.
"""

from __future__ import annotations

import json
import time

import pytest

ON_WINDOW = 10.0  # inject → state/motion* ON; the main loop ticks well under this
QUIET_WINDOW = 40.0  # MOTION_HOLD_MS is 10 s; a channel quiet this long isn't firing


def _pir_channels(mqtt_rec, bench_id: str) -> list[int]:
    raw = mqtt_rec.wait_for(f"{bench_id}/state/pins", timeout=15.0)
    chans = []
    for s in json.loads(raw.decode()).get("slots", []):
        fn = s.get("fn", "")
        if fn.startswith("pir.") and s.get("ok"):
            chans.append(int(fn.split(".", 1)[1]))
    return sorted(chans)


def _sfx(ch: int) -> str:
    return "" if ch == 1 else f"_{ch}"


def _wait_quiet(mqtt_rec, topic: str) -> bool:
    """True once `topic` reads OFF (a level, not an edge). An injected event on
    a channel that is already ON publishes no new ON, so inject only when quiet."""
    try:
        mqtt_rec.wait_for(topic, lambda p: p.strip() == b"OFF", timeout=QUIET_WINDOW)
    except TimeoutError:
        return False
    latest = mqtt_rec.latest(topic)
    return latest is not None and latest.strip() == b"OFF"


def _went_on(mqtt_rec, topic: str, since: float) -> bool:
    with mqtt_rec._lock:
        return any(
            t == topic and ts >= since and p.strip() == b"ON" for t, p, ts in mqtt_rec._messages
        )


@pytest.mark.needs(pir=2)
def test_each_pir_channel_reports_on_its_own(http, mqtt_rec, bench_id, cfg):
    chans = _pir_channels(mqtt_rec, bench_id)
    if len(chans) < 2:
        pytest.skip(f"needs 2+ PIRs mapped — state/pins has pir channels {chans}")
    probe = http.get("/debug/pir", timeout=5.0)
    if probe.status_code == 404:
        pytest.skip("/debug/pir not registered — not a debug build")
    cfg("pir_enabled", "ON")
    cfg("cam_enabled", "ON")

    for ch in chans:
        motion = f"{bench_id}/state/motion{_sfx(ch)}"
        if not _wait_quiet(mqtt_rec, motion):
            pytest.skip(
                f"pir.{ch} kept {motion} ON for {QUIET_WINDOW:.0f} s on its own (real motion "
                "or a noisy sensor) — an injected event can't be told apart"
            )
        sent = time.time()
        r = http.get(f"/debug/pir?inject={ch}", timeout=5.0)
        assert r.status_code == 200, f"inject pir.{ch}: {r.status_code} {r.text[:200]}"

        mqtt_rec.wait_for(motion, lambda p: p.strip() == b"ON", timeout=ON_WINDOW, since=sent)
        count = mqtt_rec.wait_for(
            f"{bench_id}/state/motion_count{_sfx(ch)}", timeout=ON_WINDOW, since=sent
        )
        assert int(count.decode()) >= 1

        want = "pir" if ch == 1 else f"pir_{ch}"

        def _is_trigger(p: bytes, want=want) -> bool:
            try:
                return json.loads(p.decode()).get("trigger") == want
            except (ValueError, AttributeError):
                return False

        mqtt_rec.wait_for(f"{bench_id}/event/photo", _is_trigger, timeout=20.0, since=sent)

        for other in chans:
            if other == ch:
                continue
            topic = f"{bench_id}/state/motion{_sfx(other)}"
            assert not _went_on(mqtt_rec, topic, sent), (
                f"injecting pir.{ch} also turned {topic} ON — channels are not kept apart "
                "(or someone moved in front of the bench: rerun)"
            )

    # /debug/pir lists every channel, named by channel
    body = http.get("/debug/pir", timeout=5.0).text
    for ch in chans:
        assert f"pir.{ch} " in body, f"/debug/pir has no pir.{ch} line:\n{body}"


def test_inject_unknown_channel_is_404(http):
    r = http.get("/debug/pir?inject=4", timeout=5.0)
    if r.status_code == 200 and "pir.4 " in r.text:
        pytest.skip("pir.4 is mapped on this board")
    assert r.status_code == 404, f"expected 404 for an unarmed channel, got {r.status_code}"


@pytest.mark.needs(pir=2)
def test_pir_discovery_numbers_every_channel(mqtt_rec, bench_id):
    """#139: with 2+ PIRs every one is numbered ("Motion 1", "Motion 2"),
    pir.1 keeps its object id (unique_id → history), and channels that are not
    mapped have no retained discovery left (the _1 index name of older builds
    included)."""
    chans = _pir_channels(mqtt_rec, bench_id)
    if len(chans) < 2:
        pytest.skip(f"needs 2+ PIRs mapped — state/pins has pir channels {chans}")
    disc = f"homeassistant/+/{bench_id}/+/config"
    mqtt_rec._client.subscribe(disc)
    time.sleep(3.0)  # retained replay
    try:
        with mqtt_rec._lock:
            last: dict[str, bytes] = {}
            for t, p, _ts in mqtt_rec._messages:
                if t.startswith("homeassistant/") and f"/{bench_id}/motion" in t:
                    last[t] = p
    finally:
        mqtt_rec._client.unsubscribe(disc)
    live = {t: json.loads(p.decode()) for t, p in last.items() if p}

    problems = []
    for ch in chans:
        b = f"homeassistant/binary_sensor/{bench_id}/motion{_sfx(ch)}/config"
        c = f"homeassistant/sensor/{bench_id}/motion_count{_sfx(ch)}/config"
        for topic, want in ((b, f"Motion {ch}"), (c, f"Motion Events {ch}")):
            got = live.get(topic, {}).get("name")
            if got != want:
                problems.append(f"{topic}: name {got!r}, want {want!r}")
    allowed = {
        f"homeassistant/{comp}/{bench_id}/{obj}{_sfx(ch)}/config"
        for ch in chans
        for comp, obj in (("binary_sensor", "motion"), ("sensor", "motion_count"))
    }
    problems += [f"{t}: stale, channel not mapped" for t in live if t not in allowed]
    assert not problems, "\n".join(problems)
