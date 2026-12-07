"""HIL: the OTA downgrade guard and its rollback opt-in (#122).

The board refuses an image whose version is older than the one it runs
(state/ota=downgrade-blocked) unless the operator sends cmd/ota
{"allow_downgrade":true}, which is what tools/ota_rollback.sh does. This test
covers both on the bench, in that order:

1. point the bench's ota_url at an older archived signed build, trigger a
   plain cmd/ota → refused with a clear state/ota, still on the same image;
2. trigger cmd/ota with the opt-in → the older image installs and the bench
   comes back on it (the rollback path).

It LEAVES THE BENCH ON THE OLDER IMAGE: reflash the build under test
afterwards (flash_safe.sh). That is why it is opt-in:

    CB_OTA_OLDER_URL=https://cb.example.com/ota/chytra-budka/archive/v0.19.3/chytra-budka.bin \
        ./run.sh test_ota_downgrade.py

The archived build must be older than the image on the bench and must carry
v0.17.0+ (encrypted NVS). Bench only — never point a fleet board at it.
"""

from __future__ import annotations

import json
import os
import re
import time

import pytest

CANONICAL_OTA_URL = "https://cb.example.com/ota/chytra-budka/chytra-budka.bin"


def _version(payload: bytes) -> str:
    return json.loads(payload.decode()).get("version", "")


def _is(want: str):
    return lambda p: p.strip() == want.encode()


def _set_ota_url(mqtt_rec, bench_id: str, url: str) -> None:
    t0 = time.time()
    mqtt_rec._client.publish(
        f"{bench_id}/cmd/endpoint", json.dumps({"set": {"ota_url": url}}), qos=1
    )
    ack = mqtt_rec.wait_for(f"{bench_id}/state/endpoint", timeout=15.0, since=t0)
    assert b"applied" in ack, f"ota_url not applied: {ack!r}"


def _set_ota_enabled(mqtt_rec, bench_id: str, on: bool) -> None:
    val = "ON" if on else "OFF"
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/cfg/ota_enabled", val, qos=1)
    mqtt_rec.wait_for(f"{bench_id}/state/cfg/ota_enabled", _is(val), timeout=15.0, since=t0)


@pytest.mark.state_change
def test_older_image_refused_then_rollback_with_optin(mqtt_rec, bench_id: str, request) -> None:
    older_url = os.environ.get("CB_OTA_OLDER_URL")
    if not older_url:
        pytest.skip(
            "needs CB_OTA_OLDER_URL (an older archived signed build); it leaves "
            "the bench on that build, so it never runs by default"
        )
    m = re.search(r"/archive/(v[^/]+)/", older_url)
    older_ver = os.environ.get("CB_OTA_OLDER_VERSION") or (m.group(1) if m else "")
    assert older_ver, "set CB_OTA_OLDER_VERSION (cannot derive it from the URL)"

    avail = f"{bench_id}/state/availability"
    fw = f"{bench_id}/state/fw_version"
    ota = f"{bench_id}/state/ota"

    mqtt_rec.wait_for(avail, _is("online"), timeout=60.0)
    running = _version(mqtt_rec.wait_for(fw, timeout=30.0))
    assert running and running != older_ver, f"bench already runs {older_ver}"

    def _restore() -> None:
        # Whatever image the bench ends on, leave it pointed at the canonical
        # URL with OTA pinned off, as the lifecycle expects.
        for fn in (
            lambda: _set_ota_url(mqtt_rec, bench_id, CANONICAL_OTA_URL),
            lambda: _set_ota_enabled(mqtt_rec, bench_id, False),
        ):
            try:
                fn()
            except (TimeoutError, AssertionError):
                pass

    request.addfinalizer(_restore)
    _set_ota_url(mqtt_rec, bench_id, older_url)
    _set_ota_enabled(mqtt_rec, bench_id, True)

    # 1. Plain cmd/ota: refused. A freshly flashed image answers
    #    "pending-verify" until mark-valid (180 s of uptime), so keep asking.
    deadline = time.time() + 300.0
    status = b""
    while time.time() < deadline:
        t0 = time.time()
        mqtt_rec._client.publish(f"{bench_id}/cmd/ota", "", qos=1)
        status = mqtt_rec.wait_for(
            ota,
            lambda p: p.strip() not in (b"checking", b"downloading"),
            timeout=120.0,
            since=t0,
        ).strip()
        if status != b"pending-verify":
            break
        time.sleep(15)
    assert status == b"downgrade-blocked", (
        f"older image {older_ver} over {running}: state/ota={status!r}, want downgrade-blocked"
    )
    latest = mqtt_rec.latest(avail)
    assert latest is not None and latest.strip() == b"online", "bench went away on a refusal"
    assert _version(mqtt_rec.latest(fw) or b"{}") == running

    # 2. Same image, with the opt-in: installs (the ota_rollback.sh path).
    t0 = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/ota", '{"allow_downgrade":true}', qos=1)
    mqtt_rec.wait_for(ota, _is("downloading"), timeout=120.0, since=t0)
    mqtt_rec.wait_for(avail, _is("offline"), timeout=300.0, since=t0)
    went_off = time.time()
    mqtt_rec.wait_for(avail, _is("online"), timeout=240.0, since=went_off)
    after = _version(
        mqtt_rec.wait_for(fw, lambda p: _version(p) == older_ver, timeout=60.0, since=went_off)
    )
    print(f"rollback {running} -> {after} with allow_downgrade")
    assert after == older_ver
