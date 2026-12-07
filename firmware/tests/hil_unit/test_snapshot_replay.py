"""A HIL run ends with the board's config as it found it (#204).

reset_board snapshots every state/cfg/* before the factory reset; the session
teardown replays the keys that differ (#125 order, one reboot for boot keys)
and fails on any key still differing. Replaces a hand-kept [restore] list that
missed 6 knobs on cb-ex04.
"""

from __future__ import annotations

import importlib.util
import inspect
import sys
from pathlib import Path

_HIL = Path(__file__).resolve().parents[1] / "hil"
sys.path.insert(0, str(_HIL))

import hil_board  # noqa: E402

SNAP = {
    "board": "rev4",
    "sd_enabled": "ON",
    "pin_d6": "i2c0_sda",
    "xp1_type": "tca9534",
    "vad_enabled": "OFF",
    "oled_rot": "180",
    "ota_enabled": "ON",
}


def test_nothing_changed_nothing_to_do():
    assert hil_board.snapshot_diff(SNAP, dict(SNAP)) == []
    assert hil_board.replay_plan(SNAP, dict(SNAP)) == ([], False)


def test_factory_defaults_are_replayed_in_push_order_with_one_reboot():
    after_reset = dict(
        SNAP, board="auto", sd_enabled="OFF", xp1_type="none", oled_rot="0", ota_enabled="OFF"
    )
    keys, reboot = hil_board.replay_plan(SNAP, after_reset)
    assert keys == ["board", "xp1_type", "sd_enabled", "oled_rot", "ota_enabled"]
    assert reboot is True


def test_runtime_keys_only_need_no_reboot():
    keys, reboot = hil_board.replay_plan(SNAP, dict(SNAP, vad_enabled="ON", oled_rot="0"))
    assert keys == ["oled_rot", "vad_enabled"]
    assert reboot is False


def test_a_missing_key_differs_a_new_one_does_not():
    current = {k: v for k, v in SNAP.items() if k != "vad_enabled"}
    current["new_knob"] = "1"
    assert hil_board.snapshot_diff(SNAP, current) == ["vad_enabled"]


def _conftest():
    spec = importlib.util.spec_from_file_location("hil_conftest_snap", _HIL / "conftest.py")
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_snapshot_is_taken_before_the_reset_and_checked_at_teardown():
    c = _conftest()
    src = inspect.getsource(c.reset_board)
    assert src.index("_read_cfg_all(") < src.index('/cmd/factory_reset", "1"')
    teardown = inspect.getsource(c.board_restored)
    assert "replay_snapshot(" in teardown and "snapshot_diff(" in teardown


def test_manifest_keys_are_the_target_not_the_snapshot():
    """#204 follow-up: a run whose manifest wires new hardware must not end
    with the board put back on the old wiring. On 2026-11-11 cb-ex05 went
    from 5 LEDs + a loopback to a 7-segment display (x15/x16 none → power.7/8);
    the replay put x15/x16 back to none."""
    snap = {"pin_x15": "none", "pin_x15_inv": "OFF", "vad_enabled": "OFF"}
    after_run = {"pin_x15": "power.7", "pin_x15_inv": "ON", "vad_enabled": "ON"}
    manifest = {"pin_x15": "power.7", "pin_x15_inv": "ON"}
    keys, reboot = hil_board.replay_plan(snap, after_run, manifest)
    assert keys == ["vad_enabled"] and reboot is False
    assert hil_board.snapshot_diff(snap, after_run, manifest) == ["vad_enabled"]
    # without a target, the old behaviour: everything back to the snapshot
    assert hil_board.snapshot_diff(snap, after_run) == ["pin_x15_inv", "pin_x15", "vad_enabled"]


def test_teardown_passes_the_manifest_as_target():
    c = _conftest()
    assert "wiring_keys(board.cfg)" in inspect.getsource(c.board_restored)
    assert "wiring_keys(hil_board.current().cfg)" in inspect.getsource(c.replay_snapshot)


def test_only_wiring_keys_are_the_target():
    """Run-only manifest keys go back to the owner's value (cb-ex04:
    ota_enabled ON, pir_enabled OFF), wiring keys stay at the manifest."""
    cfg = {
        "board": "rev4",
        "xp1_type": "tca9534",
        "sd_enabled": "ON",
        "pin_x15": "power.7",
        "pin_x15_inv": "ON",
        "pwr7_mode": "off",
        "ota_enabled": "OFF",
        "pir_enabled": "ON",
    }
    assert hil_board.wiring_keys(cfg) == {
        "board",
        "xp1_type",
        "sd_enabled",
        "pin_x15",
        "pin_x15_inv",
        "pwr7_mode",
    }
    snap = {"ota_enabled": "ON", "pir_enabled": "OFF", "pin_x15": "none"}
    after = {"ota_enabled": "OFF", "pir_enabled": "ON", "pin_x15": "power.7"}
    keys, _ = hil_board.replay_plan(snap, after, hil_board.wiring_keys(cfg))
    assert keys == ["ota_enabled", "pir_enabled"]
