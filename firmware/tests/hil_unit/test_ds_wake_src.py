"""The hibernate wake names its real source (#220).

Every EXT0/EXT1/GPIO wake used to read "pir", so a floating button line on the
bench read as a PIR wake with the PIR off. The classification is native-tested
(tests/native/test_cb_ds_wake.c); this guards the glue in cb_ds.c: the armed
masks live in RTC memory, are written before the sleep, and the wake goes
through ds_wake_classify with the EXT1 status."""

from __future__ import annotations

import re
from pathlib import Path

CB_DS_C = Path(__file__).resolve().parents[2] / "main" / "cb_ds.c"


def test_armed_masks_are_in_rtc_memory() -> None:
    src = CB_DS_C.read_text()
    assert re.search(r"static\s+RTC_NOINIT_ATTR\s+ds_wake_masks_t\s+s_ds_armed\s*;", src)


def test_wake_is_classified_from_the_ext1_status() -> None:
    src = CB_DS_C.read_text()
    assert "esp_sleep_get_ext1_wakeup_status()" in src
    assert re.search(r"ds_wake_classify\([^;]*s_ext1_status[^;]*&s_ds_armed\)", src)
    # no shortcut from "some pin woke us" straight to the PIR label
    assert not re.search(r"causes\s*&\s*\w+_bits\)\s*\n?\s*s_wake_reason\s*=\s*DS_WAKE_PIR", src)


def test_masks_are_written_before_the_sleep() -> None:
    src = CB_DS_C.read_text()
    body = src[src.index("static void ds_enter_deep_sleep(void)") :]
    assert body.index("s_ds_armed = ") < body.index("esp_deep_sleep_start();")
