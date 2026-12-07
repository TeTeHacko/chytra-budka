"""#187: meta/cfg/<key> carries the knob's default ("def") and a cs/en
description ("dcs"/"den"); reset = the manager sends "def" back through the
normal cmd/cfg/<key>.

Format (fw comment in #187):
  - def: int/float → JSON number, bool → JSON true/false (the wire form stays
    "ON"/"OFF"), select → one of opt[], text → string
  - no def on wiring knobs ("w": true) — their default is the board preset
  - dcs/den: non-empty strings
"""

from __future__ import annotations

import json
import time

import pytest


def _metas(mqtt_rec, bench_id: str) -> dict[str, dict]:
    """Every retained meta/cfg/<key> the broker replays, parsed. Waits until
    the count stops growing (~250 retained topics)."""
    prefix = f"{bench_id}/meta/cfg/"
    seen, last, stable_since = {}, -1, time.time()
    deadline = time.time() + 30
    while time.time() < deadline:
        with mqtt_rec._lock:
            for t, payload, _ in mqtt_rec._messages:
                if t.startswith(prefix) and payload:
                    seen[t[len(prefix) :]] = payload
        if len(seen) != last:
            last, stable_since = len(seen), time.time()
        elif time.time() - stable_since > 3:
            break
        time.sleep(0.5)
    out = {}
    for k, raw in seen.items():
        try:
            out[k] = json.loads(raw)
        except json.JSONDecodeError as e:
            pytest.fail(f"meta/cfg/{k} is not JSON ({e}): {raw[:120]!r}")
    return out


def _wire(meta: dict) -> str:
    """def in the form state/cfg echoes and cmd/cfg takes."""
    d = meta["def"]
    if meta["t"] == "bool":
        return "ON" if d else "OFF"
    if meta["t"] == "float":
        return f"{float(d):.2f}"
    return str(d)


def test_every_meta_has_def_and_description(mqtt_rec, bench_id):
    metas = _metas(mqtt_rec, bench_id)
    assert len(metas) > 60, f"only {len(metas)} meta/cfg topics replayed"
    for key, m in metas.items():
        assert isinstance(m.get("dcs"), str) and m["dcs"], f"{key}: no dcs"
        assert isinstance(m.get("den"), str) and m["den"], f"{key}: no den"
        if m.get("w"):
            assert "def" not in m, f"{key}: wiring knob must not carry def"
            continue
        assert "def" in m, f"{key}: no def"
        d, t = m["def"], m["t"]
        if t == "bool":
            assert isinstance(d, bool), f"{key}: bool def {d!r}"
        elif t == "select":
            assert d in m["opt"], f"{key}: def {d!r} not in opt {m['opt']}"
        elif t in ("int", "float"):
            assert isinstance(d, (int, float)) and not isinstance(d, bool), f"{key}: {d!r}"
            assert m["min"] <= d <= m["max"], f"{key}: def {d} outside {m['min']}..{m['max']}"
        else:
            assert isinstance(d, str), f"{key}: text def {d!r}"


@pytest.mark.state_change
@pytest.mark.parametrize(
    "key,other",
    [
        ("ir_agc_thresh", "20"),
        ("vad_thr_dbfs", "-30.00"),
        ("sd_autoprune", "OFF"),
        ("power_profile", "eco"),
    ],
)
def test_reset_by_sending_def(mqtt_rec, bench_id, cfg, key, other):
    """What the manager's reset button does: write def back; the echo is def."""
    m = _metas(mqtt_rec, bench_id).get(key)
    if m is None:
        pytest.skip(f"{key} not published on this board")
    want = _wire(m)
    assert other != want, f"{key}: the test value equals the default"
    try:
        assert cfg(key, other) == other
        assert cfg(key, want) == want  # the reset: def, in its wire form
    finally:
        cfg(key, want)
