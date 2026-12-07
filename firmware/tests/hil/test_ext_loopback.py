"""
test_ext_loopback — two expander pins tied together through ~1 kΩ, walked in
both directions (cb-ex05's J10 GP5/GP6 = x15/x16, 2026-11-10).

[attached] loopback = { a = "x15", b = "x16", rail = 7 }. For each direction
the test maps the driving slot to power.<rail> (mode off, no inv) and the
other to reed.4, a plain input kind: the TCA9534 config register keeps it an
input, and with reed_enabled OFF the reed module never arms it. ("none" would
leave the pin an input too, but an unmapped slot is not available to the pin
layer, so /debug/pins can't read it.) No pull-up is involved: the TCA9534 has
none, and a PCF8574's weak quasi-high input loses to the 1 kΩ link.
One reboot per direction (the pin map is a boot snapshot). The walk is off →
0, on → 1, off → 0 on BOTH pins, read from the input register through
/debug/pins. The test puts the two slots and the rail mode back as it found
them, with one more reboot.
"""

from __future__ import annotations

import json
import re
import time

import hil_board
import pytest

REBOOT_WINDOW = 120.0


def _loop() -> dict | None:
    v = hil_board.current().attached.get("loopback")
    return v if isinstance(v, dict) and v.get("a") and v.get("b") else None


def _level(http, slot: str) -> int:
    r = http.get("/debug/pins", timeout=10.0)
    assert r.status_code == 200, f"/debug/pins → {r.status_code}"
    m = re.search(rf"^{re.escape(slot)} lvl=(-?\d+)$", r.text, re.M)
    assert m, f"{slot} missing in /debug/pins:\n{r.text}"
    return int(m.group(1))


def _wait_both(http, a: str, b: str, want: int, timeout: float = 5.0) -> tuple[int, int]:
    end = time.time() + timeout
    got = (_level(http, a), _level(http, b))
    while got != (want, want) and time.time() < end:
        time.sleep(0.3)
        got = (_level(http, a), _level(http, b))
    return got


def _reboot(mqtt_rec, bench_id: str) -> None:
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/reboot", "1", qos=1)
    mqtt_rec.wait_for(
        f"{bench_id}/state/availability",
        lambda p: p == b"online",
        timeout=REBOOT_WINDOW,
        since=sent + 1,
    )
    time.sleep(8)  # HTTPS + the retained state after connect


def _power(mqtt_rec, bench_id: str, ch: int, op: str) -> None:
    mqtt_rec._client.publish(f"{bench_id}/cmd/power", json.dumps({"ch": ch, "op": op}), qos=1)


def test_loopback_both_directions(board_wired, http, mqtt_rec, bench_id, cfg):
    loop = _loop()
    if loop is None:
        pytest.skip("no [attached] loopback on this board")
    a, b, ch = str(loop["a"]), str(loop["b"]), int(loop.get("rail", 7))
    keys = (f"pin_{a}", f"pin_{b}", f"pwr{ch}_mode")
    pre = {k: (mqtt_rec.latest(f"{bench_id}/state/cfg/{k}") or b"").decode() for k in keys}
    try:
        for out, inp in ((a, b), (b, a)):
            # clear both first: swapping roles in place would briefly map one
            # function twice, which the setter refuses
            assert cfg(f"pin_{out}", "none") == "none"
            assert cfg(f"pin_{inp}", "none") == "none"
            assert cfg(f"pin_{inp}", "reed.4") == "reed.4"
            assert cfg(f"pin_{out}", f"power.{ch}") == f"power.{ch}"
            assert cfg(f"pwr{ch}_mode", "off") == "off"
            _reboot(mqtt_rec, bench_id)
            assert _wait_both(http, out, inp, 0) == (0, 0), (
                f"{out}→{inp}: not low with power.{ch} off"
            )
            _power(mqtt_rec, bench_id, ch, "on")
            assert _wait_both(http, out, inp, 1) == (1, 1), (
                f"{out}→{inp}: power.{ch} on, but (out, in) != (1, 1) — the driver, the pin "
                "or the 1 kΩ link"
            )
            _power(mqtt_rec, bench_id, ch, "off")
            assert _wait_both(http, out, inp, 0) == (0, 0), f"{out}→{inp}: stays high after off"
    finally:
        _power(mqtt_rec, bench_id, ch, "off")
        for k, v in pre.items():
            if v:
                cfg(k, v)
        _reboot(mqtt_rec, bench_id)


def _xp_park(mqtt_rec, bench_id: str, since: float) -> int:
    doc = json.loads(
        mqtt_rec.wait_for(f"{bench_id}/state/pins", lambda p: True, timeout=30.0, since=since)
    )
    xp = [x for x in doc.get("xp", []) if x.get("type") == "tca9534" and x.get("st") == "ok"]
    assert xp, f"no working tca9534 in state/pins: {doc.get('xp')}"
    return int(xp[0].get("park", 0))  # firmware before #226: no key → 0 → the test fails


@pytest.mark.needs("tca9534")
def test_unmapped_tca_pin_parked_low(board_wired, http, mqtt_rec, bench_id, cfg):
    """#226: a TCA9534 pin nothing is mapped on is driven LOW (an output),
    not left floating — the chip has no pull-ups. Frees the manifest's last
    expander power.N slot, reboots, then state/pins `park` has its bit and
    /debug/pins reads it 0 from the input register. Puts it back (reboot)."""
    cur = hil_board.current().cfg
    slots = sorted(
        k[4:]
        for k, v in cur.items()
        if re.fullmatch(r"pin_x1[0-6]", k) and str(v).startswith("power.")
    )
    if not slots:
        pytest.skip("no expander power.N slot in the manifest to free")
    slot = slots[-1]
    bit = 1 << (int(slot[2]))
    key = f"pin_{slot}"
    prev = (mqtt_rec.latest(f"{bench_id}/state/cfg/{key}") or b"").decode() or str(cur[key])
    try:
        assert cfg(key, "none") == "none"
        t0 = time.time()
        _reboot(mqtt_rec, bench_id)
        park = _xp_park(mqtt_rec, bench_id, t0)
        assert park & bit, f"{slot} unmapped but not parked: park=0x{park:02X}"
        assert _level(http, slot) == 0, f"{slot} parked but reads high"
    finally:
        cfg(key, prev)
        _reboot(mqtt_rec, bench_id)
