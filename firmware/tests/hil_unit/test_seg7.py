"""tools/seg7.py: digit → segments for the BS-A554RD on cb-ex05.

Standard 7-segment glyphs (a top, b top right, c bottom right, d bottom,
e bottom left, f top left, g middle)."""

from __future__ import annotations

import importlib.util
from pathlib import Path

import pytest

TOOL = Path(__file__).resolve().parents[3] / "tools" / "seg7.py"


def _seg7():
    spec = importlib.util.spec_from_file_location("seg7_under_test", TOOL)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


EXPECTED = {
    "0": "abcdef",
    "1": "bc",
    "2": "abdeg",
    "3": "abcdg",
    "4": "bcfg",
    "5": "acdfg",
    "6": "acdefg",
    "7": "abc",
    "8": "abcdefg",
    "9": "abcdfg",
    "A": "abcefg",
    "b": "cdefg",
    "C": "adef",
    "d": "bcdeg",
    "E": "adefg",
    "F": "aefg",
    "off": "",
}


@pytest.mark.parametrize("digit", list(EXPECTED))
def test_each_digit_lights_exactly_its_segments(digit):
    lit = {s for s, on in _seg7().segments(digit).items() if on}
    assert lit == set(EXPECTED[digit])


IDENTITY = {"a": 2, "b": 3, "c": 4, "d": 5, "e": 6, "f": 7, "g": 8}


def test_commands_follow_the_wiring():
    cmds = _seg7().commands("7", IDENTITY)
    assert [c["ch"] for c in cmds] == [2, 3, 4, 5, 6, 7, 8]
    assert [c["op"] for c in cmds] == ["on", "on", "on", "off", "off", "off", "off"]


def test_swapped_wiring_still_draws_the_right_glyph():
    """The owner wired the display by eye on a breadboard: segments don't
    sit on GP0..GP6 in order. Whatever the order, each digit must switch on
    exactly the rails of its segments."""
    s = _seg7()
    swapped = {"a": 5, "b": 8, "c": 2, "d": 7, "e": 3, "f": 6, "g": 4}
    for digit, lit in EXPECTED.items():
        on = {c["ch"] for c in s.commands(digit, swapped) if c["op"] == "on"}
        assert on == {swapped[x] for x in lit}, digit


def test_wiring_from_a_manifest():
    s = _seg7()
    seg7 = {"a": "x13", "b": "x10", "c": "x16", "d": "x11", "e": "x15", "f": "x12", "g": "x14"}
    cfg = {f"pin_x1{i}": f"power.{i + 2}" for i in range(7)}
    assert s.wiring(seg7, cfg) == {"a": 5, "b": 2, "c": 8, "d": 3, "e": 7, "f": 4, "g": 6}
    with pytest.raises(ValueError):
        s.wiring({**seg7, "g": "x13"}, cfg)  # two segments on one rail
    with pytest.raises(ValueError):
        s.wiring(seg7, {**cfg, "pin_x14": "none"})  # a segment on no rail
    with pytest.raises(ValueError):
        s.commands("8", {k: v for k, v in IDENTITY.items() if k != "g"})


def test_the_ex05_manifest_resolves():
    s = _seg7()
    w = s.board_wiring("cb-ex05")
    assert sorted(w) == list("abcdefg") and len(set(w.values())) == 7


def test_every_digit_distinct_and_not_a_digit_refused():
    s = _seg7()
    glyphs = [frozenset(k for k, v in s.segments(d).items() if v) for d in "0123456789"]
    assert len(set(glyphs)) == 10
    with pytest.raises(ValueError):
        s.segments("10")


def test_hex_in_either_case_and_sixteen_distinct_glyphs():
    s = _seg7()
    for ch in "abcdef":
        assert s.segments(ch) == s.segments(ch.upper()), ch
    glyphs = [frozenset(k for k, v in s.segments(d).items() if v) for d in s.HEX]
    assert len(set(glyphs)) == 16, "a hex glyph looks like another one"
    with pytest.raises(ValueError):
        s.segments("G")
