"""The board's own web-UI login (cmd/auth), set and remembered by the manager.

Since #31 the image has no login: a fresh or factory-reset board serves its
web UI (stream, microphone, settings) with the gate off. AutoWebLogin closes
that the moment such a board is online: it pushes the login the manager
already holds for it (a reset board gets its old one back, so links and the
operator's notes keep working) or a new random one. The password is stored
only after the board confirmed it on state/auth, and is never logged.
"""

from __future__ import annotations

import asyncio
import logging
import time
from typing import TYPE_CHECKING, Any

from . import webtoken
from .models import Device

if TYPE_CHECKING:
    from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

    from .mqtt.client import MqttService
    from .registry import Registry
    from .settings import Settings

log = logging.getLogger("budka.weblogin")

WEAK = ("off", "default")  # state/security "auth" values that need a login
RETRY_AFTER_FAIL_S = 120.0  # only online boards are tried, so this can't hammer
QUIET_AFTER_SET_S = 60.0  # until the board's new state/security lands


class LoginRefused(Exception):
    def __init__(self, answer: dict[str, Any]) -> None:
        super().__init__(f"board refused: {answer}")
        self.answer = answer


async def push_login(
    mqtt: MqttService,
    session: AsyncSession,
    device_id: str,
    user: str | None,
    password: str | None,
) -> dict[str, Any]:
    """cmd/auth and wait for the board's answer; then remember the login
    (None/None = reset to the firmware default, i.e. gate off). Raises
    ConnectionError / EchoTimeout / LoginRefused — nothing is stored then."""
    answer = await mqtt.set_web_login(device_id, user, password)
    if answer.get("status") not in ("set", "reset"):
        raise LoginRefused(answer)
    device = await session.get(Device, device_id)
    if device is None:
        device = Device(device_id=device_id, approved=False)
        session.add(device)
    device.web_user, device.web_pass = (user, password) if user is not None else (None, None)
    await session.commit()
    return answer


class AutoWebLogin:
    """Watches state/security + availability; gives a board without a login
    one. Off with CB_WEB_LOGIN_AUTO=false; boards in CB_WEB_LOGIN_AUTO_SKIP
    (the HIL bench, which is factory-reset every run and logs in from its own
    env) are left alone."""

    def __init__(
        self,
        settings: Settings,
        registry: Registry,
        mqtt: MqttService,
        sessions: async_sessionmaker[AsyncSession],
    ) -> None:
        self.settings = settings
        self.registry = registry
        self.mqtt = mqtt
        self.sessions = sessions
        self._busy: set[str] = set()
        self._quiet_until: dict[str, float] = {}
        self._tasks: set[asyncio.Task[None]] = set()

    def check(self, device_id: str) -> None:
        """Called from the MQTT router — must not block it (the board's answer
        arrives through that same loop), so the work runs as its own task."""
        if not self.settings.web_login_auto or device_id in self.settings.web_login_skip_set:
            return
        dev = self.registry.devices.get(device_id)
        if dev is None or dev.status != "online":
            return  # a retained replay of an offline board would only time out
        if (dev.security or {}).get("auth") not in WEAK:
            # the board confirmed a login: a later "off" (factory reset) is
            # new news, not the echo of our own set — no quiet period for it
            self._quiet_until.pop(device_id, None)
            return
        if device_id in self._busy or time.monotonic() < self._quiet_until.get(device_id, 0.0):
            return
        self._busy.add(device_id)
        task = asyncio.create_task(self._run(device_id), name=f"weblogin-{device_id}")
        self._tasks.add(task)
        task.add_done_callback(self._tasks.discard)

    async def sweep_loop(self, every_s: float = 300.0) -> None:
        """Re-check every board now and then. state/security is retained and
        published only on (re)connect, so a cmd/auth lost on the way (board
        mid-reboot, broker blip) would otherwise leave the board open until
        its next reconnect; the back-off in check() keeps this from nagging."""
        while True:
            await asyncio.sleep(every_s)
            for device_id in list(self.registry.devices):
                self.check(device_id)

    async def _run(self, device_id: str) -> None:
        try:
            async with self.sessions() as session:
                device = await session.get(Device, device_id)
                if device is not None and device.web_pass:
                    user, pw, how = device.web_user or "admin", device.web_pass, "restored"
                else:
                    user, pw, how = "admin", webtoken.random_password(), "generated"
                await push_login(self.mqtt, session, device_id, user, pw)
            log.info("[%s] web login %s automatically", device_id, how)
            self._quiet_until[device_id] = time.monotonic() + QUIET_AFTER_SET_S
        except Exception as e:  # EchoTimeout, ConnectionError, LoginRefused, DB
            log.warning("[%s] automatic web login failed: %s", device_id, type(e).__name__)
            self._quiet_until[device_id] = time.monotonic() + RETRY_AFTER_FAIL_S
        finally:
            self._busy.discard(device_id)
