"""MQTT consumer + command publisher.

One aiomqtt session feeds the registry and the archiver; the same session
publishes cmd/* for the API. Reconnect loop with backoff — retained replay on
every reconnect is harmless because all registry merges are last-write-wins
and the archiver dedups by seq/hash.
"""

from __future__ import annotations

import asyncio
import json
import logging
from collections.abc import Callable
from typing import TYPE_CHECKING, Any

import aiomqtt

from ..authz import Principal, authorize_command, authorize_config
from ..discovery import parse_discovery
from . import topics

if TYPE_CHECKING:
    from ..archiver import Archiver
    from ..bus import Bus
    from ..registry import Registry
    from ..settings import Settings

log = logging.getLogger("budka.mqtt")

SUBSCRIPTIONS = (
    "+/state/#",
    "+/event/#",
    "+/image/photo",
    "+/diag/#",
    "+/meter/#",
    "+/meta/#",  # knob metadata from the board (#77/#78)
    "homeassistant/#",
)

# cmd/* names the API may publish (mqtt.c handlers).
SAFE_COMMANDS = {
    "photo",
    "snapshot",
    "reboot",
    "ota",
    "beep",
    "melody",
    "sfx",
    "alarm",
    "pcm",
    "i2c_rescan",  # re-sweep the buses, resend diag/i2c (#176)
    "power",  # {"ch":N,"op":"on|off|cycle"}: override one power rail (#209)
}
# Wipe state on the board — only for devices listed in CB_UI_DANGER_DEVICES
# (api/devices.py enforces it; the UI merely hides them).
DANGER_COMMANDS = {"cfg_reset", "factory_reset"}
ALLOWED_COMMANDS = SAFE_COMMANDS | DANGER_COMMANDS

# The one deliberately retained command: re-tasks a hibernating board on its
# next wake (see firmware clean_session semantics).
RETAINED_CFG_KEYS = {"power_profile"}


class EchoTimeout(Exception):
    pass


