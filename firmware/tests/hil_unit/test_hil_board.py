"""Unit tests of the HIL harness's pure helpers (no board, no broker).

Run: firmware/tests/hil/.venv/bin/python -m pytest firmware/tests/hil_unit -q
(also part of `make test` in firmware/tests/native). Kept out of tests/hil so
the board fixtures there (which factory-reset the bench) never load."""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "hil"))

import hil_board

TOPIC = "cb-ex01/state/pins"
STALE = b'{"slots":[{"s":"d0","fn":"reed.1"}]}'
FRESH = b'{"slots":[{"s":"d0","fn":"mc_tx"}]}'


def test_stale_retained_copy_before_reboot_is_ignored():
    # #172: subscribed before the reboot; the retained replay lands at 10.0,
    # the reboot command goes out at 12.0, the board's own publish at 40.0.
    msgs = [(TOPIC, STALE, 10.0)]
    assert hil_board.newest_since(msgs, TOPIC, 12.0) is None
    msgs.append((TOPIC, FRESH, 40.0))
    assert hil_board.newest_since(msgs, TOPIC, 12.0) == FRESH


def test_newest_wins_and_other_topics_dont_count():
    msgs = [
        (TOPIC, STALE, 10.0),
        ("cb-ex01/state/power", b"x", 20.0),
        (TOPIC, b"first", 30.0),
        (TOPIC, FRESH, 31.0),
    ]
    assert hil_board.newest_since(msgs, TOPIC, 12.0) == FRESH
    assert hil_board.newest_since(msgs, "cb-ex01/state/nope", 0.0) is None


def test_message_exactly_at_t0_counts():
    assert hil_board.newest_since([(TOPIC, FRESH, 12.0)], TOPIC, 12.0) == FRESH
