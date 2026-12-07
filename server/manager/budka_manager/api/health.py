from __future__ import annotations

from fastapi import APIRouter, Request
from sqlalchemy import text

from .. import __version__
from ..db import session_factory
from ..settings import get_settings

router = APIRouter()


@router.get("/api/version")
async def version():
    """Which build runs (#128). Public, like /healthz: CI's smoke test checks
    that the deployed sha is this commit's. CB_BUILD_SHA / CB_BUILD_TIME come
    from the image (Dockerfile build args); a local run says "dev"."""
    s = get_settings()
    sha = s.build_sha.strip() or "dev"
    return {
        "version": __version__,
        "sha": sha,
        "short": sha[:7] if sha != "dev" else "dev",
        "built": s.build_time.strip() or None,
    }


@router.get("/healthz")
async def healthz(request: Request):
    async with session_factory()() as session:
        await session.execute(text("SELECT 1"))
    return {
        "status": "ok",
        "enroll": request.app.state.enroll_service is not None,
    }
