"""
hil_board — per-board wiring manifest for the HIL suite (#131).

A manifest lives in boards/<board-id>.toml and has two parts:

  [cfg]       config the harness pushes after the factory reset (pin map,
              expanders, sd_enabled, …). Values are written the way the board
              echoes them on state/cfg/<key> ("pir.2", "ON", "3").
  [attached]  what is physically wired — the facts tests may rely on.
              Plain flags (sd = true), counts (pir = 2), I²C buses
              (i2c0 = { 0x44 = "sht41" }), and outputs that move water or
              power as tables: pump1 = { slot = "d2", dry = true }.

Tests declare what they need with @pytest.mark.needs("sd", "camera", pir=2);
conftest skips them at collection when the manifest lacks it, and lists them
under "not covered on <board>" in the summary.

CB_HIL_BOARD picks the manifest (default cb-ex01, the bench). The module has
no pytest dependency so a test can import it at module level (skipif, slot
lookups) before any fixture runs.
"""

from __future__ import annotations

import json
import os
import re
import tomllib
from collections.abc import Iterable
from dataclasses import dataclass, field
from functools import cache
from pathlib import Path

BOARDS_DIR = Path(__file__).resolve().parent / "boards"
DEFAULT_BOARD = "cb-ex01"

# Outputs that move water or power. HIL drives one only when the manifest says
# it is dry (nothing real on it) — the person who wired it says so, not the
# test (#131 §6, review point 3).
_DRY_ONLY = re.compile(r"^(pump|rail|supply)\d+$")


# What a rev4 does NOT have when it runs from XIAO USB alone (hw-3e, #57):
# D4 keeps USB 5 V off the board's +5V, so the BQ25798, the boost and every
# 5 V load are dead; the 3V3 parts live. [attached] power = "xiao-usb".
_DEAD_ON_XIAO_USB = {"bq25798", "buzzer", "ir_led", "radio"}


@dataclass(frozen=True)
class Board:
    id: str
    mac: str
    profile: str
    wired: str
    cfg: dict[str, str] = field(default_factory=dict)
    attached: dict = field(default_factory=dict)
    # [restore]: what the run's teardown puts back after the factory resets
    # (#181) — cfg keys, BLE allowlist entries, the operator's GlitchTip DSN.
    restore: dict = field(default_factory=dict)
    path: Path | None = None

    # ── what is attached ──────────────────────────────────────────────────

    def unpowered(self) -> set[str]:
        """Attached parts that are dead on this board's power source."""
        return _DEAD_ON_XIAO_USB if self.attached.get("power") == "xiao-usb" else set()

    def i2c_devices(self) -> set[str]:
        out: set[str] = set()
        for k, v in self.attached.items():
            if re.fullmatch(r"i2c\d+", k) and isinstance(v, dict):
                out.update(str(d) for d in v.values())
        return out - self.unpowered()

    def has(self, name: str) -> bool:
        """A truthy [attached] entry, or a device on one of the I²C buses —
        and alive on the board's power source."""
        if name in self.unpowered():
            return False
        v = self.attached.get(name)
        if isinstance(v, dict):
            return True
        if v:
            return True
        return name in self.i2c_devices()

    def count(self, name: str) -> int:
        v = self.attached.get(name, 0)
        if isinstance(v, bool):
            return int(v)
        return v if isinstance(v, int) else 0

    def dry_slot(self, name: str) -> str | None:
        """Slot of a dry output (pump1, rail1, supply1, soil1…), else None.
        soil/level inputs only need a slot; pump/rail/supply need dry = true."""
        v = self.attached.get(name)
        if not isinstance(v, dict) or not v.get("slot"):
            return None
        if _DRY_ONLY.match(name) and v.get("dry") is not True:
            return None
        return str(v["slot"])

    def unmet(self, names: tuple[str, ...], counts: dict[str, int]) -> str | None:
        """Why a test with needs(*names, **counts) can't run here, or None."""
        for n in names:
            v = self.attached.get(n)
            if _DRY_ONLY.match(n):
                if not isinstance(v, dict):
                    return f"needs {n} — not wired on {self.id}"
                if v.get("dry") is not True:
                    return f"{n} on {self.id} is not marked dry — HIL does not drive it"
                continue
            if n in self.unpowered():
                return f"needs {n} — unpowered on {self.id} (power = xiao-usb)"
            if not self.has(n):
                return f"needs {n} — not wired on {self.id}"
        for n, want in counts.items():
            have = self.count(n)
            if have < want:
                return f"needs {n}>={want} — {self.id} has {have}"
        return None


