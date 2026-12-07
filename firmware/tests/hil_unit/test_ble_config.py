"""The BT controller must fit next to the mic's DMA on rev4 (#200).

With 3 connections / MAX_ACT 5 / SMP the controller's exchange memory is one
38 KB internal block; cb-ex05 often lacked it at ble_start, the closed
controller asserted (emi.c 331) and five such boots put the board in
crash-loop safe mode. Two meters (owner, 2026-11-10) without SMP fit: 5/5
boots clean. Keep the shared defaults at or under that."""

from __future__ import annotations

from pathlib import Path

DEFAULTS = Path(__file__).resolve().parents[2] / "sdkconfig.defaults.esp32s3"


def _cfg() -> dict[str, str]:
    out: dict[str, str] = {}
    for line in DEFAULTS.read_text().splitlines():
        line = line.strip()
        if line.startswith("CONFIG_") and "=" in line:
            k, v = line.split("=", 1)
            out[k] = v
    return out


def test_ble_sized_for_two_meters() -> None:
    c = _cfg()
    assert c.get("CONFIG_BT_NIMBLE_ENABLED") == "y"
    assert int(c["CONFIG_BT_NIMBLE_MAX_CONNECTIONS"]) <= 2
    assert int(c["CONFIG_BT_CTRL_BLE_MAX_ACT"]) <= 3
    assert int(c["CONFIG_BT_CTRL_BLE_ADV_REPORT_FLOW_CTRL_NUM"]) <= 50


def test_ble_without_smp() -> None:
    c = _cfg()
    assert c.get("CONFIG_BT_CTRL_BLE_SECURITY_ENABLE") == "n"
    assert c.get("CONFIG_BT_NIMBLE_SECURITY_ENABLE") == "n"
