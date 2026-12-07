"""The bench panic path must finish inside IDF's per-stage RTC watchdog with
the USB host attached but nobody reading the port (#205: /debug/hang reset as
other_wdt without a coredump in 3 of 5 runs; a 20 s reboot delay, i.e. a 30 s
stage budget, gave task_wdt + coredump 5 of 5). Field images keep the default."""

from __future__ import annotations

from pathlib import Path

FW = Path(__file__).resolve().parents[2]


def _keys(name: str) -> dict[str, str]:
    out = {}
    for ln in (FW / name).read_text().splitlines():
        ln = ln.strip()
        if ln.startswith("CONFIG_") and "=" in ln:
            k, v = ln.split("=", 1)
            out[k] = v
    return out


def test_bench_has_the_panic_budget() -> None:
    assert (
        int(_keys("sdkconfig.defaults.bench")["CONFIG_ESP_SYSTEM_PANIC_REBOOT_DELAY_SECONDS"]) >= 20
    )


def test_field_keeps_the_default() -> None:
    for name in ("sdkconfig.defaults", "sdkconfig.defaults.esp32s3", "sdkconfig.defaults.field"):
        assert "CONFIG_ESP_SYSTEM_PANIC_REBOOT_DELAY_SECONDS" not in _keys(name), name
