"""In-memory device registry, fed by the MQTT consumer.

All writes are last-write-wins merges so the retained-message replay on every
(re)connect — and the firmware's full discovery+state republish on device
reconnect — is a no-op by construction.
"""

from __future__ import annotations

import json
import logging
import re
import time
from dataclasses import dataclass, field
from typing import Any

from .discovery import ConfigItem, EntityDef

log = logging.getLogger("budka.registry")

STALE_AFTER_S = 180.0


@dataclass
class DeviceState:
    device_id: str
    name: str | None = None  # friendly name (DB-backed)
    sort_order: int | None = None  # custom board order (DB-backed, #197); None = unplaced
    availability: str = "unknown"  # online | offline | unknown
    entities: dict[str, EntityDef] = field(default_factory=dict)  # by unique_id
    stat_index: dict[str, list[str]] = field(default_factory=dict)  # topic → unique_ids
    scalars: dict[str, tuple[str, float]] = field(default_factory=dict)  # unmapped state subtopics
    selftest: dict[str, Any] | None = None
    boot: dict[str, Any] | None = None
    boots: dict[str, Any] | None = None  # diag/boots: the boot journal, oldest first (#178)
    charger: dict[str, Any] | None = None  # diag/charger: BQ25798 power view (#168)
    i2c: dict[str, Any] | None = None  # diag/i2c: chips per bus (#176)
    log_prev: str | None = None  # diag/log_prev: how the previous boot ended + its last lines
    ds: dict[str, Any] | None = None
    ds_at: float | None = None  # when state/ds arrived (next_wake_s is relative)
    fw: dict[str, Any] | None = None
    profile: str | None = None
    reset_reason: str | None = None
    latest_photo: dict[str, Any] | None = None
    last_seen: float = 0.0
    # The last LIVE (non-retained) message, seeded from the DB at startup (#199).
    # last_seen above is also bumped by the retained replay after a manager
    # restart, so on its own every board read "seen just now" and the "last
    # activity" sort / "offline · 3 min ago" lost their meaning.
    last_active: float = 0.0
    net: dict[str, Any] | None = None  # state/net (endpoints, own ip/scheme)
    photo_origin: str | None = None  # scheme://ip from the last event/photo url
    ble_saved: list[dict[str, Any]] | None = None  # state/ble/saved allowlist
    ble_result: dict[str, Any] | None = None  # state/ble — last save/forget result
    security: dict[str, Any] | None = None  # state/security posture flags
    auth_result: dict[str, Any] | None = None  # state/auth — last cmd/auth result
    lock: dict[str, Any] | None = (
        None  # state/lock: a session holds the board's bench lock (HIL, flash)
    )
    pins: dict[str, Any] | None = None  # state/pins — the boot-time pin map (#84, #125)
    meters: dict[str, dict[str, tuple[str, float]]] = field(default_factory=dict)
    # Knob metadata the board publishes (#77/#78): ordered groups and, per
    # config key, {"g": group, "o": order, "cs"/"en": label, "u": unit}.
    # None/empty = older firmware → the UI falls back to prefix grouping.
    cfg_groups: list[dict[str, Any]] | None = None
    cfg_meta: dict[str, dict[str, Any]] = field(default_factory=dict)
    # <id>/meta/pins (#127): the pin-map rules the firmware validates with
    # (kinds, slot traits, expander address ranges ...). None = older firmware;
    # the editor then uses its hand-copied table.
    pins_meta: dict[str, Any] | None = None
    # Latest payload of state topics no entity claims yet. Retained state and
    # retained discovery arrive in no particular order after a (re)start; a
    # value that beats its entity's discovery config is kept here and applied
    # when the entity appears (else the config tab showed blanks until the
    # board happened to republish).
    unclaimed: dict[str, str] = field(default_factory=dict)
    # Topics the broker holds retained for this device (incl. its discovery
    # configs) — what a delete has to clear, or the device comes back.
    retained: set[str] = field(default_factory=set)

    @property
    def status(self) -> str:
        # The sleeping marker counts only while the board is gone: firmware
        # before #90 never retracted it, so an awake board (availability
        # online) kept reading "sleeping, wakes ~<past time>".
        if self.ds and self.ds.get("sleeping") and self.availability != "online":
            return "sleeping"
        if self.availability == "online":
            if self.last_seen and time.time() - self.last_seen > STALE_AFTER_S:
                return "stale"
            return "online"
        if self.availability == "offline":
            return "offline"
        return "unknown"

    @property
    def local_url(self) -> str | None:
        """The board's own web UI on the LAN. Reachable only from there."""
        net = self.net or {}
        scheme = "https" if net.get("https", True) else "http"
        # The certificate's own name first (<id>.<domain>), then the bare IP.
        for key in ("host", "ip"):
            v = net.get(key)
            if isinstance(v, str) and v:
                return f"{scheme}://{v}"
        return self.photo_origin  # firmware older than the ip field in state/net

    @property
    def local_ip_url(self) -> str | None:
        net = self.net or {}
        ip = net.get("ip")
        if isinstance(ip, str) and ip:
            return f"{'https' if net.get('https', True) else 'http'}://{ip}"
        return self.photo_origin

    def config_items(self) -> dict[str, ConfigItem]:
        out: dict[str, ConfigItem] = {}
        for e in self.entities.values():
            item = ConfigItem.from_entity(e)
            if item is not None:
                out[item.key] = item
        # The board's own schema wins where it sends one (#134): the wiring
        # keys have no editable discovery entity any more, only a read-only
        # cfg_<key> sensor. Boards without `t` in meta/cfg stay on discovery.
        by_key = {
            e.object_id.removeprefix("cfg_"): e for e in self.entities.values() if e.is_config
        }
        for key, meta in self.cfg_meta.items():
            item = ConfigItem.from_meta(key, meta, by_key.get(key), self.device_id)
            if item is not None:
                out[key] = item
        return out

    def summary(self) -> dict[str, Any]:
        def _val(sub: str) -> str | None:
            v = self.scalars.get(sub)
            if v is not None:
                return v[0]
            # Discovery-mapped topics land on the entity, not in scalars.
            for e in self.entities.values():
                if e.object_id == sub and e.value is not None:
                    return e.value
            return None

        return {
            "device_id": self.device_id,
            "name": self.name,
            "sort_order": self.sort_order,
            "status": self.status,
            "profile": self.profile,
            "fw_version": (self.fw or {}).get("version"),
            "soc": _val("soc"),
            "v_bat": _val("v_bat"),
            "rssi": _val("rssi"),
            "temp": _val("temp"),
            "next_wake_s": (self.ds or {}).get("next_wake_s"),
            "ds_at": self.ds_at,
            "latest_photo": self.latest_photo,
            "last_seen": self.last_active or None,
            "local_url": self.local_url,
            "local_ip_url": self.local_ip_url,
            "auth": (self.security or {}).get("auth"),
        }


