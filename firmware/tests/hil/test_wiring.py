"""
test_wiring — the board really has what its manifest says (#131 §4).

Everything in boards/<id>.toml [attached] that the board can detect (SD,
camera, mic, the I²C sensors, the PIR count) must be detected. A dead SD card
or an unplugged PIR is one clear failure here; the tests that need it skip
with a pointer to this one instead of failing in ten confusing ways.
"""

from __future__ import annotations

import pytest

pytestmark = pytest.mark.sta_mode


def test_wiring_matches_board(board_detected, board):
    gaps, unchecked = board_detected
    if unchecked:
        print(f"{board.id}: not checkable from the board: {', '.join(unchecked)}")
    assert not gaps, (
        f"{board.id} ({board.path.name}, wired {board.wired}) lacks what it declares:\n"
        + "\n".join(f"  {n}: {why}" for n, why in gaps.items())
    )
