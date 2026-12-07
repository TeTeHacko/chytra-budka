"""#179: cmd/selftest re-runs the selftest and re-publishes diag/selftest at
once, instead of waiting for the next scheduled run (it was 5 min)."""

from __future__ import annotations

import json
import time


def test_cmd_selftest_publishes_now(mqtt_rec, bench_id):
    sent = time.time()
    mqtt_rec._client.publish(f"{bench_id}/cmd/selftest", "1", qos=1, retain=False)
    raw = mqtt_rec.wait_for(f"{bench_id}/diag/selftest", timeout=20.0, since=sent)
    body = json.loads(raw)
    assert "summary" in body and body.get("mqtt") is True, body
