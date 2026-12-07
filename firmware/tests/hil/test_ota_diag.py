"""HIL: diag/ota says which OTA step failed and why (#185).

state/ota stays the short status ("error", "up-to-date", …). Next to it the
board publishes retained <id>/diag/ota JSON: step, esp_err, TLS error, HTTP
status, internal RAM. A desk board sat on a bare "error" for a day; with this the
failing step is readable remotely.

1. ota_url → a path that doesn't exist on the OTA host: the check fails in
   "begin" with the server's 4xx in "http".
2. ota_url back to the canonical one: the next check is not a failure
   (up-to-date / downgrade-blocked for a dev build), so "step" is empty — a
   stale error never lingers.
"""

from __future__ import annotations

import json
import time

import pytest
from test_ota_downgrade import CANONICAL_OTA_URL, _set_ota_enabled, _set_ota_url

MISSING_URL = "https://cb.example.com/ota/chytra-budka/does-not-exist-hil.bin"


def _check(mqtt_rec, bench_id: str, url: str) -> dict:
    """cmd/ota → the diag/ota of a check of `url`. A fresh image answers
    pending-verify (no diag) until mark-valid at 180 s, so keep asking. A
    cmd/ota during a running check queues another one, and the boot's own
    periodic check can overlap: only a diag naming `url` counts."""
    deadline = time.time() + 300.0
    while time.time() < deadline:
        t0 = time.time()
        mqtt_rec._client.publish(f"{bench_id}/cmd/ota", "", qos=1)
        st = mqtt_rec.wait_for(
            f"{bench_id}/state/ota",
            lambda p: p.strip() not in (b"checking", b"downloading", b""),
            timeout=120.0,
            since=t0,
        ).strip()
        if st == b"pending-verify":
            time.sleep(15)
            continue
        try:
            raw = mqtt_rec.wait_for(
                f"{bench_id}/diag/ota",
                lambda p: json.loads(p).get("url") == url,
                timeout=60.0,
                since=t0,
            )
        except TimeoutError:
            continue  # that state/ota belonged to a check of the previous URL
        return json.loads(raw)
    pytest.fail("the bench stayed pending-verify for 5 min")


@pytest.mark.state_change
def test_diag_ota_names_the_failing_step(mqtt_rec, bench_id, request):
    def _restore() -> None:
        for fn in (
            lambda: _set_ota_url(mqtt_rec, bench_id, CANONICAL_OTA_URL),
            lambda: _set_ota_enabled(mqtt_rec, bench_id, False),
        ):
            try:
                fn()
            except (TimeoutError, AssertionError):
                pass

    request.addfinalizer(_restore)
    _set_ota_url(mqtt_rec, bench_id, MISSING_URL)
    _set_ota_enabled(mqtt_rec, bench_id, True)

    d = _check(mqtt_rec, bench_id, MISSING_URL)
    assert d["status"] == "error" and d["step"] == "begin", d
    assert 400 <= d.get("http", 0) < 500, f"no HTTP status for a missing image: {d}"
    assert d.get("err"), d
    assert d["int_free"] > 0 and 0 < d["int_largest"] <= d["int_free"], d
    # An HTTP error is never a reason for the RAM self-repair reboot (#185).
    assert "reboot" not in d, f"a 404 asked for a self-repair reboot: {d}"

    _set_ota_url(mqtt_rec, bench_id, CANONICAL_OTA_URL)
    d = _check(mqtt_rec, bench_id, CANONICAL_OTA_URL)
    assert d["step"] == "" and "err" not in d, f"a good check still reports a failure: {d}"
    assert d["status"] in ("up-to-date", "downgrade-blocked", "blocked-unknown-version"), d
    assert d.get("http") == 200 and d.get("ver", "").startswith("v"), d
