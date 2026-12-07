"""Live video from a board over WAN (#67): the board pushes MJPEG to
/ingest/<id> only while someone watches, the manager fans it out.

    viewer ──GET /api/devices/<id>/live.mjpg──▶ StreamHub ◀──POST /ingest/<id>── board
                                                  │
                                 cmd/stream {"on":true,"ttl":60} (renewed every
                                 TTL/2 while anyone watches; {"on":false} after
                                 the last viewer left + GRACE_S)

The TTL makes it self-healing: a board whose manager vanished stops pushing
by itself, and a lost cmd/stream is simply re-sent on the next renewal.

Push body = the board's own /stream.mjpg framing, one part per JPEG:
    --frame\\r\\nContent-Type: image/jpeg\\r\\nContent-Length: N\\r\\n\\r\\n<N bytes>\\r\\n
"""

from __future__ import annotations

import asyncio
import contextlib
import json
import logging
import time
from collections.abc import AsyncIterator
from dataclasses import dataclass, field
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from .bus import Bus

log = logging.getLogger("budka.stream")

MAX_FRAME = 512 * 1024  # UXGA JPEG at q≈10 is ~300 kB
MAX_HEADER = 1024
TTL_S = 60
GRACE_S = 10.0
MAX_VIEW_S = (
    20 * 60
)  # one viewer session ends after this; a forgotten tab must not keep the board pushing (#201)


class MjpegError(Exception):
    pass


class MjpegParser:
    """Incremental parser for the push body; feed() returns complete JPEGs."""

    def __init__(self) -> None:
        self._buf = bytearray()
        self._need: int | None = None  # body bytes still expected

    def feed(self, data: bytes) -> list[bytes]:
        self._buf += data
        out: list[bytes] = []
        while True:
            if self._need is None:
                end = self._buf.find(b"\r\n\r\n")
                if end < 0:
                    if len(self._buf) > MAX_HEADER:
                        raise MjpegError("part header too long")
                    return out
                head = bytes(self._buf[:end]).decode("latin-1")
                del self._buf[: end + 4]
                length = None
                for line in head.split("\r\n"):
                    name, _, value = line.partition(":")
                    if name.strip().lower() == "content-length":
                        try:
                            length = int(value.strip())
                        except ValueError:
                            raise MjpegError("bad Content-Length") from None
                if length is None:
                    raise MjpegError("part without Content-Length")
                if not 0 < length <= MAX_FRAME:
                    raise MjpegError(f"frame size {length} out of range")
                self._need = length
            if len(self._buf) < self._need:
                return out
            frame = bytes(self._buf[: self._need])
            del self._buf[: self._need]
            self._need = None
            if frame[:2] == b"\xff\xd8":
                out.append(frame)
            # the CRLF after the body is consumed with the next part's header
            while self._buf[:2] == b"\r\n":
                del self._buf[:2]


@dataclass
class _Chan:
    frame: bytes | None = None
    seq: int = 0
    at: float = 0.0
    viewers: int = 0
    pushing: bool = False
    cond: asyncio.Condition = field(default_factory=asyncio.Condition)
    keeper: asyncio.Task[None] | None = None


class StreamHub:
    def __init__(self, mqtt, bus: Bus | None = None) -> None:
        self.mqtt = mqtt  # needs publish_raw(device_id, cmd, payload)
        self.bus = bus
        self._chans: dict[str, _Chan] = {}

    def _chan(self, device_id: str) -> _Chan:
        return self._chans.setdefault(device_id, _Chan())

    def status(self, device_id: str) -> dict:
        c = self._chans.get(device_id)
        if c is None:
            return {"pushing": False, "viewers": 0, "frame_age_s": None}
        return {
            "pushing": c.pushing,
            "viewers": c.viewers,
            "frame_age_s": round(time.time() - c.at, 1) if c.at else None,
        }

    # --- board side ---

    async def ingest(self, device_id: str, chunks: AsyncIterator[bytes]) -> int:
        """Consume one push connection; returns the number of frames."""
        c = self._chan(device_id)
        parser = MjpegParser()
        frames = 0
        c.pushing = True
        self._event(device_id)
        try:
            async for chunk in chunks:
                for jpeg in parser.feed(chunk):
                    frames += 1
                    async with c.cond:
                        c.frame, c.seq, c.at = jpeg, c.seq + 1, time.time()
                        c.cond.notify_all()
        finally:
            c.pushing = False
            async with c.cond:
                c.cond.notify_all()  # let viewers notice the end
            self._event(device_id)
        return frames

    # --- viewer side ---

    async def watch(
        self, device_id: str, first_frame_timeout: float = 20.0
    ) -> AsyncIterator[bytes]:
        """Frames for one viewer, newest only (a slow viewer skips frames
        instead of queueing them). Ends when no frame came for a while."""
        c = self._chan(device_id)
        c.viewers += 1
        if c.viewers == 1:
            if c.keeper is not None:
                c.keeper.cancel()
            c.keeper = asyncio.create_task(self._keep(device_id), name=f"stream-{device_id}")
        self._event(device_id)
        try:
            seen = c.seq if c.frame is not None and time.time() - c.at > 2 else c.seq - 1
            timeout = first_frame_timeout
            deadline = time.monotonic() + MAX_VIEW_S
            while time.monotonic() < deadline:
                async with c.cond:
                    try:
                        await asyncio.wait_for(c.cond.wait_for(lambda s=seen: c.seq > s), timeout)
                    except TimeoutError:
                        return
                    frame, seen = c.frame, c.seq
                timeout = 10.0  # mid-stream gap after which we give up
                if frame is not None:
                    yield frame
        finally:
            c.viewers -= 1
            self._event(device_id)

    async def _keep(self, device_id: str) -> None:
        """While anyone watches: (re)send cmd/stream on with a TTL every TTL/2;
        after the last viewer + GRACE_S: send off and stop."""
        c = self._chan(device_id)
        try:
            idle_since: float | None = None
            next_on = 0.0
            while True:
                now = time.monotonic()
                if c.viewers > 0:
                    idle_since = None
                    if now >= next_on:
                        await self._cmd(device_id, {"on": True, "ttl": TTL_S})
                        next_on = now + TTL_S / 2
                else:
                    idle_since = idle_since or now
                    if now - idle_since >= GRACE_S:
                        await self._cmd(device_id, {"on": False})
                        return
                await asyncio.sleep(1.0)
        except asyncio.CancelledError:
            raise
        finally:
            if c.keeper is asyncio.current_task():
                c.keeper = None

    async def _cmd(self, device_id: str, body: dict) -> None:
        with contextlib.suppress(ConnectionError):
            await self.mqtt.publish_raw(device_id, "stream", json.dumps(body))

    def _event(self, device_id: str) -> None:
        if self.bus is not None:
            self.bus.publish("stream", id=device_id, **self.status(device_id))
