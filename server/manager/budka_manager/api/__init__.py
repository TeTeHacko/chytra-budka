"""FastAPI app factory + lifespan (MQTT consumer, archiver tasks)."""

from __future__ import annotations

import asyncio
import contextlib
import logging
from datetime import UTC, datetime
from pathlib import Path

from fastapi import Depends, FastAPI
from fastapi.staticfiles import StaticFiles
from sqlalchemy import select

from .. import __version__, audit, ota_prune
from ..archiver import Archiver
from ..bus import Bus
from ..ca import CAConfig, load_cas
from ..coredump import CoreDumpCollector
from ..db import session_factory
from ..enrollment import EnrollmentService
from ..mcp_endpoint import mount as mount_mcp
from ..middleware import ApiMiddleware
from ..models import Device
from ..mqtt.client import MqttService
from ..principal import require_auth
from ..prusa import PrusaConnect
from ..registry import Registry
from ..settings import get_settings
from ..stream import StreamHub
from ..weblogin import AutoWebLogin
from . import (
    auth_api,
    devices,
    enroll,
    health,
    melodies_api,
    ota_api,
    photos_api,
    stream_api,
    tokens_api,
    ws,
)

log = logging.getLogger("budka.api")

SPA_DIST = Path(__file__).resolve().parent.parent.parent / "web" / "dist"


class SpaFiles(StaticFiles):
    """The SPA: index.html must be revalidated on every load (it names the
    hashed bundles and the favicon — a heuristically cached copy kept serving
    a removed /logo.svg), while the hashed /assets/* never change."""

    async def get_response(self, path, scope):
        resp = await super().get_response(path, scope)
        if path.startswith("assets/"):
            resp.headers["Cache-Control"] = "public, max-age=31536000, immutable"
        else:
            resp.headers["Cache-Control"] = "no-cache"
        return resp


async def _flush_last_active(registry, every: float = 60.0) -> None:
    """Persist each board's last live message (#199) so "last activity" and
    "offline · 3 min ago" survive a manager restart."""
    written: dict[str, float] = {}
    while True:
        await asyncio.sleep(every)
        try:
            async with session_factory()() as session:
                for did, dev in list(registry.devices.items()):
                    if not dev.last_active or written.get(did) == dev.last_active:
                        continue
                    row = await session.get(Device, did)
                    if row is None:
                        row = Device(device_id=did, approved=False)
                        session.add(row)
                    row.last_seen = datetime.fromtimestamp(dev.last_active, UTC).replace(
                        tzinfo=None
                    )
                    written[did] = dev.last_active
                await session.commit()
        except Exception:
            log.exception("last-active flush failed")


@contextlib.asynccontextmanager
async def _lifespan(app: FastAPI):
    settings = get_settings()
    bus = Bus()
    registry = Registry()
    archiver = Archiver(settings, bus, registry, session_factory())
    prusa = PrusaConnect(settings, session_factory(), registry)
    archiver.on_archived = prusa.on_photo
    mqtt = MqttService(settings, registry, bus, archiver)
    auto_login = AutoWebLogin(settings, registry, mqtt, session_factory())
    mqtt.on_presence = auto_login.check
    coredumps = CoreDumpCollector(settings, registry, mqtt, session_factory())
    log.info("glitchtip: %s", "configured" if coredumps.reporter_configured() else "not configured")
    mqtt.on_boot = coredumps.on_boot
    app.state.coredumps = coredumps
    app.state.bus = bus
    app.state.stream = StreamHub(mqtt, bus)
    app.state.registry = registry
    app.state.archiver = archiver
    app.state.prusa = prusa
    app.state.mqtt = mqtt

    # Friendly names + known devices survive restarts in the DB.
    async with session_factory()() as session:
        for row in (await session.scalars(select(Device))).all():
            dev = registry.device(row.device_id)
            dev.name = row.name
            dev.sort_order = row.sort_order
            dev.last_active = (
                row.last_seen.replace(tzinfo=UTC).timestamp() if row.last_seen else 0.0
            )

    await archiver.startup_scan()
    await archiver.restore_latest()
    await audit.prune()
    tasks = [
        asyncio.create_task(mqtt.run(), name="mqtt"),
        asyncio.create_task(archiver.retention_loop(), name="retention"),
        asyncio.create_task(_flush_last_active(registry), name="last-active"),
        asyncio.create_task(auto_login.sweep_loop(), name="weblogin-sweep"),
        asyncio.create_task(ota_prune.daily(app.state), name="ota-prune"),
    ]
    try:
        async with app.state.mcp.manager.run():  # the /mcp session manager's task group
            yield
    finally:
        for t in tasks:
            t.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)


def create_app() -> FastAPI:
    settings = get_settings()
    app = FastAPI(title="budka-manager", version=__version__, lifespan=_lifespan)

    if settings.enroll_mode == "https":
        ca_cfg = CAConfig(
            cert_path=settings.ca_cert_file,
            key_path=settings.ca_key_file,
            validity_days=settings.enroll_validity_days,
            permitted_suffixes=settings.enroll_suffix_tuple,
            extra=settings.ca_extra_pairs,
        )
        bundles = load_cas(ca_cfg)
        app.state.enroll_service = EnrollmentService(
            ca_cfg,
            bundles,
            max_per_hour=settings.enroll_max_per_hour,
            trusted_devices=settings.enroll_trusted_tuple,
        )
        for b in bundles:
            log.info(
                "enrollment CA loaded: %s (valid until %s)",
                b.name,
                b.cert.not_valid_after_utc.isoformat(),
            )
    else:
        app.state.enroll_service = None
        log.warning("enrollment disabled (CB_ENROLL_MODE=%s)", settings.enroll_mode)

    if settings.auth_mode == "off":
        log.warning("operator auth is OFF — development only")

    app.add_middleware(ApiMiddleware)

    # Unauthenticated / self-authenticating: health, device enrollment (CSR +
    # TOFU), OTA upload (bearer token), login endpoints.
    app.include_router(health.router)
    app.include_router(enroll.router)
    app.include_router(ota_api.router)
    app.include_router(auth_api.router)
    app.include_router(stream_api.ingest_router)  # CB-Sig: the board itself
    # Operator session required:
    operator = [Depends(require_auth)]
    app.include_router(devices.router, dependencies=operator)
    app.include_router(photos_api.router, dependencies=operator)
    app.include_router(stream_api.router, dependencies=operator)
    app.include_router(tokens_api.router, dependencies=operator)
    app.include_router(melodies_api.router, dependencies=operator)
    app.include_router(ws.router)  # WS checks the session cookie itself

    app.state.mcp = mount_mcp(app)  # streamable HTTP, bearer tokens only (#141)

    if SPA_DIST.is_dir():
        app.mount("/", SpaFiles(directory=SPA_DIST, html=True), name="spa")
    return app
