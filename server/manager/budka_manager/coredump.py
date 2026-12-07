"""Automatic coredump collector (#214).

A board that crashed keeps its dump in flash and says so on the retained
diag/boot (`coredump:true`, `coredump_sha`, `coredump_bytes`, `coredump_crc`).
The manager then:

  1. asks the board to push it: cmd/coredump {"send":true}. The board POSTs
     the raw dump to /ingest/<id>/coredump (CB-Sig, like the video push) — the
     manager never needs a route into the board's LAN, nor its web login;
  2. finds the ELF of the build that wrote it (sha prefix → /ota/elf, see
     ota.store_elf) and decodes it (coredump_decode: esp-coredump + gdb);
  3. reports it: a GlitchTip event with the decoded frames, and the row in
     `coredumps` that the board's page shows;
  4. erases the dump on the board (cmd/coredump {"erase":true}) — only after
     the decode AND the report succeeded. Anything else keeps the dump on the
     board and says why.

The raw dump holds secrets (WiFi PSK, web password, TLS keys, the DSN): it
lives in a 0600 temp file during the decode and is deleted right after, and
only task / reason / frames leave the decoder (coredump_decode.Decoded).
"""

from __future__ import annotations

import asyncio
import gzip
import json
import logging
import os
import tempfile
import time
import uuid
from collections.abc import Awaitable, Callable
from datetime import UTC, datetime
from pathlib import Path
from typing import TYPE_CHECKING, Any
from urllib.parse import urlsplit

import httpx
from sqlalchemy import select

from . import coredump_decode as cd
from . import ota
from .models import CoreDump, utcnow

if TYPE_CHECKING:
    from sqlalchemy.ext.asyncio import async_sessionmaker

    from .mqtt.client import MqttService
    from .registry import Registry
    from .settings import Settings

log = logging.getLogger("budka.coredump")

MAX_DUMP_BYTES = 64 * 1024  # ingest limit; today's dumps are 13–41 KB
RESEND_AFTER_S = 600.0  # a "requested" dump the board never delivered is asked for again
# status → seconds before a repeated diag/boot asks again (None = never again)
RETRY_AFTER_S: dict[str, float | None] = {
    "requested": RESEND_AFTER_S,
    "report-failed": RESEND_AFTER_S,
    "not-reported": 3600.0,  # a DSN may have been configured since
    "undecodable": 3600.0,  # the ELF may have been uploaded since
    "erase-pending": None,
    "erased": None,
}


class CollectError(Exception):
    """A step failed; the message is the one-line reason shown on the board's page."""

    def __init__(self, status: str, detail: str) -> None:
        super().__init__(detail)
        self.status = status
        self.detail = detail


Decoder = Callable[[bytes, Path, str], Awaitable[cd.Decoded]]
Reporter = Callable[[str, cd.Decoded, dict[str, Any]], Awaitable[str]]


async def gdb_decode(raw: bytes, elf_gz: Path, gdb: str) -> cd.Decoded:
    """The real decoder: unpack the ELF, write the dump to a 0600 temp file,
    run esp-coredump in a thread, delete both."""

    def run() -> cd.Decoded:
        with tempfile.TemporaryDirectory(prefix="cb-coredump-") as tmp:
            core, elf = Path(tmp) / "dump.core", Path(tmp) / "app.elf"
            fd = os.open(core, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "wb") as f:
                f.write(raw)
            elf.write_bytes(gzip.decompress(elf_gz.read_bytes()))
            return cd.decode(core, elf, timeout=120, gdb=gdb)

    return await asyncio.to_thread(run)


def parse_dsn(dsn: str) -> tuple[str, str]:
    """`https://<key>@host/<project>` → (envelope url, public key)."""
    u = urlsplit(dsn.strip())
    if not (u.scheme and u.hostname and u.username and u.path.strip("/")):
        raise ValueError("unusable DSN")
    port = f":{u.port}" if u.port else ""
    return f"{u.scheme}://{u.hostname}{port}/api/{u.path.strip('/')}/envelope/", u.username


def build_event(
    device_id: str, d: cd.Decoded, meta: dict[str, Any], event_id: str, now: float
) -> dict[str, Any]:
    """The GlitchTip event: frames only (oldest first, as the protocol wants)."""
    frames = [
        {
            "function": f.fn,
            "filename": f.file or "?",
            "lineno": f.line or None,
            "instruction_addr": f.addr or None,
        }
        for f in reversed(d.frames)
    ]
    return {
        "event_id": event_id,
        "timestamp": datetime.fromtimestamp(now, UTC).strftime("%Y-%m-%dT%H:%M:%S"),
        "platform": "c",
        "level": "fatal",
        "logger": "coredump",
        "server_name": device_id,
        "release": meta.get("release") or "",
        "tags": {
            "coredump_sha": meta.get("sha", ""),
            "task": d.task,
            "source": "manager",
            "excvaddr": d.excvaddr,
        },
        "fingerprint": cd.fingerprint(d),
        "exception": {
            "values": [
                {
                    "type": d.reason or "crash",
                    "value": cd.summary(d),
                    "stacktrace": {"frames": frames},
                }
            ]
        },
    }


