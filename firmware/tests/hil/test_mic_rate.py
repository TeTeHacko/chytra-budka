"""
test_mic_rate — the PDM mic delivers the sample rate everything declares (#196).

The stream header, /mic.wav, the relay and the VAD all say I2S_SAMPLE_RATE
(16000). #196 measured ~15.7 kHz (61.4 frames/s of 256 samples) over HTTP
poll timing. This measures it on the device's own clock: frames and t_us from
/debug/audio, twice, WINDOW_S apart. It also reports the I2S DMA queue
overflows in the window: a short rate WITH overflows is lost data (the reader
falls behind), not a wrong clock.
"""

from __future__ import annotations

import re
import time

import pytest

RATE = 16000
SAMPLES_PER_FRAME = 256
WINDOW_S = 60.0
TOLERANCE = 0.005  # 0.5 %; the divider math says < 0.01 %


def _audio(http) -> dict[str, int]:
    r = http.get("/debug/audio", timeout=10.0)
    assert r.status_code == 200, f"/debug/audio → {r.status_code}"
    vals = dict(re.findall(r"(\w+)=(-?\d+)", r.text))
    for k in ("ready", "frames", "ovf", "t_us"):
        assert k in vals, f"/debug/audio has no {k}= (firmware before #196?):\n{r.text}"
    return {k: int(v) for k, v in vals.items()}


@pytest.mark.needs("mic")
def test_mic_delivers_its_declared_rate(board_wired, http):
    a = _audio(http)
    if not a["ready"]:
        pytest.skip("mic not running (audio window closed or mic off)")
    time.sleep(WINDOW_S)
    b = _audio(http)
    frames = b["frames"] - a["frames"]
    dt = (b["t_us"] - a["t_us"]) / 1e6
    ovf = b["ovf"] - a["ovf"]
    rate = frames * SAMPLES_PER_FRAME / dt
    print(f"\n[hil] mic: {frames} frames in {dt:.2f} s = {rate:.1f} Hz, {ovf} DMA overflows")
    assert frames > 0, "no frames in the window — the mic stopped"
    assert abs(rate - RATE) / RATE <= TOLERANCE, (
        f"mic delivers {rate:.1f} Hz, declared {RATE} ({(rate / RATE - 1) * 100:+.2f} %); "
        f"{ovf} DMA queue overflows in the window — "
        + ("data is being dropped, the reader falls behind" if ovf else "no drops: the clock")
    )
