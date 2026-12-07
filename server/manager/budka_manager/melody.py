"""Melodies as the board plays them: "Hz:ms,Hz:ms,…" (#215).

The board's melody_parse() reads up to 40 notes, 0..12000 Hz, 10..5000 ms
(a pause is 0 Hz); authz.py caps a tune at 30 s. `rtttl_to_notes` converts a
pasted RTTTL ringtone ("name:d=4,o=5,b=140:8e6,8d6,f#,…") into that format,
clamped to the same limits, and says when it had to cut.
"""

from __future__ import annotations

import re
from dataclasses import dataclass

MAX_NOTES = 40
MAX_HZ = 12000
NOTE_MS = (10, 5000)
MAX_TUNE_MS = 30_000

# semitone above C within the octave; "h" is the German b
_SEMI = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11, "h": 11}
_NOTE = re.compile(r"^(\d+)?([a-gh]#?|p)(\.?)(\d)?(\.?)$")
NOTES_RE = re.compile(r"^\d{1,5}:\d{1,4}(,\d{1,5}:\d{1,4}){0,39}$")


class RtttlError(ValueError):
    pass


@dataclass
class Converted:
    name: str
    notes: str  # "Hz:ms,Hz:ms,…"
    count: int  # notes in the result
    cut: bool  # more than the board takes: the end was left off


def _freq(semi: int, octave: int) -> int:
    # A4 = 440 Hz = semitone 9 of octave 4
    return round(440.0 * 2 ** (((octave - 4) * 12 + semi - 9) / 12))


def rtttl_to_notes(text: str) -> Converted:
    parts = text.strip().split(":")
    if len(parts) != 3:
        raise RtttlError("RTTTL is name:defaults:notes")
    name, defaults, body = (p.strip() for p in parts)
    d, o, b = 4, 6, 63  # the RTTTL defaults
    for item in filter(None, (x.strip() for x in defaults.split(","))):
        key, _, val = item.partition("=")
        if not val.strip().isdigit():
            raise RtttlError(f"bad default {item!r}")
        v = int(val)
        if key.strip().lower() == "d":
            d = v
        elif key.strip().lower() == "o":
            o = v
        elif key.strip().lower() == "b":
            b = v
    if d not in (1, 2, 4, 8, 16, 32) or not 1 <= b <= 900 or not 0 <= o <= 9:
        raise RtttlError("duration, octave or tempo out of range")
    whole_ms = 240_000 / b  # a whole note = four beats
    out: list[tuple[int, int]] = []
    for tok in (x.strip().lower() for x in body.split(",")):
        if not tok:
            continue
        m = _NOTE.match(tok)
        if not m:
            raise RtttlError(f"bad note {tok!r}")
        dur_s, note, dot1, oct_s, dot2 = m.groups()
        dur = int(dur_s) if dur_s else d
        if dur not in (1, 2, 4, 8, 16, 32):
            raise RtttlError(f"bad duration in {tok!r}")
        ms = whole_ms / dur * (1.5 if dot1 or dot2 else 1)
        if note == "p":
            hz = 0
        else:
            semi = _SEMI[note[0]] + (1 if note.endswith("#") else 0)
            hz = _freq(semi, int(oct_s) if oct_s else o)
        out.append((min(hz, MAX_HZ), min(max(round(ms), NOTE_MS[0]), NOTE_MS[1])))
    if not out:
        raise RtttlError("no notes")
    cut = len(out) > MAX_NOTES
    out = out[:MAX_NOTES]
    total = 0
    kept: list[tuple[int, int]] = []
    for hz, ms in out:
        if total + ms > MAX_TUNE_MS:
            cut = True
            break
        total += ms
        kept.append((hz, ms))
    return Converted(
        name=name[:40], notes=",".join(f"{h}:{m}" for h, m in kept), count=len(kept), cut=cut
    )


def valid_notes(notes: str) -> bool:
    """Same limits as the board and authz.py: ≤ 40 notes, 0..12000 Hz,
    10..5000 ms each, ≤ 30 s in all."""
    s = notes.replace(" ", "")
    if not NOTES_RE.match(s):
        return False
    total = 0
    for n in s.split(","):
        hz, ms = (int(x) for x in n.split(":"))
        if hz > MAX_HZ or not NOTE_MS[0] <= ms <= NOTE_MS[1]:
            return False
        total += ms
    return total <= MAX_TUNE_MS