class GlitchTipReporter:
    """One httpx POST to the envelope endpoint; no SDK. The DSN is read from a
    secret file at each report and is never logged."""

    def __init__(self, settings: Settings, client: httpx.AsyncClient | None = None) -> None:
        self.settings = settings
        self.client = client

    def configured(self) -> bool:
        return self.settings.read_token(self.settings.glitchtip_dsn_file) is not None

    async def __call__(self, device_id: str, d: cd.Decoded, meta: dict[str, Any]) -> str:
        dsn = self.settings.read_token(self.settings.glitchtip_dsn_file)
        if dsn is None:
            raise CollectError("not-reported", "no GlitchTip DSN configured")
        try:
            url, key = parse_dsn(dsn)
        except ValueError as e:
            raise CollectError("report-failed", "the GlitchTip DSN is unusable") from e
        event_id = uuid.uuid4().hex
        event = build_event(device_id, d, meta, event_id, time.time())
        body = "\n".join(
            [json.dumps({"event_id": event_id}), json.dumps({"type": "event"}), json.dumps(event)]
        )
        headers = {
            "X-Sentry-Auth": f"Sentry sentry_version=7, sentry_client=cb-manager/1, sentry_key={key}",
            "Content-Type": "application/x-sentry-envelope",
        }
        client = self.client or httpx.AsyncClient(timeout=15)
        try:
            r = await client.post(url, content=body, headers=headers)
        except httpx.HTTPError as e:
            raise CollectError("report-failed", f"GlitchTip unreachable: {type(e).__name__}") from e
        finally:
            if self.client is None:
                await client.aclose()
        if r.status_code >= 300:
            raise CollectError("report-failed", f"GlitchTip answered {r.status_code}")
        return event_id