def _as_echo(v) -> str:
    """TOML value → the string the board echoes on state/cfg/<key>."""
    if isinstance(v, bool):
        return "ON" if v else "OFF"
    return str(v)


def load(board_id: str, path: Path | None = None) -> Board:
    path = path or BOARDS_DIR / f"{board_id}.toml"
    if not path.exists():
        have = ", ".join(sorted(p.stem for p in BOARDS_DIR.glob("*.toml"))) or "none"
        raise FileNotFoundError(f"no HIL manifest {path} (have: {have})")
    with path.open("rb") as f:
        raw = tomllib.load(f)
    bid = raw.get("board", "")
    if bid != board_id or not bid:
        raise ValueError(f"{path.name}: board = {bid!r}, expected {board_id!r}")
    for k in ("mac", "profile", "wired"):
        if not raw.get(k):
            raise ValueError(f"{path.name}: top-level {k!r} missing")
    return Board(
        id=bid,
        mac=str(raw["mac"]).lower(),
        profile=str(raw["profile"]),
        wired=str(raw["wired"]),
        cfg={k: _as_echo(v) for k, v in raw.get("cfg", {}).items()},
        attached=dict(raw.get("attached", {})),
        restore=dict(raw.get("restore", {})),
        path=path,
    )


def load_path(path: Path) -> Board:
    """A manifest outside boards/ (CB_HIL_MANIFEST) — for trying a wiring
    change, or a deliberately wrong one, without editing the real file."""
    with path.open("rb") as f:
        bid = tomllib.load(f).get("board", "")
    return load(bid, path)


@cache
def current() -> Board:
    """The board this run targets: CB_HIL_MANIFEST (a file), else
    boards/$CB_HIL_BOARD.toml (default the bench)."""
    if os.environ.get("CB_HIL_MANIFEST"):
        b = load_path(Path(os.environ["CB_HIL_MANIFEST"]))
    else:
        b = load(os.environ.get("CB_HIL_BOARD", DEFAULT_BOARD))
    if b.wired == "draft":
        raise ValueError(
            f'{b.path.name} is a draft (wired = "draft"): copy it to boards/cb-<id>.toml '
            "with the board's id, MAC and the date it was checked"
        )
    return b


# ── pushing [cfg] ─────────────────────────────────────────────────────────


def push_rank(key: str) -> int:
    """Apply order agreed on #125: board → xpK_* → sd_enabled → _inv → pin_<slot>
    → _pwr → everything else. Each step validates against what came before."""
    if key == "board":
        return 0
    if re.match(r"^xp\d+_", key):
        return 1
    if key == "sd_enabled":
        return 2
    if key.startswith("pin_") and key.endswith("_inv"):
        return 3
    if key.startswith("pin_") and key.endswith("_pwr"):
        return 5
    if key.startswith("pin_"):
        return 4
    return 6


def needs_reboot(key: str) -> bool:
    """Keys that only take effect at the next boot (the pin map is a boot
    snapshot, state/pins)."""
    return push_rank(key) <= 5


def push_order(cfg: dict[str, str]) -> list[str]:
    return sorted(cfg, key=lambda k: (push_rank(k), k))


# ── the pre-run snapshot (#204) ────────────────────────────────────────────


def wiring_keys(cfg: dict[str, str]) -> set[str]:
    """The manifest keys that describe the wiring: board, xpK_*, sd_enabled,
    pin_<slot>[_inv|_pwr] (needs_reboot) and the rail modes pwrN_mode. After
    a run these stay at the manifest (#204: new hardware, new wiring). The
    rest of [cfg] only sets the board up for the run — ota_enabled OFF,
    pir_enabled for the PIR test — and goes back to its snapshot value like
    any other knob (cb-ex04: the owner has OTA on and the PIR off)."""
    return {k for k in cfg if needs_reboot(k) or re.match(r"^pwr\d+_mode$", k)}


