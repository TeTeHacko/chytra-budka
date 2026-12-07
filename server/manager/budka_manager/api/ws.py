"""WebSocket: pushes bus events (device patches, photos) to the SPA.

A token connection (Authorization header only) gets only its own devices'
events, and is closed (4401) once the token is revoked or has expired."""

from __future__ import annotations

import asyncio
import logging

from fastapi import APIRouter, HTTPException, WebSocket, WebSocketDisconnect

from .. import authz, tokens
from ..auth import check_session
from ..authz import Principal
from ..db import session_factory
from ..principal import bearer_principal
from ..settings import get_settings

log = logging.getLogger("budka.ws")

router = APIRouter()

RECHECK_S = 30.0


async def _authenticate(websocket: WebSocket) -> Principal | None:
    settings = get_settings()
    header = websocket.headers.get("authorization")
    if header is not None:  # the only credential considered, as for REST
        try:
            p = await bearer_principal(header, websocket.client.host if websocket.client else None)
            authz.authorize_op(p, "devices.list")
            return p
        except HTTPException:
            return None
    if settings.auth_mode == "off":
        return Principal(kind="session", subject="anonymous")
    sub = check_session(settings, websocket.cookies.get("budka_session"))
    return Principal(kind="session", subject=sub) if sub else None


@router.websocket("/api/ws")
async def ws(websocket: WebSocket):
    principal = await _authenticate(websocket)
    if principal is None:
        await websocket.close(code=4401)
        return
    await websocket.accept()
    bus = websocket.app.state.bus
    registry = websocket.app.state.registry
    await websocket.send_json(
        {
            "t": "hello",
            "devices": sorted(d for d in registry.devices if principal.sees(d)),
        }
    )
    loop = asyncio.get_running_loop()
    next_check = loop.time() + RECHECK_S
    try:
        async with bus.subscribe() as queue:
            while True:
                if principal.is_token and loop.time() >= next_check:
                    next_check = loop.time() + RECHECK_S
                    async with session_factory()() as s:
                        if not await tokens.is_live(s, principal.token_id or ""):
                            await websocket.close(code=4401)
                            return
                try:
                    ev = await asyncio.wait_for(queue.get(), timeout=RECHECK_S)
                except TimeoutError:
                    continue
                dev = ev.data.get("id")
                # an event without a device is never forwarded to a token
                if principal.is_token and (dev is None or not principal.sees(dev)):
                    continue
                await websocket.send_json({"t": ev.kind, **ev.data})
    except WebSocketDisconnect:
        pass
    except Exception:
        log.debug("ws closed", exc_info=True)