class CoreDumpCollector:
    def __init__(
        self,
        settings: Settings,
        registry: Registry,
        mqtt: MqttService,
        sessions: async_sessionmaker,
        decoder: Decoder | None = None,
        reporter: Reporter | None = None,
    ) -> None:
        self.settings = settings
        self.registry = registry
        self.mqtt = mqtt
        self.sessions = sessions
        self.decoder = decoder or self._default_decode
        self.reporter = reporter or GlitchTipReporter(settings)
        self._busy: set[str] = set()
        self._tasks: set[asyncio.Task[None]] = set()

    def reporter_configured(self) -> bool:
        configured = getattr(self.reporter, "configured", None)
        return bool(configured()) if callable(configured) else True

    async def _default_decode(self, raw: bytes, elf_gz: Path, gdb: str) -> cd.Decoded:
        return await gdb_decode(raw, elf_gz, gdb)

    # ---- 1. a board says it holds a dump --------------------------------

    @staticmethod
    def identity(boot: dict[str, Any] | None) -> tuple[str, int, str] | None:
        """(sha, bytes, crc) of the dump diag/boot announces; None = no dump.
        coredump_crc is newer firmware; an older board has none ("")."""
        if not boot or boot.get("coredump") is not True:
            return None
        sha = str(boot.get("coredump_sha") or "")
        try:
            size = int(boot.get("coredump_bytes") or 0)
        except (TypeError, ValueError):
            size = 0
        return (sha, size, str(boot.get("coredump_crc") or "")) if sha and size > 0 else None

    def on_boot(self, device_id: str) -> None:
        """A diag/boot arrived: ask for a new dump, or close a pending erase."""
        self.check(device_id)
        t = asyncio.create_task(self.confirm_erased(device_id), name=f"coredump-erased-{device_id}")
        self._tasks.add(t)
        t.add_done_callback(self._tasks.discard)

    def check(self, device_id: str) -> None:
        """From the MQTT router on a diag/boot — must not block it."""
        if not self.settings.coredump_auto or device_id in self.settings.coredump_skip_set:
            return
        dev = self.registry.devices.get(device_id)
        ident = self.identity(dev.boot if dev else None)
        if ident is None or device_id in self._busy:
            return
        self._busy.add(device_id)
        task = asyncio.create_task(self._request(device_id, ident), name=f"coredump-{device_id}")
        self._tasks.add(task)
        task.add_done_callback(self._tasks.discard)

    async def _row(self, session, device_id: str, ident: tuple[str, int, str]) -> CoreDump | None:
        sha, size, crc = ident
        return await session.scalar(
            select(CoreDump).where(
                CoreDump.device_id == device_id,
                CoreDump.sha == sha,
                CoreDump.size == size,
                CoreDump.crc == crc,
            )
        )

    async def _request(self, device_id: str, ident: tuple[str, int, str]) -> None:
        try:
            async with self.sessions() as session:
                row = await self._row(session, device_id, ident)
                if row is not None:
                    wait = RETRY_AFTER_S.get(row.status, RESEND_AFTER_S)
                    if wait is None or (utcnow() - row.updated_at).total_seconds() < wait:
                        return
                else:
                    row = CoreDump(device_id=device_id, sha=ident[0], size=ident[1], crc=ident[2])
                    session.add(row)
                row.status, row.detail, row.updated_at = (
                    "requested",
                    "asked the board to send it",
                    utcnow(),
                )
                await session.commit()
            await self.mqtt.publish_raw(device_id, "coredump", b'{"send":true}')
            log.info(
                "[%s] coredump %s (%d B): asked the board to send it", device_id, ident[0], ident[1]
            )
        except Exception:
            log.exception("[%s] coredump request failed", device_id)
        finally:
            self._busy.discard(device_id)

    # ---- 2. the board pushed it -----------------------------------------

    def accept(self, device_id: str, sha: str, crc: str, raw: bytes) -> None:
        """received() as a background task (the ingest answers before the decode)."""
        if device_id in self.settings.coredump_skip_set:
            return  # a bench's own test dump: its HIL test handles send/erase itself
        task = asyncio.create_task(
            self.received(device_id, sha, crc, raw), name=f"coredump-recv-{device_id}"
        )
        self._tasks.add(task)
        task.add_done_callback(self._tasks.discard)

    async def received(self, device_id: str, sha: str, crc: str, raw: bytes) -> CoreDump:
        """Called by the ingest handler once the body is in memory. Never
        raises for a decode/report problem — that becomes the row's status."""
        dev = self.registry.devices.get(device_id)
        ident = self.identity(dev.boot if dev else None) or (sha, len(raw), crc)
        async with self.sessions() as session:
            row = await self._row(session, device_id, ident)
            if row is None:
                row = CoreDump(device_id=device_id, sha=ident[0], size=ident[1], crc=ident[2])
                session.add(row)
            try:
                await self._process(device_id, dev.boot if dev else {}, row, raw)
            except CollectError as e:
                row.status, row.detail = e.status, e.detail
                log.warning("[%s] coredump %s: %s — %s", device_id, ident[0], e.status, e.detail)
            row.updated_at = utcnow()
            await session.commit()
            await session.refresh(row)
            return row

    async def _process(
        self, device_id: str, boot: dict[str, Any] | None, row: CoreDump, raw: bytes
    ) -> None:
        boot = boot or {}
        elf = ota.find_elf(self.settings.ota_dir, row.sha)
        if elf is None:
            raise CollectError(
                "undecodable", f"ELF for {row.sha} is missing (dump kept on the board)"
            )
        try:
            d = await self.decoder(raw, elf, self.settings.coredump_gdb)
        except Exception as e:  # the decoder must not take the manager down
            raise CollectError("undecodable", f"decoder crashed: {type(e).__name__}") from e
        if not d.ok:
            raise CollectError("undecodable", d.reason or "no backtrace")
        row.task = d.task
        row.reason = d.reason + (f" (EXCVADDR {d.excvaddr})" if d.excvaddr else "")
        row.frames = json.dumps(
            [{"fn": f.fn, "file": f.file, "line": f.line, "addr": f.addr} for f in d.frames]
        )
        row.fingerprint = json.dumps(cd.fingerprint(d))
        this_build = boot.get("coredump_this_build") is True
        row.release = str(boot.get("version") or "") if this_build else f"sha:{row.sha}"
        row.event_id = await self.reporter(device_id, d, {"release": row.release, "sha": row.sha})
        # decoded AND reported — only now may the board forget it
        await self.mqtt.publish_raw(device_id, "coredump", b'{"erase":true}')
        row.status, row.detail = (
            "erase-pending",
            "reported; waiting for the board to confirm the erase",
        )

    # ---- 3. the board confirms the erase --------------------------------

    async def confirm_erased(self, device_id: str) -> None:
        """diag/boot now says coredump:false: close the pending rows."""
        dev = self.registry.devices.get(device_id)
        if dev is None or not dev.boot or dev.boot.get("coredump") is not False:
            return
        async with self.sessions() as session:
            rows = await session.scalars(
                select(CoreDump).where(
                    CoreDump.device_id == device_id, CoreDump.status == "erase-pending"
                )
            )
            for row in rows:
                row.status, row.detail, row.updated_at = (
                    "erased",
                    "reported; the board's copy is erased",
                    utcnow(),
                )
            await session.commit()
