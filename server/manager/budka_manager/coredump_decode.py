"""coredump_decode.py — decode an ESP32-S3 coredump and group it (no deps).

The decode side of the coredump collector (#214; the collector is
budka_manager/coredump.py, which receives the dump from the board and erases
it only after a decode + report). Written by fw (firmware/tools/
coredump_decode.py on fw/coredump-collect), copied here; keep the two in step.
This module:

  elf_for_sha(sha, elfs)  the ELF whose sha256 starts with the dump's sha
                          (diag/boot coredump_sha = 9 hex of the app ELF sha)
  decode(dump, elf)       runs `esp-coredump info_corefile -t raw`
                          (pip esp-coredump + xtensa-esp-elf-gdb) → Decoded
  parse_info(text)        that tool's stdout → crashed task, reason, frames
  fingerprint(decoded)    grouping key: task + first meaningful frames

Unit-tested in tests/hil_unit/test_coredump_decode.py (sample decode output,
the no-backtrace and tool-failure paths, the ELF match by sha).
"""

from __future__ import annotations

import hashlib
import os
import re
import subprocess
from collections.abc import Iterable
from dataclasses import dataclass, field
from pathlib import Path

SHA_RE = re.compile(r"[0-9a-f]{6,64}")
# "#3  0x42050004 in bq25798_poll (x=0x3fc0) at /src/main/bq25798.c:240"
_FRAME = re.compile(
    r"^#\d+\s+(?:(0x[0-9a-f]+) in )?([A-Za-z_][\w:~<>]*|\?\?)\s*\(.*?\)(?:\s+at\s+(\S+):(\d+))?\s*$",
    re.M,
)
# Frames that say nothing about the crash itself.
_NOISE = re.compile(r"^(panic_|esp_system_abort|abort$|__assert|vPortTaskWrapper|xt_unhandled)")


@dataclass
class Frame:
    fn: str
    file: str = ""  # path as the ELF records it
    line: int = 0
    addr: str = ""  # PC, "0x…"


@dataclass
class Decoded:
    """Only what may leave the decoder (#214 secrets rule): the crashed task,
    the exception reason and the frames. Never the tool's full output, which
    has registers and stack memory (a dump holds PSKs, passwords, keys)."""

    ok: bool
    reason: str = ""  # e.g. "LoadProhibitedCause", or why the decode failed
    task: str = ""
    frames: list[Frame] = field(default_factory=list)  # top first; [0] = the exception PC
    excvaddr: str = ""  # the address a Load/Store fault touched (0x0 = NULL)

    @property
    def functions(self) -> list[str]:
        return [f.fn for f in self.frames]


def elf_sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def elf_for_sha(sha: str, elfs: Iterable[Path]) -> Path | None:
    """The first ELF whose sha256 starts with `sha` (≥ 6 hex), else None.
    Match on the file's hash, not a version string: a board can carry the
    dump of a build it has since left by OTA."""
    if not SHA_RE.fullmatch(sha or ""):
        return None
    for p in elfs:
        if p.is_file() and elf_sha256(p).startswith(sha):
            return p
    return None


def _same_addr(a: str, b: str) -> bool:
    try:
        return int(a, 16) == int(b, 16)
    except ValueError:
        return False


def parse_info(text: str) -> Decoded:
    """`esp-coredump info_corefile` stdout → crashed task, reason, frames."""
    m = re.search(r"Crashed task handle: \S+, name: '([^']*)'", text)
    task = m.group(1) if m else ""
    m = re.search(r"^exccause\s+0x[0-9a-f]+\s+\(([^)]+)\)", text, re.M | re.I)
    reason = m.group(1).strip() if m else ""
    cur = text.split("CURRENT THREAD STACK", 1)
    body = (cur[1] if len(cur) > 1 else text).split("THREADS INFO", 1)[0]
    frames = [
        Frame(fn=fn, file=file or "", line=int(line) if line else 0, addr=addr or "")
        for addr, fn, file, line in _FRAME.findall(body)
    ]
    # The exception PC is always frame 0 (#214): an address is no secret, and a
    # smashed stack leaves gdb with `?? ()` or nothing — "pc 0x4201… 0x4201… <fn+30>".
    pc = re.search(r"^pc\s+(0x[0-9a-f]+)\s+\S+(?:\s+<([\w:~<>]+?)(?:\+\d+)?>)?", text, re.M | re.I)
    if pc and (
        not frames or (frames[0].fn == "??" and not _same_addr(frames[0].addr, pc.group(1)))
    ):
        frames.insert(0, Frame(fn=pc.group(2) or "??", addr=pc.group(1)))
    va = re.search(r"^excvaddr\s+(0x[0-9a-f]+)", text, re.M | re.I)
    return Decoded(
        ok=bool(frames), reason=reason, task=task, frames=frames, excvaddr=va.group(1) if va else ""
    )


def decode(dump: Path, elf: Path, timeout: float = 300, gdb: str = "") -> Decoded:
    cmd = ["esp-coredump", "info_corefile", "--core", str(dump), "-t", "raw"]
    if gdb:
        cmd += ["--gdb", gdb]
    # ROM code (an IDLE-task crash is often in it) has no symbols in the app
    # ELF; the chip's ROM ELF names it. The image ships it (#214).
    rom = os.environ.get("CB_COREDUMP_ROM_ELF", "")
    if rom and Path(rom).is_file():
        cmd += ["--rom-elf", rom]
    cmd.append(str(elf))
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        return Decoded(ok=False, reason=f"esp-coredump failed: {e}")
    if r.returncode != 0:
        return Decoded(ok=False, reason=f"esp-coredump rc {r.returncode}: {r.stderr[-300:]}")
    d = parse_info(r.stdout)
    if not d.ok:
        d.reason = d.reason or "no backtrace in the decode"
    return d


def fingerprint(d: Decoded, n: int = 3) -> list[str]:
    """Group by the crashed task and the first n meaningful frames."""
    top = [f for f in d.functions if not _NOISE.match(f)][:n]
    return ["coredump", d.task or "?", *top]


def summary(d: Decoded) -> str:
    """One line for the event title."""
    return f"{d.reason or 'crash'} in {d.task or '?'} — {' ← '.join(d.functions[:6])}"
