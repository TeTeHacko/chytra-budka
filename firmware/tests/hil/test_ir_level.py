"""#186: the ir_level knob — IR fill intensity in % of the 8-bit LEDC duty.

Default 100 = the old fixed full power (nothing changes on upgrade). A capture
that fires IR uses the knob and says so in the EXIF UserComment ("ir_pct",
present only when IR fired). The duty mapping + clamp are native-tested
(firmware/tests/native/test_ir_level.c).
"""

from __future__ import annotations

import io
import json

import pytest
from PIL import Image
from test_exif import _parse_user_comment, _trigger_and_fetch


def _user_comment(jpeg: bytes) -> dict:
    sub = Image.open(io.BytesIO(jpeg)).getexif().get_ifd(0x8769)
    raw = sub[0x9286]
    if isinstance(raw, str):
        raw = raw.encode("latin-1")
    return _parse_user_comment(raw)


def test_default_is_full_power(mqtt_rec, bench_id):
    """After the autouse factory reset the knob sits at 100 % and its meta says so."""
    st = mqtt_rec.wait_for(f"{bench_id}/state/cfg/ir_level", lambda p: bool(p), timeout=20.0)
    assert st.decode() == "100"
    meta = json.loads(mqtt_rec.wait_for(f"{bench_id}/meta/cfg/ir_level", lambda p: bool(p),
                                        timeout=20.0))
    assert (meta["t"], meta["min"], meta["max"], meta["def"]) == ("int", 1, 100, 100), meta
    assert meta["g"] == "camera" and meta.get("u") == "%", meta


@pytest.mark.state_change
def test_capture_uses_the_level(mqtt_rec, http, bench_id, cfg):
    """Forced IR (ir_agc_thresh=0) at 40 %: the shot fired IR at 40 %."""
    try:
        assert cfg("ir_level", "40") == "40"
        assert cfg("ir_agc_thresh", "0") == "0"
        uc = _user_comment(_trigger_and_fetch(mqtt_rec, http, bench_id))
        assert uc.get("ir") == 1, f"IR did not fire with ir_agc_thresh=0: {uc}"
        assert uc.get("ir_pct") == 40, f"capture ignored ir_level: {uc}"

        # IR not fired → no ir_pct at all
        assert cfg("ir_agc_thresh", "99") == "99"
        uc = _user_comment(_trigger_and_fetch(mqtt_rec, http, bench_id))
        assert uc.get("ir") == 0 and "ir_pct" not in uc, uc
    finally:
        cfg("ir_level", "100")
        cfg("ir_agc_thresh", "8")
