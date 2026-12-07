"""mDNS (#152) stays opt-in and out of internal RAM.

Internal RAM is the tightest resource with BLE on (#200): the mdns task and
its allocations must live in PSRAM, and the responder only runs when the
mdns_enabled knob is on (default off)."""

from __future__ import annotations

import re
from pathlib import Path

FW = Path(__file__).resolve().parents[2]


def test_mdns_in_psram_sta_only_no_cli() -> None:
    lines = {ln.strip() for ln in (FW / "sdkconfig.defaults").read_text().splitlines()}
    for want in (
        "CONFIG_MDNS_TASK_CREATE_FROM_SPIRAM=y",
        "CONFIG_MDNS_MEMORY_ALLOC_SPIRAM=y",
        "CONFIG_MDNS_ENABLE_CONSOLE_CLI=n",
        "CONFIG_MDNS_PREDEF_NETIF_AP=n",
    ):
        assert want in lines, want


def test_mdns_knob_defaults_off() -> None:
    src = (FW / "main" / "app_config.c").read_text()
    m = re.search(r'\{ "mdns_enabled", T_BOOL,[^}]*\.def = \{ \.b = (\w+) \} \}', src, re.S)
    assert m and m.group(1) == "false"
