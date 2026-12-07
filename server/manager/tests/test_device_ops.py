"""Local URL, retained-topic bookkeeping for deletes, and photo capture time."""

import asyncio
import json
from datetime import datetime
from types import SimpleNamespace

import pytest
from budka_manager import webtoken
from budka_manager.api.photos_api import _taken_at
from budka_manager.models import Photo
from budka_manager.mqtt.client import EchoTimeout, MqttService
from budka_manager.registry import Registry

DEV = "cb-0a1b2c"


@pytest.fixture
def service():
    registry = Registry()
    bus = SimpleNamespace(publish=lambda *args, **kwargs: None)
    archiver = SimpleNamespace(on_event_photo=_noop, on_image_photo=_noop)
    mqtt = MqttService(SimpleNamespace(echo_timeout_s=1.0), registry, bus, archiver)
    published: list[tuple[str, bytes | str, bool]] = []

    async def publish(topic, payload, retain=False):
        published.append((topic, payload, retain))

    mqtt._publish = publish
    return mqtt, registry, published


async def _noop(*args):
    return None


async def test_local_url_comes_from_state_net(service):
    mqtt, registry, _ = service
    await mqtt._route(f"{DEV}/state/net", b'{"tier":"good","ip":"192.0.2.7","https":true}', True)
    assert registry.devices[DEV].local_url == "https://192.0.2.7"
    assert registry.devices[DEV].summary()["local_url"] == "https://192.0.2.7"


async def test_local_url_falls_back_to_photo_event(service):
    mqtt, registry, _ = service
    await mqtt._route(f"{DEV}/state/net", b'{"tier":"good","relay":"192.0.2.1"}', True)
    await mqtt._route(f"{DEV}/event/photo", b'{"url":"https://192.0.2.8/photo?f=a.jpg"}', True)
    assert registry.devices[DEV].local_url == "https://192.0.2.8"


async def test_delete_clears_every_retained_topic_and_stays_gone(service):
    mqtt, registry, published = service
    await mqtt._route(f"{DEV}/state/availability", b"online", True)
    await mqtt._route(f"homeassistant/sensor/{DEV}/temp/config", b'{"name":"t"}', True)
    await mqtt._route(f"{DEV}/state/rssi", b"-60", False)  # live, not retained
    await mqtt._route(f"{DEV}/state/cfg/old", b"", False)  # cleared earlier

    retained = registry.devices[DEV].retained
    assert retained == {f"{DEV}/state/availability", f"homeassistant/sensor/{DEV}/temp/config"}

    n = await mqtt.forget_device(DEV, retained)
    registry.remove(DEV)
    assert n == 3
    assert {(t, p, r) for t, p, r in published} == {
        (f"{DEV}/state/availability", b"", True),
        (f"homeassistant/sensor/{DEV}/temp/config", b"", True),
        (f"{DEV}/cmd/cfg/power_profile", b"", True),
    }

    # The broker echoes our clears back to the subscription — they must not
    # resurrect the device.
    for t, _, _ in published:
        await mqtt._route(t, b"", False)
    assert DEV not in registry.devices


async def test_ble_allowlist_and_meters(service):
    mqtt, registry, published = service
    await mqtt._route(f"{DEV}/state/ble/saved", b'[{"id":"aabbccddeeff","name":"m1"}]', True)
    await mqtt._route(f"{DEV}/meter/aabbccddeeff/power", b"0.74", False)
    dev = registry.devices[DEV]
    assert dev.ble_saved == [{"id": "aabbccddeeff", "name": "m1"}]
    assert dev.meters["aabbccddeeff"]["power"][0] == "0.74"
    assert "ble/saved" not in dev.scalars

    await mqtt.ble(DEV, "forget", {"id": "aabbccddeeff"})
    assert published[-1][0] == f"{DEV}/cmd/ble/forget"


def test_taken_at_is_local_time_from_the_filename():
    p = Photo(
        device_id=DEV,
        day="20261013",
        rel_path="0a1b2c/20261013/210405_3_pir.jpg",
        size=1,
        trigger="pir",
        created_at=datetime(2026, 10, 13, 19, 4, 5),  # naive UTC
    )
    assert _taken_at(p) == "2026-10-13T21:04:05"


async def test_local_url_prefers_the_cert_hostname(service):
    mqtt, registry, _ = service
    await mqtt._route(
        f"{DEV}/state/net", b'{"ip":"192.0.2.7","host":"cb-0a1b2c.home.example","https":true}', True
    )
    dev = registry.devices[DEV]
    assert dev.local_url == "https://cb-0a1b2c.home.example"
    assert dev.local_ip_url == "https://192.0.2.7"


async def test_security_posture_and_login_command(service):
    mqtt, registry, published = service
    await mqtt._route(f"{DEV}/state/security", b'{"auth":"default","ap_default":true}', True)
    assert registry.devices[DEV].summary()["auth"] == "default"

    task = asyncio.create_task(mqtt.set_web_login(DEV, "admin", "s3cret-pass"))
    await asyncio.sleep(0)
    topic, payload, retain = published[-1]
    assert topic == f"{DEV}/cmd/auth" and not retain
    assert json.loads(payload) == {"user": "admin", "pass": "s3cret-pass"}
    await mqtt._route(f"{DEV}/state/auth", b'{"status":"set"}')
    assert await task == {"status": "set"}

    mqtt.settings.echo_timeout_s = 0.01
    with pytest.raises(EchoTimeout):
        await mqtt.set_web_login(DEV, None, None)
    assert json.loads(published[-1][1]) == {"reset": True}


def test_token_matches_the_firmware_vector():
    # firmware/tests/native/test_web_token.c checks the same string
    assert webtoken.make("cb-0a1b2c", "s3cret-pass", 1800003600) == (
        "1800003600.762e5c54cf0c7d746c1d0bcf0df2c82529b8ffbaab9e05f5e45891516f0b4c54"
    )
    pw = webtoken.random_password()
    assert len(pw) == 24 and '"' not in pw and "\\" not in pw
