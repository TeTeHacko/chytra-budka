"""#216: buzzer_vol sets the buzzer's LEDC duty, live, for every sound.

A long cmd/beep plays while /debug/audio reads the channel's duty: tone mode
(spkr_tone ON) gives 512 (50 %) at 100, 171 at 50 (amplitude ∝ sin(π·d)),
0 at 0 = muted. The knob is put back at the end."""

from __future__ import annotations

import re
import time

import pytest

TONE_MS = 2500
EXPECT = {100: 512, 50: 171, 0: 0}


def _duty(http) -> int:
    r = http.get("/debug/audio", timeout=10.0)
    assert r.status_code == 200, f"/debug/audio → {r.status_code}"
    m = re.search(r"^buzzer duty=(-?\d+)$", r.text, re.M)
    assert m, f"no buzzer duty in /debug/audio:\n{r.text}"
    return int(m.group(1))


def _duty_during_beep(mqtt_rec, bench_id, http) -> int:
    mqtt_rec._client.publish(f"{bench_id}/cmd/beep", f"1000,{TONE_MS}", qos=1)
    end = time.time() + TONE_MS / 1000
    seen = []
    time.sleep(0.6)
    while time.time() < end - 0.3:
        seen.append(_duty(http))
        time.sleep(0.3)
    # the most common reading while the note sounds
    return max(set(seen), key=seen.count) if seen else -1


@pytest.mark.needs("buzzer")
def test_buzzer_vol_sets_the_duty(board_wired, http, mqtt_rec, bench_id, cfg):
    if _duty(http) < 0:
        pytest.skip("no buzzer set up on this board")
    if cfg("spkr_tone", "ON") != "ON":
        pytest.skip("tone mode not settable")
    try:
        for vol, want in EXPECT.items():
            assert cfg("buzzer_vol", str(vol)) == str(vol)
            got = _duty_during_beep(mqtt_rec, bench_id, http)
            print(f"buzzer_vol {vol} → duty {got}")
            assert got == want, f"buzzer_vol {vol}: duty {got}, want {want}"
            time.sleep(0.5)
    finally:
        cfg("buzzer_vol", "100")
