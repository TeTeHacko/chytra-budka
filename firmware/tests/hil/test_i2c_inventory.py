"""#176: retained diag/i2c lists the I²C chips, and cmd/i2c_rescan re-sends it.

Every address on the manifest's bus0 must be in "ack" (identified and up),
with a chip entry marked ok. The schema is i2c_inventory_core.h.
"""

from __future__ import annotations

import json
import re
import time

import pytest


def _manifest_bus0(board) -> set[str]:
    bus = board.attached.get("i2c0")
    if not isinstance(bus, dict):
        return set()
    # only chips alive on the board's power source (the manifest's unpowered())
    return {f"{int(str(a), 0):02X}" for a, name in bus.items() if board.has(str(name))}


def test_diag_i2c_lists_the_manifest_chips(mqtt_rec, bench_id, board):
    want = _manifest_bus0(board)
    if not want:
        pytest.skip("no bus0 devices in this board's manifest")
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/i2c_rescan", "1", qos=1, retain=False)
    raw = mqtt_rec.wait_for(f"{bench_id}/diag/i2c", timeout=30.0, since=sent)
    d = json.loads(raw)
    b0 = d["bus0"]
    assert b0 and isinstance(b0["sda"], int) and b0["sda"] >= 0, d
    ack = set(b0["ack"])
    assert want <= ack, f"manifest bus0 {sorted(want)} not all acking: {sorted(ack)}"
    ok = {c["a"] for c in b0["chips"] if c["ok"]}
    assert want <= ok, f"chips not marked ok: {sorted(want - ok)}"
    assert all(re.fullmatch(r"[0-9A-F]{2}", a) for a in ack), ack
    assert d["bus1"] is None or isinstance(d["bus1"]["chips"], list), d
