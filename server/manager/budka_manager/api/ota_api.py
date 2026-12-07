"""OTA upload API — the curl target that replaces ota_upload.sh's rsync leg.

POST /api/v1/ota/upload   Authorization: Bearer <CB_OTA_TOKEN>
  multipart/form-data: bin=@chytra-budka.bin  manifest=@version.json
                       [elf=@chytra-budka.elf]   (kept gzip'd, see /elf)
  200 {app, version, sha256, size[, elf_sha256]}
  401/403 auth, 422 manifest/bin mismatch

POST /api/v1/ota/elf      Authorization: Bearer <CB_OTA_TOKEN>
  multipart/form-data: elf=@chytra-budka.elf [version=v0.19.18] — the build's debug ELF, stored as
  <ota>/elf/<sha256>.elf.gz so the coredump collector can decode a dump (#214)
  200 {sha256}

GET /api/v1/ota/device-auth   nginx auth_request for the /ota/ download
  X-Original-URI / X-Original-Method: the request nginx is guarding
  204 + X-CB-Device   the board's CB-Sig checks out (budka_manager.devauth)
  401                 it does not
"""

from __future__ import annotations

import hmac
import logging
from dataclasses import asdict
from typing import Annotated
from urllib.parse import urlsplit

from fastapi import APIRouter, Form, Header, HTTPException, Request, Response, UploadFile

from .. import devauth, ota, ota_prune
from ..settings import get_settings

router = APIRouter(prefix="/api/v1/ota")
log = logging.getLogger(__name__)


def _check_token(authorization: str | None) -> None:
    settings = get_settings()
    token = settings.read_token(settings.ota_token_file)
    if token is None:
        raise HTTPException(status_code=503, detail="upload token not configured")
    if authorization is None or not authorization.startswith("Bearer "):
        raise HTTPException(status_code=401, detail="missing bearer token")
    if not hmac.compare_digest(authorization.removeprefix("Bearer ").strip(), token):
        raise HTTPException(status_code=403, detail="bad token")


@router.post("/upload")
async def upload(
    bin: UploadFile,
    manifest: UploadFile,
    request: Request,
    elf: UploadFile | None = None,
    authorization: str | None = Header(default=None),
):
    _check_token(authorization)
    bin_data = await bin.read()
    manifest_raw = await manifest.read()
    elf_data = await elf.read() if elf is not None else None
    ota_dir = get_settings().ota_dir
    try:
        if elf_data is not None:  # validate before the bin goes live
            elf_sha = ota.store_elf(
                ota_dir, elf_data, ota.parse_manifest(manifest_raw).get("version")
            )
        result = ota.publish(ota_dir, bin_data, manifest_raw)
    except ota.OtaError as e:
        raise HTTPException(status_code=422, detail=str(e)) from e
    out = asdict(result)
    if elf_data is not None:
        out["elf_sha256"] = elf_sha
    await ota_prune.run(request.app.state)  # old builds and their ELFs go (never fails the upload)
    return out


@router.post("/elf")
async def upload_elf(
    elf: UploadFile,
    version: Annotated[str | None, Form()] = None,
    authorization: str | None = Header(default=None),
):
    _check_token(authorization)
    try:
        return {"sha256": ota.store_elf(get_settings().ota_dir, await elf.read(), version)}
    except ota.OtaError as e:
        raise HTTPException(status_code=422, detail=str(e)) from e


@router.get("/manifest/{app}")
async def manifest(app: str):
    try:
        current = ota.current_manifest(get_settings().ota_dir, app)
    except ota.OtaError as e:
        raise HTTPException(status_code=422, detail=str(e)) from e
    if current is None:
        raise HTTPException(status_code=404, detail="no published manifest")
    return current


@router.get("/device-auth")
async def device_auth(
    request: Request,
    x_original_uri: str = Header(default=""),
    x_original_method: str = Header(default="GET"),
) -> Response:
    service = request.app.state.enroll_service
    if service is None:
        return Response(status_code=503)
    path = urlsplit(x_original_uri).path
    try:
        device = devauth.verify(
            request.headers, x_original_method, path, [b.cert for b in service.cas]
        )
    except devauth.DevAuthError as e:
        log.warning("OTA CB-Sig rejected for %s: %s", path, e)
        return Response(status_code=401)
    return Response(status_code=204, headers={"X-CB-Device": device})