class Registry:
    def __init__(self) -> None:
        self.devices: dict[str, DeviceState] = {}

    def device(self, device_id: str) -> DeviceState:
        if device_id not in self.devices:
            self.devices[device_id] = DeviceState(device_id=device_id)
            log.info("[%s] first sighting", device_id)
        return self.devices[device_id]

    # --- merge entry points (called from the MQTT router) ---

    def on_discovery(self, device_id: str, entity: EntityDef | None, object_id: str) -> None:
        dev = self.device(device_id)
        if entity is None:
            # tombstone: drop any entity previously registered under object_id
            for uid, e in list(dev.entities.items()):
                if e.object_id == object_id:
                    self._unindex(dev, e)
                    del dev.entities[uid]
            return
        old = dev.entities.get(entity.unique_id)
        if old is not None:
            entity.value = old.value
            entity.attributes = old.attributes
            entity.last_seen = old.last_seen
            self._unindex(dev, old)
        dev.entities[entity.unique_id] = entity
        for topic in (entity.state_topic, entity.json_attributes_topic):
            if topic:
                dev.stat_index.setdefault(topic, [])
                if entity.unique_id not in dev.stat_index[topic]:
                    dev.stat_index[topic].append(entity.unique_id)
        # A value that arrived before this config — the entity owns it now, so
        # it must not linger as a scalar too (the overview listed both).
        if entity.state_topic in dev.unclaimed and entity.value is None:
            entity.value = dev.unclaimed[entity.state_topic]
        prefix = f"{device_id}/state/"
        if entity.state_topic and entity.state_topic.startswith(prefix):
            dev.scalars.pop(entity.state_topic[len(prefix) :], None)
        if entity.json_attributes_topic in dev.unclaimed and entity.attributes is None:
            entity.attributes = _json_or_none(
                dev.unclaimed[entity.json_attributes_topic].encode("utf-8")
            )

    def on_live(self, device_id: str) -> None:
        """A message the board sent just now (not a retained replay)."""
        self.device(device_id).last_active = time.time()

    def on_state(self, device_id: str, sub: str, payload: bytes) -> dict | None:
        """Returns a WS patch dict describing what changed (or None)."""
        dev = self.device(device_id)
        dev.last_seen = time.time()
        text = payload.decode("utf-8", errors="replace")
        patch: dict[str, Any] = {}

        if (
            not payload
            and not sub.startswith("cfg/")
            and sub not in ("availability", "profile", "reset_reason", "lock")
        ):
            # an empty payload is a cleared retained state (a pir.N / reed.N
            # that is gone, #139): forget the key instead of listing it blank
            topic = f"{device_id}/state/{sub}"
            dev.scalars.pop(sub, None)
            dev.unclaimed.pop(topic, None)
            for uid in dev.stat_index.get(topic, []):
                e = dev.entities.get(uid)
                if e is not None:
                    if e.state_topic == topic:
                        e.value = None
                    if e.json_attributes_topic == topic:
                        e.attributes = None
            return None

        if sub == "availability":
            dev.availability = text
            patch["status"] = dev.status
        elif sub == "profile":
            dev.profile = text
            patch["profile"] = text
        elif sub == "reset_reason":
            dev.reset_reason = text
        elif sub == "ds":
            dev.ds = _json_or_none(payload)
            dev.ds_at = dev.last_seen
            patch["status"] = dev.status
        elif sub == "fw_version":
            dev.fw = _json_or_none(payload)
            patch["fw_version"] = (dev.fw or {}).get("version")
        elif sub == "net":
            dev.net = _json_or_none(payload)
            patch["local_url"] = dev.local_url
        elif sub == "ble/saved":
            try:
                v = json.loads(payload)
                dev.ble_saved = v if isinstance(v, list) else None
            except ValueError:
                dev.ble_saved = None
            patch["ble_saved"] = dev.ble_saved
            return patch
        elif sub == "ble":
            dev.ble_result = _json_or_none(payload)
            patch["ble_result"] = dev.ble_result
            return patch
        elif sub == "security":
            dev.security = _json_or_none(payload)
            patch["auth"] = (dev.security or {}).get("auth")
            return patch
        elif sub == "auth":
            dev.auth_result = _json_or_none(payload)
            patch["auth_result"] = dev.auth_result
            return patch
        elif sub == "lock":
            v = _json_or_none(payload)  # an empty retained payload = released
            dev.lock = v if isinstance(v, dict) and v.get("held") else None
            patch["lock"] = dev.lock
            return patch
        elif sub == "pins":
            dev.pins = _json_or_none(payload)
            patch["pins"] = dev.pins
            return patch

        topic = f"{device_id}/state/{sub}"
        uids = dev.stat_index.get(topic)
        matched = False
        if uids:
            for uid in uids:
                e = dev.entities.get(uid)
                if e is None:
                    continue
                matched = True
                e.last_seen = dev.last_seen
                # One topic can be both (fw_version: state + attributes);
                # updating only the attributes froze the value at the first
                # one ever seen.
                if e.json_attributes_topic == topic:
                    e.attributes = _json_or_none(payload)
                if e.state_topic == topic:
                    e.value = text
                patch.setdefault("entities", {})[uid] = text
        if not matched:
            dev.unclaimed[topic] = text
            if not sub.startswith("cfg/"):
                dev.scalars[sub] = (text, dev.last_seen)
                patch.setdefault("scalars", {})[sub] = text

        return patch or None

    def on_meter(self, device_id: str, sub: str, payload: bytes) -> None:
        """<id>/meter/<mac>/<field> — BLE power meter readings."""
        mac, _, fld = sub.partition("/")
        if not mac or not fld:
            return
        dev = self.device(device_id)
        dev.last_seen = time.time()
        dev.meters.setdefault(mac, {})[fld] = (
            payload.decode("utf-8", errors="replace"),
            dev.last_seen,
        )

    def on_meta(self, device_id: str, sub: str, payload: bytes) -> None:
        """<id>/meta/cfg_groups (list) and <id>/meta/cfg/<key> (object);
        an empty payload clears (a key the firmware no longer has)."""
        dev = self.device(device_id)
        if sub == "cfg_groups":
            try:
                v = json.loads(payload) if payload else None
            except ValueError:
                v = None
            dev.cfg_groups = (
                [g for g in v if isinstance(g, dict) and isinstance(g.get("id"), str)]
                if isinstance(v, list)
                else None
            )
        elif sub == "pins":
            dev.pins_meta = _json_or_none(payload)
        elif sub.startswith("cfg/"):
            key = sub.removeprefix("cfg/")
            meta = _json_or_none(payload)
            if meta is None:
                dev.cfg_meta.pop(key, None)
            else:
                dev.cfg_meta[key] = meta

    def on_photo_event(self, device_id: str, payload: bytes) -> None:
        """Remember where the board serves its photos (= its own address)."""
        meta = _json_or_none(payload)
        url = (meta or {}).get("url")
        if isinstance(url, str):
            m = re.match(r"^(https?://[^/]+)/", url)
            if m:
                self.device(device_id).photo_origin = m.group(1)

    def note_retained(self, device_id: str, topic: str, payload: bytes) -> None:
        dev = self.device(device_id)
        if payload:
            dev.retained.add(topic)
        else:
            dev.retained.discard(topic)

    def remove(self, device_id: str) -> DeviceState | None:
        return self.devices.pop(device_id, None)

    def on_diag(self, device_id: str, sub: str, payload: bytes) -> None:
        dev = self.device(device_id)
        dev.last_seen = time.time()
        if sub == "selftest":
            dev.selftest = _json_or_none(payload)
        elif sub == "boot":
            dev.boot = _json_or_none(payload)
        elif sub == "boots":
            dev.boots = _json_or_none(payload)
        elif sub == "charger":
            dev.charger = _json_or_none(payload)
        elif sub == "i2c":
            dev.i2c = _json_or_none(payload)
        elif sub == "log_prev":
            dev.log_prev = payload.decode("utf-8", errors="replace")[:16384] or None

    def _unindex(self, dev: DeviceState, e: EntityDef) -> None:
        for topic in (e.state_topic, e.json_attributes_topic):
            if topic and topic in dev.stat_index:
                uids = dev.stat_index[topic]
                if e.unique_id in uids:
                    uids.remove(e.unique_id)
                if not uids:
                    del dev.stat_index[topic]


def _json_or_none(payload: bytes) -> dict | None:
    try:
        v = json.loads(payload)
        return v if isinstance(v, dict) else None
    except ValueError:
        return None
