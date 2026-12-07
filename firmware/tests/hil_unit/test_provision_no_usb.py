"""A board without USB (J1 only, CB_BENCH_MAC) can still be provisioned (#202).

reset_board factory-resets over MQTT, but provisioned_sta required the USB
port (only to read a display board's random AP password off the console). On
cb-ex04 that skip left the board stranded in its SoftAP after the reset.
"""

from __future__ import annotations

import importlib.util
from pathlib import Path

import pytest

_HIL = Path(__file__).resolve().parents[1] / "hil"


def _conftest():
    spec = importlib.util.spec_from_file_location("hil_conftest_under_test", _HIL / "conftest.py")
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class _Req:
    """A request whose bench_port fixture skips, as on a USB-less board."""

    def getfixturevalue(self, name):
        assert name == "bench_port"
        pytest.skip("bench port /dev/esp32-aabbccddee04 not present")


def test_no_port_means_compiled_default_password(monkeypatch):
    c = _conftest()
    monkeypatch.delenv("CB_AP_PASS", raising=False)
    assert c._optional_port(_Req()) is None
    assert c._resolve_ap_pass(None) == "chytrabudka"


def test_override_still_wins(monkeypatch):
    c = _conftest()
    monkeypatch.setenv("CB_AP_PASS", "x-override")
    assert c._resolve_ap_pass(None) == "x-override"


def test_provisioning_fixtures_do_not_require_the_port():
    import inspect

    c = _conftest()
    for name in ("provisioned_sta", "ap_pass"):
        fn = getattr(c, name)
        fn = getattr(fn, "__wrapped__", fn)
        assert "bench_port" not in inspect.signature(fn).parameters, name


def test_provision_problem_after_a_reset_fails_not_skips():
    """Before a reset a provisioning problem is a skip (nothing was wiped).
    After reset_board wiped the board it must fail on the spot — a skip there
    cascades through the run and strands the board in its SoftAP (#202)."""
    c = _conftest()
    c._reset_state["done"] = False
    with pytest.raises(pytest.skip.Exception):
        c._provision_skip("could not join bench AP")
    c._reset_state["done"] = True
    with pytest.raises(pytest.fail.Exception, match="stranded in its SoftAP"):
        c._provision_skip("could not join bench AP")


def test_reset_board_marks_the_reset():
    import inspect

    src = inspect.getsource(_conftest().reset_board)
    assert '_reset_state["done"] = True' in src