def snapshot_diff(
    snapshot: dict[str, str], current: dict[str, str], target: Iterable[str] = ()
) -> list[str]:
    """Keys whose value now differs from the snapshot, in push order. A key
    the board no longer reports counts as differing; a key it reports that the
    snapshot lacks (a new firmware knob) doesn't. Keys in `target` (the
    manifest's wiring_keys) are left out: the manifest is where those belong,
    not the pre-run state — on 2026-11-11 the replay put cb-ex05 back on its
    old LED wiring right after a run that wired its new 7-segment display."""
    skip = set(target)
    return push_order({k: v for k, v in snapshot.items() if k not in skip and current.get(k) != v})


def replay_plan(
    snapshot: dict[str, str], current: dict[str, str], target: Iterable[str] = ()
) -> tuple[list[str], bool]:
    """(keys to push back, in push order; whether a reboot must follow)."""
    keys = snapshot_diff(snapshot, current, target)
    return keys, any(needs_reboot(k) for k in keys)


# ── state/pins against the manifest ────────────────────────────────────────


def newest_since(messages, topic: str, t0: float) -> bytes | None:
    """The newest payload on `topic` received at/after `t0`, else None.

    messages = (topic, payload, receive_time) as _MqttRecorder keeps them. A
    caller that subscribes BEFORE triggering the board (the wiring reboot)
    gets the broker's retained copy at subscribe time, before t0, so it can
    never be mistaken for the board's fresh publish (#172: the stale default
    map failed the v0.19.9 ota_upload gate)."""
    hits = [p for t, p, ts in messages if t == topic and ts >= t0]
    return hits[-1] if hits else None


def pins_diff(board: Board, state_pins: bytes | str) -> list[str]:
    """Readable mismatches between the manifest and a state/pins snapshot.
    Every mapped slot must be in the manifest; every pin_* in the manifest must
    match (fn, inv, pwr) and resolve ok."""
    doc = json.loads(state_pins)
    slots = {s["s"]: s for s in doc.get("slots", [])}
    want_fn = {
        k[4:]: v
        for k, v in board.cfg.items()
        if k.startswith("pin_") and not k.endswith(("_inv", "_pwr"))
    }
    out: list[str] = []
    for slot, fn in sorted(want_fn.items()):
        s = slots.get(slot)
        if s is None:
            if fn != "none":
                out.append(
                    f"{slot}: manifest {fn}, board none (unmapped, refused, or SD/expander off)"
                )
            continue
        if s.get("fn") != fn:
            out.append(f"{slot}: manifest {fn}, board {s.get('fn')} (ok={s.get('ok')})")
        elif not s.get("ok", False):
            out.append(f"{slot}: {fn} mapped but not ok (warn bits 0x{s.get('w', 0):x})")
        inv = board.cfg.get(f"pin_{slot}_inv")
        if inv is not None and bool(s.get("inv")) != (inv == "ON"):
            out.append(f"{slot}: manifest inv={inv}, board inv={s.get('inv')}")
        pwr = board.cfg.get(f"pin_{slot}_pwr")
        if pwr is not None and int(s.get("pwr", 0)) != int(pwr):
            out.append(f"{slot}: manifest pwr={pwr}, board pwr={s.get('pwr')}")
    for slot, s in sorted(slots.items()):
        if slot not in want_fn and s.get("fn", "none") != "none":
            out.append(f"{slot}: board maps {s['fn']}, manifest says nothing — add pin_{slot}")
    for xp in doc.get("xp", []):
        if isinstance(xp, dict) and xp.get("st") not in (None, "ok"):
            out.append(f"expander {xp.get('k', '?')}: st={xp.get('st')}")
    return out


# ── reality check: declared vs detected (#131 phase 2) ─────────────────────

