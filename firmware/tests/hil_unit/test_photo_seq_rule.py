"""No HIL test waits for "event/photo seq > the retained seq" (#206).

event/photo is retained and its seq is a per-boot RAM counter (mqtt.c), so a
retained seq from an earlier boot — or from before a deep-sleep wake — can be
higher than every photo of the current boot. test_timer_wake failed its first
try in every run tonight because of it. A new photo is one received after the
command (wait_for since=…), whatever its seq."""

from __future__ import annotations

import re
from pathlib import Path

HIL = Path(__file__).resolve().parents[1] / "hil"


def test_no_test_compares_photo_seq_with_a_retained_one() -> None:
    offenders = [
        p.name
        for p in sorted(HIL.glob("test_*.py"))
        if re.search(r"\bseq0\b|_seq\(p\)\s*>", p.read_text())
    ]
    assert offenders == [], offenders
