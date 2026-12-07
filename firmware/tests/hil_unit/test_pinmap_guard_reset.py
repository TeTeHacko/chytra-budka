"""A config/factory reset makes the pin-map guard forget its history (#210).

The guard runs a candidate it rejected once (#164, "tried" hash in NVS). That
memory survived a factory reset, so test_pinmap_guard on a board that wasn't
erase-flashed met its own previous run's candidate and saw no fallback
(cb-ex05, 2026-11-11). Checked at the source: the reset path calls
pinmap_guard_forget(), and that erases both "prev" and "tried"."""

from __future__ import annotations

import re
from pathlib import Path

MAIN = Path(__file__).resolve().parents[2] / "main"


def _body(src: str, signature: str) -> str:
    start = src.index(signature)
    open_at = src.index("{", start)
    depth = 0
    for i in range(open_at, len(src)):
        depth += {"{": 1, "}": -1}.get(src[i], 0)
        if depth == 0:
            return src[open_at : i + 1]
    raise AssertionError(f"unbalanced body of {signature}")


def test_forget_erases_prev_and_tried() -> None:
    body = _body((MAIN / "pinmap_guard.c").read_text(), "void pinmap_guard_forget(void)")
    erased = set(re.findall(r'erase_noted\(h, "(\w+)"\)', body))
    assert {"prev", "tried"} <= erased, erased


def test_config_reset_calls_forget() -> None:
    body = _body((MAIN / "app_config.c").read_text(), "esp_err_t app_config_reset_defaults(")
    assert "pinmap_guard_forget();" in body


def test_factory_reset_goes_through_config_reset() -> None:
    body = _body((MAIN / "factory_reset.c").read_text(), "void factory_reset_wipe(")
    assert "app_config_reset_defaults();" in body
