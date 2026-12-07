"""#174: bus0 reads that time out must not leave IDF's I2C master armed for
an ISR panic, and the bus must work afterwards.

IDF v6.1 i2c_master leaves `contains_read` set when a read ends early (a
software timeout returns while the hardware runs on). The next transaction's
late completion interrupt then makes the ISR write the RX FIFO through
another transaction's ops array: the StoreProhibited panic that crash-looped
the field unit on a rev4 carrier. i2c_bus0_done() clears that state after
every transaction and counts how often it found it set.

What this proves: /debug/i2c_quiet with tmo=1 (0 ticks: every read times out
at once) on a chip that is present produces the dangerous state on each read,
the guard counts and clears it, the board stays up, and a normal read right
after succeeds 20/20. What it can't do: produce the panic itself on demand
— that needs the late interrupt to land on a probe, which a healthy bench
bus doesn't time reliably (measured: the unfixed image survived this request).
"""

from __future__ import annotations

import re
import time

import httpx
import pytest

# A chip that answers and whose register read is harmless (status / chip id).
CANDIDATES = (("bmp388", 0x77, 0x00), ("ssd1306", 0x3C, 0x00))

_UNIT = {"d": 86400, "h": 3600, "min": 60, "s": 1}


def _uptime_s(http) -> int:
    html = http.get("/", timeout=10.0).text
    m = re.search(r'<td class="k">Uptime</td><td[^>]*>([^<]+)</td>', html)
    assert m, "Uptime row not found on the homepage"
    return sum(int(n) * _UNIT[u] for n, u in re.findall(r"(\d+)\s*(d|h|min|s)\b", m.group(1)))


def _stale(body: str) -> int:
    m = re.search(r"stale contains_read cleared: (\d+)", body)
    assert m, f"no stale counter in /debug/i2c_quiet: {body[:300]}"
    return int(m.group(1))


def test_timed_out_reads_leave_no_armed_isr(http, board):
    r = http.get("/debug/pir", timeout=5.0)
    if r.status_code == 404:
        pytest.skip("debug endpoints not compiled in")
    pick = next(((a, g) for m, a, g in CANDIDATES if board.has(m)), None)
    if pick is None:
        pytest.skip("no known bus0 chip in this board's manifest")
    addr, reg = pick
    q = f"/debug/i2c_quiet?addr=0x{addr:02x}&reg=0x{reg:02x}"
    time.sleep(5.0)  # the session's wiring reboot may be seconds old
    before_up = _uptime_s(http)
    base = _stale(http.get(q, timeout=60.0).text)  # healthy reads: no stale state
    try:
        body = http.get(q + "&tmo=1", timeout=60.0).text
    except httpx.HTTPError as e:  # a panic drops the connection mid-request
        body = f"request failed: {e!r}"
    after_up = None
    for _ in range(20):  # a rebooting board answers again within ~60 s
        try:
            after_up = _uptime_s(http)
            break
        except httpx.HTTPError:
            time.sleep(3.0)
    assert after_up is not None and after_up >= before_up, (
        f"the board rebooted (uptime {before_up} s -> {after_up}): timed-out reads "
        f"panicked the I2C ISR (#174). /debug/i2c_quiet said: {body[:300]}"
    )
    assert _stale(body) >= base + 20, (
        f"timed-out reads didn't show IDF's stale contains_read — the guard isn't "
        f"seeing what it exists for: {body[:300]}"
    )
    healthy = http.get(q, timeout=60.0).text
    assert "read reg" in healthy and re.search(r"read reg 0x[0-9a-f]+ 20/20", healthy), (
        f"bus0 didn't recover after the timeouts: {healthy[:300]}"
    )
