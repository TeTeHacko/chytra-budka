"""#199: "last seen" must mean a LIVE message. The retained replay after a
manager restart used to stamp every board "seen just now", which broke the
last-activity sort and "offline · 3 min ago"."""

import time
from types import SimpleNamespace

from budka_manager.mqtt.client import MqttService
from budka_manager.registry import Registry

DEV = "cb-0a1b2c"


def _service(registry):
    bus = SimpleNamespace(publish=lambda *a, **k: None)
    return MqttService(SimpleNamespace(echo_timeout_s=1.0), registry, bus, None)


async def test_retained_replay_does_not_count_as_activity():
    reg = Registry()
    reg.device(DEV).last_active = 1_000.0  # seeded from the DB at startup
    svc = _service(reg)
    await svc._route(f"{DEV}/state/profile", b"active", retained=True)
    assert reg.devices[DEV].last_active == 1_000.0
    assert reg.devices[DEV].summary()["last_seen"] == 1_000.0


async def test_live_message_does_count():
    reg = Registry()
    reg.device(DEV).last_active = 1_000.0
    svc = _service(reg)
    before = time.time()
    await svc._route(f"{DEV}/state/profile", b"active", retained=False)
    assert reg.devices[DEV].last_active >= before


def test_a_board_never_heard_live_has_no_last_seen():
    reg = Registry()
    reg.device(DEV)
    assert reg.devices[DEV].summary()["last_seen"] is None