class MqttService:
    def __init__(
        self, settings: Settings, registry: Registry, bus: Bus, archiver: Archiver
    ) -> None:
        self.settings = settings
        self.registry = registry
        self.bus = bus
        self.archiver = archiver
        self._client: aiomqtt.Client | None = None
        self._pending_cfg: dict[tuple[str, str], asyncio.Future[str]] = {}
        self._cfg_locks: dict[tuple[str, str], asyncio.Lock] = {}
        self.connected = False
        # state/security or availability changed (weblogin.AutoWebLogin.check)
        self.on_presence: Callable[[str], None] | None = None
        # a diag/boot arrived (coredump.CoreDumpCollector.on_boot, #214)
        self.on_boot: Callable[[str], None] | None = None

    # --- consumer ---

    async def run(self) -> None:
        password = None
        try:
            password = self.settings.mqtt_password_file.read_text().strip()
        except OSError:
            log.error(
                "mqtt password file %s unreadable — consumer not started",
                self.settings.mqtt_password_file,
            )
            return
        backoff = 1.0
        while True:
            try:
                async with aiomqtt.Client(
                    hostname=self.settings.mqtt_host,
                    port=self.settings.mqtt_port,
                    username=self.settings.mqtt_username,
                    password=password,
                    identifier="budka-manager",
                    keepalive=30,
                ) as client:
                    self._client = client
                    self.connected = True
                    backoff = 1.0
                    for sub in SUBSCRIPTIONS:
                        await client.subscribe(sub, qos=1)
                    log.info("connected to %s:%d", self.settings.mqtt_host, self.settings.mqtt_port)
                    async for message in client.messages:
                        try:
                            await self._route(
                                str(message.topic),
                                bytes(message.payload or b""),
                                retained=bool(message.retain),
                            )
                        except Exception:
                            log.exception("handler crashed for %s", message.topic)
            except aiomqtt.MqttError as e:
                log.warning("mqtt connection lost (%s), retrying in %.0fs", e, backoff)
            except asyncio.CancelledError:
                raise
            finally:
                self._client = None
                self.connected = False
            await asyncio.sleep(backoff)
            backoff = min(backoff * 2, 30.0)

    async def _route(self, topic: str, payload: bytes, retained: bool = False) -> None:
        parsed = topics.parse(topic)
        if parsed is None:
            return
        if not payload and parsed.device_id not in self.registry.devices:
            return  # a clear for a device that is gone (e.g. our own delete)
        if not retained and payload:
            self.registry.on_live(parsed.device_id)
        if retained or not payload:
            # A live empty payload is how a retained topic gets cleared.
            self.registry.note_retained(parsed.device_id, topic, payload)

        if isinstance(parsed, topics.DiscoveryTopic):
            if not payload:
                self.registry.on_discovery(parsed.device_id, None, parsed.object_id)
                return
            entity = parse_discovery(parsed.component, parsed.object_id, payload)
            if entity is None:
                log.warning("unparseable discovery config %s", topic)
                return
            self.registry.on_discovery(parsed.device_id, entity, parsed.object_id)
            return

        dev_id, kind, sub = parsed.device_id, parsed.kind, parsed.sub

        if kind == "state":
            # An answer someone is waiting for (request(): auth, wifi, ...).
            fut = self._pending_cfg.pop((dev_id, f"__{sub}"), None)
            if fut is not None and not fut.done():
                fut.set_result(payload.decode("utf-8", errors="replace"))
            if sub.startswith("cfg/"):
                key = sub.removeprefix("cfg/")
                fut = self._pending_cfg.pop((dev_id, key), None)
                if fut is not None and not fut.done():
                    fut.set_result(payload.decode("utf-8", errors="replace"))
            patch = self.registry.on_state(dev_id, sub, payload)
            if patch:
                self.bus.publish("device", id=dev_id, patch=patch)
            if sub in ("security", "availability") and self.on_presence is not None:
                self.on_presence(dev_id)
        elif kind == "event" and sub == "photo":
            self.registry.on_photo_event(dev_id, payload)
            await self.archiver.on_event_photo(dev_id, payload)
        elif kind == "image" and sub == "photo":
            await self.archiver.on_image_photo(dev_id, payload)
        elif kind == "diag":
            # the answer to cmd/log_dump (log_dump())
            fut = self._pending_cfg.pop((dev_id, f"__diag/{sub}"), None)
            if fut is not None and not fut.done():
                fut.set_result(payload.decode("utf-8", errors="replace"))
            self.registry.on_diag(dev_id, sub, payload)
            if sub == "boot" and self.on_boot is not None:
                self.on_boot(dev_id)  # coredump collector (#214)
        elif kind == "meter":
            self.registry.on_meter(dev_id, sub, payload)
        elif kind == "meta":
            self.registry.on_meta(dev_id, sub, payload)
        # sensor/* is cbprom's domain — ignored here.

    # --- publisher (API side) ---

    async def _publish(self, topic: str, payload: bytes | str, retain: bool = False) -> None:
        client = self._client
        if client is None:
            raise ConnectionError("MQTT not connected")
        await client.publish(topic, payload, qos=1, retain=retain)

    async def command(
        self,
        device_id: str,
        name: str,
        payload: bytes | str = b"",
        *,
        principal: Principal | None = None,
    ) -> None:
        """`principal` = who asks (REST handlers, MCP tools). A token principal
        is checked here, in front of the publish, whatever called us (#141);
        None = an internal caller (auto login, sweeps)."""
        authorize_command(principal, device_id, name, payload)
        if name not in ALLOWED_COMMANDS:
            raise ValueError(f"unknown command {name!r}")
        await self._publish(f"{device_id}/cmd/{name}", payload)

    async def ble(self, device_id: str, action: str, body: dict[str, str]) -> None:
        """cmd/ble/save {"id","name"} | cmd/ble/forget {"id"}; the result lands
        on state/ble, the new allowlist on the retained state/ble/saved."""
        if action not in ("save", "forget"):
            raise ValueError(f"unknown ble action {action!r}")
        await self._publish(f"{device_id}/cmd/ble/{action}", json.dumps(body))

    async def set_web_login(
        self, device_id: str, user: str | None, password: str | None
    ) -> dict[str, Any]:
        """cmd/auth — the board's web-admin login, applied live; None = reset to
        the firmware default. Waits for the board's state/auth answer so the
        caller only records a password the board actually took. The password
        travels only inside this publish (mTLS to the board); never logged."""
        body: dict[str, object] = (
            {"reset": True} if user is None else {"user": user, "pass": password or ""}
        )
        return await self.request(device_id, "auth", json.dumps(body), "auth")

    async def request(
        self, device_id: str, cmd: str, payload: bytes | str, answer: str
    ) -> dict[str, Any]:
        """Publish cmd/<cmd> and wait for the board's next state/<answer> —
        the pattern of cmd/auth, cmd/wifi, cmd/endpoint, cmd/cert. Payloads
        may carry credentials: never logged here. EchoTimeout when the board
        stays silent (offline, or too old to know the command)."""
        pair = (device_id, f"__{answer}")
        lock = self._cfg_locks.setdefault(pair, asyncio.Lock())
        async with lock:
            fut: asyncio.Future[str] = asyncio.get_running_loop().create_future()
            self._pending_cfg[pair] = fut
            try:
                await self._publish(f"{device_id}/cmd/{cmd}", payload)
                text = await asyncio.wait_for(fut, self.settings.echo_timeout_s)
            except TimeoutError as e:
                raise EchoTimeout() from e
            finally:
                self._pending_cfg.pop(pair, None)
        try:
            parsed = json.loads(text)
        except ValueError:
            parsed = None
        return parsed if isinstance(parsed, dict) else {"status": "error", "raw": text[:200]}

    async def log_dump(self, device_id: str) -> str:
        """cmd/log_dump → the board's diag/log (plain text, the last warn+ log
        lines, oldest first; not retained, so a reply is always fresh).
        EchoTimeout when the board stays silent (offline or too old)."""
        pair = (device_id, "__diag/log")
        lock = self._cfg_locks.setdefault(pair, asyncio.Lock())
        async with lock:
            fut: asyncio.Future[str] = asyncio.get_running_loop().create_future()
            self._pending_cfg[pair] = fut
            try:
                await self._publish(f"{device_id}/cmd/log_dump", b"1")
                return await asyncio.wait_for(fut, self.settings.echo_timeout_s)
            except TimeoutError as e:
                raise EchoTimeout() from e
            finally:
                self._pending_cfg.pop(pair, None)

    async def publish_raw(self, device_id: str, cmd: str, payload: bytes | str) -> None:
        """Fire-and-forget cmd/<cmd> for commands without an answer topic
        (oled_logo). The caller validates `cmd`."""
        await self._publish(f"{device_id}/cmd/{cmd}", payload)

    async def forget_device(self, device_id: str, topics_: set[str]) -> int:
        """Clear every retained topic of a device so it does not come back on
        the next replay. Includes the retained cmd/cfg/power_profile, which the
        manager never subscribes to."""
        cleared = set(topics_) | {f"{device_id}/cmd/cfg/power_profile"}
        for t in sorted(cleared):
            await self._publish(t, b"", retain=True)
        return len(cleared)

    async def set_cfg(
        self, device_id: str, key: str, value: str, *, principal: Principal | None = None
    ) -> dict[str, Any]:
        """Publish cmd/cfg/<key> and await the retained state/cfg/<key> echo —
        the firmware's ACK (published only AFTER apply). Silent rejections and
        offline devices surface as EchoTimeout."""
        authorize_config(principal, device_id, key)
        pair = (device_id, key)
        lock = self._cfg_locks.setdefault(pair, asyncio.Lock())
        async with lock:
            loop = asyncio.get_running_loop()
            fut: asyncio.Future[str] = loop.create_future()
            self._pending_cfg[pair] = fut
            try:
                await self._publish(
                    f"{device_id}/cmd/cfg/{key}", value, retain=key in RETAINED_CFG_KEYS
                )
                echoed = await asyncio.wait_for(fut, self.settings.echo_timeout_s)
            except TimeoutError as e:
                raise EchoTimeout() from e
            finally:
                self._pending_cfg.pop(pair, None)
        return {"value": echoed, "clamped": _normalized(echoed) != _normalized(value)}


def _normalized(v: str) -> str:
    u = v.strip().upper()
    if u in ("1", "TRUE", "ON"):
        return "ON"
    if u in ("0", "FALSE", "OFF"):
        return "OFF"
    try:
        return f"{float(v):.2f}"
    except ValueError:
        return v.strip()


def wifi_command_payload(**kwargs: Any) -> bytes:
    return json.dumps(kwargs).encode()
