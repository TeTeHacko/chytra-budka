"""
test_mdns — the board answers mDNS as cb-<id>.local when mdns_enabled is on (#152).

Asked as a unicast mDNS query straight to the board's port 5353: that tests
the responder itself. Whether multicast reaches it is the network's business
(the HIL host drops multicast on 5353, and the IoT Wi-Fi may filter it), so it
is not asserted here. Off by default; the test puts the knob back.
"""

from __future__ import annotations

import socket
import struct
import time

import pytest

START_S = 25.0  # the knob is picked up on the 10 s sensor tick, then probing


def _query_a(ip: str, name: str, timeout: float = 3.0) -> str | None:
    q = struct.pack(">HHHHHH", 0x1234, 0, 1, 0, 0, 0)
    for part in name.split("."):
        q += bytes([len(part)]) + part.encode()
    q += b"\x00" + struct.pack(">HH", 1, 1)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    try:
        s.sendto(q, (ip, 5353))
        d, _ = s.recvfrom(1500)
    except OSError:
        return None
    finally:
        s.close()
    return ".".join(str(b) for b in d[-4:]) if len(d) >= 16 else None


def test_answers_as_its_local_name_when_on(board_wired, bench_ip, bench_id, cfg):
    name = f"{bench_id}.local"
    try:
        assert cfg("mdns_enabled", "ON") == "ON"
        end = time.time() + START_S
        got = None
        while got is None and time.time() < end:
            got = _query_a(bench_ip, name)
        assert got == bench_ip, f"{name} → {got!r}, want {bench_ip}"
    finally:
        cfg("mdns_enabled", "OFF")
    time.sleep(15.0)  # the next sensor tick frees mDNS
    if _query_a(bench_ip, name) is not None:
        pytest.fail(f"{name} still answers after mdns_enabled OFF")
