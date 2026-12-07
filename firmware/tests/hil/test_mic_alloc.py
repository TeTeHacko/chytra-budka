"""
test_mic_alloc — #193: the mic survives a failed I²S allocation and a
closed/reopened audio window.

cb-ex05 (rev4, BLE on) failed `i2s_alloc_dma_desc` once at boot and the mic
stayed dead for the whole uptime. The fix: allocate the channel before BLE,
keep it across audio_end (disable, not delete), and retry a failed allocation
every AUDIO_ALLOC_RETRY_MS (30 s) while audio is wanted.

The bench has too much free RAM to fail the allocation for real, so the debug
build fails it on demand: GET /debug/audio?drop=1&fail=N frees the channel and
fails the next N allocations. GET /debug/audio reports `mic ready=<0|1>
frames=<n>`.
"""

from __future__ import annotations

import re
import time

import pytest

RETRY_S = 30.0


def _mic(http) -> tuple[int, int]:
    r = http.get("/debug/audio", timeout=10.0)
    if r.status_code == 404:
        pytest.skip("no /debug/audio (not a debug build)")
    assert r.status_code == 200, r.text[:200]
    m = re.search(r"ready=(\d) frames=(\d+)", r.text)
    assert m, f"unexpected /debug/audio body: {r.text!r}"
    return int(m.group(1)), int(m.group(2))


def _stats(http) -> dict[str, int]:
    r = http.get("/debug/audio", timeout=10.0)
    if r.status_code == 404:
        pytest.skip("no /debug/audio (not a debug build)")
    return {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", r.text)}


def _wait_mic(http, ready: int, timeout: float) -> tuple[float, int]:
    t0 = time.time()
    last = (-1, -1)
    while time.time() - t0 < timeout:
        last = _mic(http)
        if last[0] == ready:
            return time.time() - t0, last[1]
        time.sleep(1.0)
    raise AssertionError(f"mic never reached ready={ready} in {timeout:.0f}s (last {last})")


def _wait_frames_grow(http, base: int, timeout: float = 10.0) -> int:
    t0 = time.time()
    while time.time() - t0 < timeout:
        _, n = _mic(http)
        if n > base:
            return n
        time.sleep(0.5)
    raise AssertionError(f"mic frames stuck at {base} for {timeout:.0f}s — channel not pumping")


@pytest.fixture
def audio_on(cfg):
    """Active tier + window disabled → audio wanted. Restored afterwards."""
    cfg("power_profile", "active")
    cfg("audio_on_h", 0)
    cfg("audio_off_h", 0)
    yield
    cfg("audio_on_h", 0)
    cfg("audio_off_h", 0)
    cfg("power_profile", "active")


def test_failed_alloc_is_retried(http, audio_on):
    """One failed allocation → mic down, then back on its own ~30 s later."""
    _wait_mic(http, 1, timeout=20.0)
    r = http.get("/debug/audio?drop=1&fail=1", timeout=10.0)
    assert r.status_code == 200, r.text[:200]
    _wait_mic(http, 0, timeout=5.0)
    back_after, frames = _wait_mic(http, 1, timeout=RETRY_S + 20.0)
    # Not instantly: the first begin failed, so this is the retry that did it.
    assert back_after >= RETRY_S - 8.0, (
        f"mic back after {back_after:.1f}s — too early for the retry"
    )
    _wait_frames_grow(http, frames)


def test_closed_window_keeps_channel(http, cfg, mqtt_rec, bench_id, audio_on):
    """Close + reopen the active-hours window → the kept channel pumps again."""
    from test_power_mode import _bench_hour, _wait_audio_active

    _wait_mic(http, 1, timeout=20.0)
    closed = (_bench_hour() + 6) % 24
    cfg("audio_on_h", closed)
    cfg("audio_off_h", (closed + 1) % 24)
    _wait_audio_active(mqtt_rec, bench_id, "OFF")
    _wait_mic(http, 0, timeout=5.0)
    _, frames = _mic(http)

    cfg("audio_on_h", 0)
    cfg("audio_off_h", 0)
    _wait_audio_active(mqtt_rec, bench_id, "ON")
    _wait_mic(http, 1, timeout=5.0)
    _wait_frames_grow(http, frames)


def test_mic_reads_at_full_rate(http, audio_on):
    """#195: ~16 kHz / 256 mono samples ≈ 62 frames/s, and no empty reads.

    The read timeout was a tick count handed to a millisecond API (20 ms
    against a 16 ms frame): ~11 empty reads/s, each followed by a 40 ms
    back-off, and ~59 frames/s instead of 62.5."""
    _wait_mic(http, 1, timeout=20.0)
    time.sleep(3.0)
    a, t0 = _stats(http), time.time()
    time.sleep(15.0)
    b, t1 = _stats(http), time.time()
    dt = t1 - t0
    fps = (b["frames"] - a["frames"]) / dt
    zero = b["zero"] - a["zero"]
    assert zero <= 1, f"{zero} empty i2s reads in {dt:.0f}s ({fps:.1f} frames/s)"
    # The bench measures 61.4 (the PDM clock divider lands a little under
    # 16 kHz); the bug gave 59.2. 60.5 separates them with margin both ways.
    assert fps >= 60.5, f"mic delivers {fps:.2f} frames/s, expected ~61.4"
