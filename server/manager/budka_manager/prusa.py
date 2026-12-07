"""Prusa Connect remote webcam (#136): the manager PUTs a board's newest JPEG
to the Connect camera service (https://camera-service.prusa3d.com/docs/).

Per board, opt-in (devices.prusa_enabled, default off) and only with a camera
token (devices.prusa_token, entered in the UI, never returned by the API). No
firmware involved: the archiver already receives every frame.

API (openapi.yaml): headers User-Agent + Token (20 alphanumerics) + Fingerprint
(16-64 chars, stable, bound to the token on the first call); PUT /v1/camera-info
once, PUT /v1/snapshot with raw JPEG (<= 1 MB, Content-Length, no chunking);
limit 6 snapshots/min/camera — we send at most one per interval (min 10 s).
"""

from __future__ import annotations

import asyncio
import hashlib
import io
import logging
import re
import time
from typing import TYPE_CHECKING, Any

import httpx
from PIL import Image
from sqlalchemy.ext.asyncio import AsyncSession, async_sessionmaker

from . import __version__
from .models import Device

if TYPE_CHECKING:
    from .registry import Registry
    from .settings import Settings

log = logging.getLogger("budka.prusa")

MIN_INTERVAL_S = 10  # 6/min is the camera service's limit
MAX_INTERVAL_S = 3600
DEFAULT_INTERVAL_S = 30
MAX_JPEG = 1_000_000
TOKEN_RE = re.compile(r"^[A-Za-z0-9]{20}$")
BACKOFF_S = 120  # after 403 / 429 / 5xx


def clamp_interval(v: int) -> int:
    return max(MIN_INTERVAL_S, min(MAX_INTERVAL_S, int(v)))


def fingerprint(device_id: str) -> str:
    """Stable per board, 32 chars (16..64 allowed). Not a secret."""
    return hashlib.sha256(f"chytra-budka-prusa:{device_id}".encode()).hexdigest()[:32]


def valid_token(token: str) -> bool:
    return TOKEN_RE.match(token) is not None


def shrink(data: bytes) -> bytes:
    """Re-encode a frame over the 1 MB limit until it fits."""
    img = Image.open(io.BytesIO(data)).convert("RGB")
    q = 80
    while True:
        buf = io.BytesIO()
        img.save(buf, "JPEG", quality=q)
        out = buf.getvalue()
        if len(out) <= MAX_JPEG or q <= 30:
            return out
        q -= 10


