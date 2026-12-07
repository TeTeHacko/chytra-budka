"""Live video over WAN (#67) — see budka_manager/stream.py.

POST /ingest/<device_id>              the board's MJPEG push (CB-Sig, own id only)
POST /ingest/<device_id>/coredump     the board's crash dump, on cmd/coredump send (#214)
GET  /api/devices/<id>/live.mjpg      operator viewer (multipart/x-mixed-replace)
GET  /api/devices/<id>/live           push/viewer status
"""

from __future__ import annotations

import logging

from fastapi import APIRouter, HTTPException, Request, Response
from fastapi.responses import JSONResponse, StreamingResponse

from .. import devauth
from ..ca import CSRRejected, device_id_from_cn
from ..coredump import MAX_DUMP_BYTES
from ..stream import MjpegError

log = logging.getLogger("budka.api.stream")

ingest_router = APIRouter()
router = APIRouter(prefix="/api")

BOUNDARY = "frame"


@ingest_router.post("/ingest/{device_id}")
async def ingest(device_id: str, request: Request) -> Response:
    service = request.app.state.enroll_service
    if service is None:
        return Response(status_code=503)
    path = request.url.path
    try:
        who = devauth.verify(request.headers, "POST", path, [b.cert for b in service.cas])
    except devauth.DevAuthError as e:
        log.warning("ingest CB-Sig rejected for %s: %s", path, e)
        # the reason goes back to the board (it reports it on state/stream):
        # skew, chain, signature — nothing secret
        return JSONResponse({"detail": str(e)}, status_code=401)
    # the leaf CN is "cb-xxxxxx" or "cb-xxxxxx.<domain>" (enrollment allows
    # both; the bench's is cb-ex01.lan) — compare the device id part
    try:
        board = device_id_from_cn(who)
    except CSRRejected:
        board = ""
    if board != device_id:
        log.warning("ingest: %s tried to push as %s", who, device_id)
        return JSONResponse({"detail": f"cert CN {who!r} may not push as {device_id!r}"},
                            status_code=403)
    hub = request.app.state.stream
    try:
        frames = await hub.ingest(device_id, request.stream())
    except MjpegError as e:
        log.warning("[%s] ingest: malformed push: %s", device_id, e)
        return Response(status_code=400)
    log.info("[%s] push ended after %d frames", device_id, frames)
    return Response(status_code=204)


@ingest_router.post("/ingest/{device_id}/coredump")
async def ingest_coredump(device_id: str, request: Request) -> Response:
    """A crash dump, raw, from the board that holds it (#214). Size-capped
    before it is read; kept in memory only until it is decoded."""
    service = request.app.state.enroll_service
    if service is None:
        return Response(status_code=503)
    path = request.url.path
    try:
        who = devauth.verify(request.headers, "POST", path, [b.cert for b in service.cas])
    except devauth.DevAuthError as e:
        log.warning("coredump CB-Sig rejected for %s: %s", path, e)
        return JSONResponse({"detail": str(e)}, status_code=401)
    try:
        board = device_id_from_cn(who)
    except CSRRejected:
        board = ""
    if board != device_id:
        log.warning("coredump: %s tried to push as %s", who, device_id)
        return JSONResponse({"detail": "cert does not match the device"}, status_code=403)
    try:
        declared = int(request.headers.get("content-length", ""))
    except ValueError:
        return Response(status_code=411)
    if not 0 < declared <= MAX_DUMP_BYTES:
        return Response(status_code=413)
    body = b""
    async for chunk in request.stream():
        body += chunk
        if len(body) > MAX_DUMP_BYTES:
            return Response(status_code=413)
    if len(body) != declared:
        return Response(status_code=400)
    sha = request.headers.get("x-coredump-sha", "").lower()
    dev = request.app.state.registry.devices.get(device_id)
    announced = str(((dev.boot if dev else None) or {}).get("coredump_sha") or "")
    if not sha or (announced and not announced.startswith(sha) and not sha.startswith(announced)):
        return JSONResponse({"detail": "sha does not match diag/boot"}, status_code=409)
    crc = request.headers.get("x-coredump-crc", "").lower()
    # the decode + report take a while and the board waits only so long for
    # the answer: take the dump, answer 202, work in the background
    request.app.state.coredumps.accept(device_id, sha, crc, body)
    return JSONResponse({"status": "accepted"}, status_code=202)


@router.get("/devices/{device_id}/live")
async def live_status(device_id: str, request: Request):
    if device_id not in request.app.state.registry.devices:
        raise HTTPException(404, "unknown device")
    return request.app.state.stream.status(device_id)


@router.get("/devices/{device_id}/live.mjpg")
async def live_mjpeg(device_id: str, request: Request):
    if device_id not in request.app.state.registry.devices:
        raise HTTPException(404, "unknown device")
    hub = request.app.state.stream

    async def parts():
        async for jpeg in hub.watch(device_id):
            if await request.is_disconnected():
                return
            yield (
                (
                    f"--{BOUNDARY}\r\nContent-Type: image/jpeg\r\n"
                    f"Content-Length: {len(jpeg)}\r\n\r\n"
                ).encode()
                + jpeg
                + b"\r\n"
            )

    return StreamingResponse(
        parts(),
        media_type=f"multipart/x-mixed-replace; boundary={BOUNDARY}",
        headers={"Cache-Control": "no-store", "X-Accel-Buffering": "no"},
    )
