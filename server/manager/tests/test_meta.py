"""#78: the board's knob metadata (meta/cfg_groups, meta/cfg/<key>) reaches
the config API; boards without it keep the prefix fallback (meta = None)."""

from __future__ import annotations

import json
from types import SimpleNamespace

from budka_manager.api.devices import _config_json
from budka_manager.mqtt import topics
from budka_manager.mqtt.client import MqttService
from budka_manager.registry import Registry

DEV = "cb-0a1b2c"
GROUPS = [{"id": "camera", "cs": "Kamera", "en": "Camera"}, {"id": "pins", "cs": "P", "en": "P"}]


def _item(key):
    return SimpleNamespace(key=key, type="number", name=key, value="1")


async def test_meta_topics_land_in_the_registry():
    assert topics.parse(f"{DEV}/meta/cfg/cam_quality").kind == "meta"
    reg = Registry()
    mqtt = MqttService(SimpleNamespace(), reg, SimpleNamespace(publish=lambda *a, **k: None), None)
    await mqtt._route(f"{DEV}/meta/cfg_groups", json.dumps(GROUPS).encode(), retained=True)
    meta = {"g": "camera", "o": 3, "cs": "Kvalita JPEG", "en": "JPEG quality"}
    await mqtt._route(f"{DEV}/meta/cfg/cam_quality", json.dumps(meta).encode(), retained=True)
    dev = reg.devices[DEV]
    assert dev.cfg_groups == GROUPS and dev.cfg_meta["cam_quality"] == meta
    assert f"{DEV}/meta/cfg/cam_quality" in dev.retained  # cleared on delete

    dev.config_items = lambda: {"cam_quality": _item("cam_quality"), "board": _item("board")}
    cfg = _config_json(dev)
    assert cfg["cam_quality"]["meta"] == meta and cfg["cam_quality"]["danger"] is False
    assert cfg["board"]["meta"] is None and cfg["board"]["danger"] is True

    await mqtt._route(f"{DEV}/meta/cfg/cam_quality", b"")  # key gone from the firmware
    assert "cam_quality" not in dev.cfg_meta


def test_garbage_groups_are_ignored():
    reg = Registry()
    reg.on_meta(DEV, "cfg_groups", b'[{"id":"camera"}, 7, {"no":"id"}]')
    assert reg.devices[DEV].cfg_groups == [{"id": "camera"}]
    reg.on_meta(DEV, "cfg_groups", b"not json")
    assert reg.devices[DEV].cfg_groups is None


def test_meta_pins_is_kept_and_garbage_clears_it():
    """#127: the board's pin-map rules reach the editor as pins_meta."""
    reg = Registry()
    reg.on_meta(DEV, "pins", b'{"v":1,"kinds":[]}')
    assert reg.devices[DEV].pins_meta == {"v": 1, "kinds": []}
    reg.on_meta(DEV, "pins", b"not json")  # or an empty payload: the board dropped it
    assert reg.devices[DEV].pins_meta is None