# [attached] name → the selftest key the board sets when it really sees it,
# plus what to look at when it doesn't. Names not here (button, buzzer,
# capture_led, mc_tx, ssd1306, dry outputs) the board can't tell apart from
# an empty pad; they are reported as "not checkable", never as a failure.
DETECT: dict[str, tuple[str, str]] = {
    "sd": ("sd", "card not mounted — reseat or replace it"),
    "camera": ("camera", "camera did not init — check the ribbon"),
    "mic": ("mic", "mic not running"),
    "sht41": ("sht41", "no SHT41 on its bus — wiring / address"),
    "ina226": ("ina226", "no INA226 on its bus — wiring / address"),
    "bmp388": ("bmp388", "no BMP388 on its bus — wiring / address"),
    "max17048": ("battery", "no MAX17048 fuel gauge — wiring / address"),
    "reed": ("reed", "reed input not armed"),
    # rev4 / garden selftest rows (REV4_PORT.md §0)
    "sht40": ("sht40_in", "no inside SHT40 at 0x46"),
    "spl07": ("spl07", "Tokmas SPL07 at 0x76 not ready — JP6/JP7, part marking"),
    "bq25798": ("charger", "BQ25798 not answering — J1 power, 0x6b"),
}


def detection_gaps(
    board: Board, selftest: dict, pir_present: int | None
) -> tuple[dict[str, str], list[str]]:
    """({name: why} declared but not detected, [names not checkable]).

    pir_present = PIRs that /debug/pir reports present (None when the build
    has no /debug/pir: then selftest's "pir" only proves at least one)."""
    gaps: dict[str, str] = {}
    unchecked: list[str] = []
    skip = {"power"} | board.unpowered()
    names = [
        k
        for k, v in board.attached.items()
        if v and k not in skip and not re.fullmatch(r"i2c\d+", k)
    ]
    names += sorted(board.i2c_devices())
    for n in names:
        if n == "pir":
            want = board.count("pir")
            if pir_present is None:
                have = 1 if selftest.get("pir") else 0
                if have < min(want, 1):
                    gaps[n] = f"declared {want}, selftest sees none — check wiring / supply"
            elif pir_present < want:
                gaps[n] = (
                    f"declared {want}, {pir_present} present on /debug/pir — "
                    "check the missing sensor's wiring / supply"
                )
        elif n in DETECT:
            key, hint = DETECT[n]
            if not selftest.get(key):
                gaps[n] = f"declared but selftest {key}=false — {hint}"
        else:
            unchecked.append(n)
    return gaps, unchecked


def blocking_gap(
    gaps: dict[str, str],
    names: tuple[str, ...],
    counts: dict[str, int],
    detected: dict[str, int],
) -> str | None:
    """The first gap a test with needs(*names, **counts) depends on. A count
    gap blocks only when fewer are detected than this test needs."""
    for n in names:
        if n in gaps:
            return n
    for n, want in counts.items():
        if n in gaps and detected.get(n, 0) < want:
            return n
    return None


# ── a board's supply, switched by a relay rail of another board (#213) ────
# The controller's manifest names the boards its relay rails switch:
#   [attached] supply = { "cb-ex04" = 2 }   # power.2 switches ex04's J1
# Relay rails are mode `on` with pin_<slot>_inv = ON (rail on = pin LOW =
# coil off = NC closed = target ON); `cycle` cuts the target for off_s.
# A hub port switch (tools/uhub.sh) does NOT cut VBUS (pm, 2026-11-11).


def relay_rails(board: Board) -> set[int]:
    """Rails of `board` that switch another board's supply: generic rail
    tests must leave them alone (cycling one powers a board off)."""
    sup = board.attached.get("supply", {})
    return {int(ch) for ch in sup.values()} if isinstance(sup, dict) else set()


def supply_switch(board_id: str, boards_dir: Path | None = None) -> tuple[str, int] | None:
    """(controller id, rail) whose relay switches board_id's supply, or None.
    More than one is a manifest error."""
    found = []
    for p in sorted((boards_dir or BOARDS_DIR).glob("cb-*.toml")):
        with p.open("rb") as f:
            raw = tomllib.load(f)
        sup = raw.get("attached", {}).get("supply", {})
        if isinstance(sup, dict) and board_id in sup:
            found.append((str(raw.get("board", p.stem)), int(sup[board_id])))
    if len(found) > 1:
        raise ValueError(f"{board_id}: supply switched by more than one rail: {found}")
    return found[0] if found else None