class PrusaConnect:
    def __init__(
        self,
        settings: Settings,
        sessions: async_sessionmaker[AsyncSession],
        registry: Registry,
        client: httpx.AsyncClient | None = None,
    ) -> None:
        self.settings = settings
        self.sessions = sessions
        self.registry = registry
        self.client = client or httpx.AsyncClient(base_url=settings.prusa_base_url, timeout=20.0)
        self._latest: dict[str, bytes] = {}
        self._tasks: dict[str, asyncio.Task[None]] = {}
        self._next_ok: dict[str, float] = {}  # monotonic: earliest next send
        self._info_sent: set[str] = set()
        self.status: dict[str, dict[str, Any]] = {}  # per board, for the UI

    # --- config (DB) ---

    async def config(self, device_id: str) -> tuple[bool, int, bool]:
        """(enabled, interval_s, token_set)"""
        async with self.sessions() as s:
            d = await s.get(Device, device_id)
            if d is None:
                return False, DEFAULT_INTERVAL_S, False
            return (
                bool(d.prusa_enabled),
                clamp_interval(d.prusa_interval_s or DEFAULT_INTERVAL_S),
                bool(d.prusa_token),
            )

    async def _token(self, device_id: str) -> str | None:
        async with self.sessions() as s:
            d = await s.get(Device, device_id)
            t = d.prusa_token if d is not None else None
        return t if t and valid_token(t) else None

    def info(
        self, device_id: str, enabled: bool, interval_s: int, token_set: bool
    ) -> dict[str, Any]:
        st = self.status.get(device_id, {})
        return {
            "enabled": enabled,
            "interval_s": interval_s,
            "token_set": token_set,
            "last_ok": st.get("last_ok"),
            "last_error": st.get("last_error"),
        }

    def reset(self, device_id: str) -> None:
        """Settings changed: re-send camera-info, drop a backoff."""
        self._info_sent.discard(device_id)
        self._next_ok.pop(device_id, None)

    # --- the archiver's hook ---

    async def on_photo(self, device_id: str, data: bytes) -> None:
        enabled, interval, _ = await self.config(device_id)
        if not enabled:
            return
        self._latest[device_id] = data  # only the newest frame is worth sending
        task = self._tasks.get(device_id)
        if task is not None and not task.done():
            return
        delay = max(0.0, self._next_ok.get(device_id, 0.0) - time.monotonic())
        self._tasks[device_id] = asyncio.create_task(self._send_later(device_id, delay, interval))

    async def _send_later(self, device_id: str, delay: float, interval: int) -> None:
        if delay:
            await asyncio.sleep(delay)
        data = self._latest.pop(device_id, None)
        if data is None:
            return
        self._next_ok[device_id] = time.monotonic() + interval
        try:
            await self._send(device_id, data, interval)
        except Exception as e:  # never let a Connect problem reach the archiver
            self._fail(device_id, f"{type(e).__name__}: {e}")

    def _fail(self, device_id: str, msg: str, backoff: bool = False) -> None:
        self.status.setdefault(device_id, {})["last_error"] = msg
        log.warning("[%s] prusa connect: %s", device_id, msg)
        if backoff:
            self._next_ok[device_id] = time.monotonic() + BACKOFF_S

    async def _send(self, device_id: str, data: bytes, interval: int) -> None:
        token = await self._token(device_id)
        if token is None:
            self._fail(device_id, "no valid camera token for this board", True)
            return
        headers = {
            "User-Agent": f"ChytraBudka-manager/{__version__}",
            "Token": token,
            "Fingerprint": fingerprint(device_id),
        }
        if device_id not in self._info_sent:
            r = await self.client.put(
                "/v1/camera-info",
                json=self._camera_info(device_id, data, interval),
                headers=headers,
            )
            if r.status_code >= 300:
                self._fail(device_id, f"camera-info {r.status_code}", True)
                return
            self._info_sent.add(device_id)
        if len(data) > MAX_JPEG:
            data = shrink(data)
        r = await self.client.put(
            "/v1/snapshot", content=data, headers={**headers, "Content-Type": "image/jpeg"}
        )
        if r.status_code == 200:
            st = self.status.setdefault(device_id, {})
            st["last_ok"] = time.time()
            st["last_error"] = None
            return
        hint = {
            403: "access denied (wrong token, fingerprint, or the first call came >15 min after the camera was created)",
            413: "image over 1 MB",
            429: "rate limited",
            503: "service unavailable",
        }.get(r.status_code, "")
        if r.status_code == 403:
            self._info_sent.discard(device_id)
        self._fail(
            device_id,
            f"snapshot {r.status_code} {hint}".strip(),
            r.status_code in (403, 429, 500, 503),
        )

    def _camera_info(self, device_id: str, data: bytes, interval: int) -> dict[str, Any]:
        try:
            w, h = Image.open(io.BytesIO(data)).size
        except Exception:
            w, h = 800, 600
        dev = self.registry.devices.get(device_id)
        fw = str(((dev.fw if dev else None) or {}).get("version") or "unknown")[:16]
        name = ((dev.name if dev else None) or device_id)[:32]
        scheme = "TEN_SEC" if interval <= 10 else "THIRTY_SEC" if interval <= 30 else "SIXTY_SEC"
        return {
            "config": {
                "name": name,
                "trigger_scheme": scheme,
                "resolution": {"width": w, "height": h},
            },
            "device": {
                "type": "ESP32",
                "firmware_version": fw,
                "hardware_version": "ESP32-S3",
                "manufacturer": "Chytra Budka",
                "model": device_id,
            },
        }
