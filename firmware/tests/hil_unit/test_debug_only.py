"""Bench-only hooks must not exist in the field image (#202).

The simulated cell (/debug/battery, battery_sim_set) fakes the SOC the power
ladder and the low-battery cut-off act on. It is for HIL on boards without a
cell; a field build must not even contain it. Checked at the source: the
handler, its registration and the setter's body sit inside
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS (off in the field profile)."""

from __future__ import annotations

import re
from pathlib import Path

MAIN = Path(__file__).resolve().parents[2] / "main"
_DIRECTIVE = re.compile(r"^#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$", re.M)


def _debug_only(src: str, needle: str) -> bool:
    pos = src.index(needle)
    stack: list[bool] = []
    for m in _DIRECTIVE.finditer(src):
        if m.start() > pos:
            break
        kind, rest = m.group(1), m.group(2)
        if kind in ("if", "ifdef", "ifndef"):
            stack.append("CHYTRA_BUDKA_DEBUG_ENDPOINTS" in rest)
        elif kind in ("elif", "else") and stack:
            stack[-1] = False  # the other branch of a debug #if is the release one
        elif kind == "endif" and stack:
            stack.pop()
    return any(stack)


def test_debug_battery_endpoint_is_debug_only() -> None:
    src = (MAIN / "http_server.c").read_text()
    assert _debug_only(src, "static esp_err_t debug_battery_get(")
    assert _debug_only(src, "REG(r_dbat);")


def test_battery_sim_set_is_a_noop_in_release() -> None:
    src = (MAIN / "battery.c").read_text()
    assert _debug_only(src, "s_sim_on  = true;")
