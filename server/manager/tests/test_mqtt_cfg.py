"""Configuration echoes must belong to the request that published them."""

import asyncio
from types import SimpleNamespace

import pytest
from budka_manager.mqtt.client import EchoTimeout, MqttService


@pytest.fixture
def service():
    registry = SimpleNamespace(on_state=lambda *args: None, on_live=lambda *args: None)
    bus = SimpleNamespace(publish=lambda *args, **kwargs: None)
    mqtt = MqttService(SimpleNamespace(echo_timeout_s=1.0), registry, bus, None)
    published = asyncio.Queue()

    async def publish(topic, payload, retain=False):
        await published.put((topic, payload))

    mqtt._publish = publish
    return mqtt, published


async def test_concurrent_writes_to_same_key_wait_for_their_own_echo(service):
    mqtt, published = service
    first = asyncio.create_task(mqtt.set_cfg("cb-0a1b2c", "brightness", "10"))
    assert await published.get() == ("cb-0a1b2c/cmd/cfg/brightness", "10")

    second = asyncio.create_task(mqtt.set_cfg("cb-0a1b2c", "brightness", "20"))
    await asyncio.sleep(0)
    assert published.empty()

    await mqtt._route("cb-0a1b2c/state/cfg/brightness", b"10")
    assert await first == {"value": "10", "clamped": False}
    assert await published.get() == ("cb-0a1b2c/cmd/cfg/brightness", "20")

    await mqtt._route("cb-0a1b2c/state/cfg/brightness", b"20")
    assert await second == {"value": "20", "clamped": False}


async def test_request_resolves_on_its_answer_topic_only(service):
    mqtt, published = service
    task = asyncio.create_task(mqtt.request("cb-0a1b2c", "wifi", '{"reset":true}', "wifi"))
    assert await published.get() == ("cb-0a1b2c/cmd/wifi", '{"reset":true}')
    await mqtt._route("cb-0a1b2c/state/endpoint", b'{"status":"applied"}')
    await asyncio.sleep(0)
    assert not task.done()
    await mqtt._route("cb-0a1b2c/state/wifi", b'{"status":"reset"}')
    assert await task == {"status": "reset"}


async def test_security_and_availability_reach_the_presence_hook(service):
    mqtt, _ = service
    seen: list[str] = []
    mqtt.on_presence = seen.append
    await mqtt._route("cb-0a1b2c/state/security", b'{"auth":"off"}')
    await mqtt._route("cb-0a1b2c/state/availability", b"online")
    await mqtt._route("cb-0a1b2c/state/rssi", b"-60")
    assert seen == ["cb-0a1b2c", "cb-0a1b2c"]


async def test_timeout_releases_key_for_next_write(service):
    mqtt, published = service
    mqtt.settings.echo_timeout_s = 0.01
    with pytest.raises(EchoTimeout):
        await mqtt.set_cfg("cb-0a1b2c", "brightness", "10")
    assert await published.get() == ("cb-0a1b2c/cmd/cfg/brightness", "10")

    mqtt.settings.echo_timeout_s = 1.0
    next_write = asyncio.create_task(mqtt.set_cfg("cb-0a1b2c", "brightness", "20"))
    assert await published.get() == ("cb-0a1b2c/cmd/cfg/brightness", "20")
    await mqtt._route("cb-0a1b2c/state/cfg/brightness", b"20")
    assert await next_write == {"value": "20", "clamped": False}


async def test_log_dump_resolves_on_diag_log_only(service):
    # #176: the answer is diag/log (not retained); other diag topics don't count
    mqtt, published = service
    mqtt.registry.on_diag = lambda *a: None
    mqtt.registry.note_retained = lambda *a: None
    task = asyncio.create_task(mqtt.log_dump("cb-0a1b2c"))
    assert await published.get() == ("cb-0a1b2c/cmd/log_dump", b"1")
    await mqtt._route("cb-0a1b2c/diag/log_prev", b"reset=sw boot=3\nold", retained=True)
    await asyncio.sleep(0)
    assert not task.done()
    await mqtt._route("cb-0a1b2c/diag/log", b"W wifi: lost")
    assert await task == "W wifi: lost"


async def test_log_dump_times_out_when_the_board_is_silent(service):
    mqtt, _ = service
    mqtt.settings.echo_timeout_s = 0.05
    with pytest.raises(EchoTimeout):
        await mqtt.log_dump("cb-0a1b2c")
