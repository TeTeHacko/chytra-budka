"""The low-battery cut-off state survives the hibernate it causes (#183).

In plain RAM it restarted "not low" on every timer wake, so a cell between
the cut and the release let go at once. The decision itself is native-tested
(tests/native/test_lowbat.c); this guards the storage class."""

from __future__ import annotations

import re
from pathlib import Path

BATTERY_C = Path(__file__).resolve().parents[2] / "main" / "battery.c"


def test_cutoff_state_is_in_rtc_memory() -> None:
    src = BATTERY_C.read_text()
    assert re.search(r"static\s+RTC_DATA_ATTR\s+lb_state_t\s+s_lb_state\s*;", src)
    assert "static bool s_low" not in src


MAIN_CPP = BATTERY_C.parent / "main.cpp"


def test_cutoff_wake_decides_before_camera_and_wifi() -> None:
    """#183 gap 3: the early re-sleep runs once the BQ is up (board_init) and
    before the expensive part of the boot."""
    src = MAIN_CPP.read_text()
    early = src.index("    ds_cutoff_resleep_if_due();")
    assert src.index("    board_init();") < early
    assert early < src.index("wifi_mgr_init(")
