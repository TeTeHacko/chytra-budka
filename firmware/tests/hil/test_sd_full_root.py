"""
test_sd_full_root — #184: a card root with no free directory entry.

The field unit's root held ~16 k flat legacy photos (4 FAT entries each), which
is FatFs' 65 536-entry directory cap. mkdir of a day folder then failed with
EACCES, so no capture reached the SD, and the legacy migration couldn't move a
single file out (its target folder couldn't be created either) — a deadlock,
with 94 % of the card free.

This test rebuilds that root on the bench card through the debug fill
(/debug/sd_migrate?fill=…, bench builds only): some legacy files first, then
240-char pad names (20 entries each) until the directory can't grow, then
legacy and 8.3 names into the last slots. Then:
  1. a capture can't be saved and diag/selftest says sd_mkdir_errno=13 (the
     field's state, reproduced);
  2. after a reboot the migration frees the root (one legacy file deleted, the
     rest moved into 2026-05-22/) and the next capture lands in today's folder.

DESTRUCTIVE + SLOW: it formats the bench SD card before and after, and the
fill takes ~4.5 hours (FatFs rescans the whole directory on every create,
so it is quadratic: on the bench card 200 pads took 75 s, the next 200
195 s, the next 200 314 s).
Manual + opt-in, never in the OTA HIL gate. Runtime ~4.5 h (the fill), one
attempt (no reruns). Run it on purpose:

    CB_HIL_SD_FILL=1 ./run.sh --flash test_sd_full_root.py -m manual -s
"""

from __future__ import annotations

import json
import os
import re
import time

import pytest
from conftest import _reboot_and_wait

pytestmark = [
    # Never in the release gate (-m "not manual"): it holds the bench ~4.5 h.
    pytest.mark.manual,
    pytest.mark.needs("sd"),
    pytest.mark.state_change,
    # A rerun repeats a ~4.5 h fill on the shared bench; one attempt is enough.
    pytest.mark.flaky(reruns=0),
    pytest.mark.skipif(
        os.environ.get("CB_HIL_SD_FILL") != "1",
        reason="formats the bench SD and takes ~4.5 h — set CB_HIL_SD_FILL=1",
    ),
]

EACCES = 13
FILL_RE = re.compile(r"made=(\d+) errno=(\d+)")


def _selftest(http) -> dict:
    r = http.get("/selftest", timeout=15.0)
    assert r.status_code == 200, f"/selftest → {r.status_code}"
    return r.json()


def _format(http) -> None:
    r = http.get("/debug/sd_format?confirm=yes", timeout=120.0)
    assert r.status_code == 200 and r.text.startswith("OK"), r.text[:200]


def _fill(http, kind: str, *, limit: int | None = None, deadline: float) -> int:
    """Create `kind` files until the root is full (EACCES) or `limit` is hit.
    Returns how many were made."""
    total, t_start = 0, time.time()
    while time.time() < deadline:
        r = http.get(f"/debug/sd_migrate?fill={kind}", timeout=30.0)
        assert r.status_code == 200, f"fill={kind} → {r.status_code}: {r.text[:200]}"
        m = FILL_RE.search(r.text)
        assert m, r.text
        made, err = int(m.group(1)), int(m.group(2))
        total += made
        if total // 200 != (total - made) // 200:
            print(f"  fill={kind}: {total} made, {time.time() - t_start:.0f} s", flush=True)
        if err == EACCES:
            return total
        assert err == 0, f"fill={kind}: create failed with errno={err} (not 'full')"
        if limit is not None and total >= limit:
            return total
    pytest.fail(f"fill={kind} did not fill the root before the deadline ({total} made)")


def _capture(mqtt_rec, bench_id: str) -> dict:
    """cmd/photo → the event/photo of that capture (path "" = not on SD)."""
    base = mqtt_rec.latest(f"{bench_id}/event/photo")
    base_seq = -1
    if base:
        try:
            base_seq = json.loads(base.decode()).get("seq", -1)
        except (json.JSONDecodeError, AttributeError):
            pass
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/photo", "1", qos=1, retain=False)

    def _new(p: bytes) -> bool:
        try:
            return json.loads(p.decode()).get("seq", -1) > base_seq
        except (json.JSONDecodeError, AttributeError):
            return False

    raw = mqtt_rec.wait_for(f"{bench_id}/event/photo", _new, timeout=30.0, since=sent)
    return json.loads(raw)


def test_full_root_unblocks_after_migration(http, mqtt_rec, bench_id, mqtt_creds):
    if "sd_total_mb" not in _selftest(http):
        pytest.skip("no SD card mounted on the bench")
    if http.get("/debug/sd_migrate?fill=x", timeout=15.0).status_code == 404:
        pytest.skip("debug endpoints not in this build")

    _format(http)
    try:
        deadline = time.time() + 330 * 60
        t0 = time.time()
        # Legacy files at the front of the directory (where readdir — and so
        # the migration batch — starts), then the bulk, then the last slots.
        n_legacy = _fill(http, "legacy", limit=40, deadline=deadline)
        n_pad = _fill(http, "pad", deadline=deadline)
        n_legacy += _fill(http, "legacy", deadline=deadline)
        n_short = _fill(http, "short", deadline=deadline)
        print(
            f"filled in {time.time() - t0:.0f} s: {n_legacy} legacy, {n_pad} pad, {n_short} short"
        )
        # 65 536 entries = 20·pad + 4·legacy + 1·short (+ the volume label).
        used = 20 * n_pad + 4 * n_legacy + n_short
        assert 65530 <= used <= 65536, f"root not full: {used} entries"

        # 1. The field's state: no day folder, so no SD copy.
        ev = _capture(mqtt_rec, bench_id)
        assert ev.get("path") == "", f"saved into a full root?! {ev}"
        assert _selftest(http).get("sd_mkdir_errno") == EACCES

        # 2. A boot releases the fill's migration hold; the first pass (≤30 s
        # after boot, plus one full root scan to count) must make room.
        _reboot_and_wait(bench_id, mqtt_creds)
        t_boot = time.time()
        st = {}
        while time.time() < t_boot + 240:
            st = _selftest(http)
            if 0 <= st.get("sd_root_files", -1) < n_legacy:
                break
            time.sleep(10)
        else:
            pytest.fail(f"migration made no progress after boot: {st}")

        ev = _capture(mqtt_rec, bench_id)
        assert re.match(r"^/sdcard/\d{4}-\d{2}-\d{2}/", ev.get("path", "")), ev
        assert _selftest(http).get("sd_mkdir_errno") == 0

        idx = http.get("/photos.json", timeout=30.0).json()
        assert "2026-05-22" in idx.get("days", []), idx
        day = http.get("/photos.json?day=2026-05-22", timeout=30.0).json()
        assert day.get("total", 0) >= 1, day
    finally:
        _format(http)
