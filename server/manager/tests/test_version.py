"""GET /api/version — the running build (#128)."""

from __future__ import annotations

import httpx
from budka_manager.api import health
from budka_manager.settings import get_settings
from fastapi import FastAPI


async def _get(monkeypatch, **env):
    for k, v in env.items():
        monkeypatch.setenv(k, v)
    get_settings.cache_clear()
    app = FastAPI()
    app.include_router(health.router)
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        r = await c.get("/api/version")
    get_settings.cache_clear()
    return r


async def test_ci_build(monkeypatch):
    sha = "fecbaf8" + "0" * 33
    r = await _get(monkeypatch, CB_BUILD_SHA=sha, CB_BUILD_TIME="2026-11-04T09:30:40Z")
    assert r.status_code == 200
    assert r.json() == {
        "version": "0.1.0",
        "sha": sha,
        "short": "fecbaf8",
        "built": "2026-11-04T09:30:40Z",
    }


async def test_local_build_says_dev(monkeypatch):
    monkeypatch.delenv("CB_BUILD_SHA", raising=False)
    monkeypatch.delenv("CB_BUILD_TIME", raising=False)
    r = await _get(monkeypatch)
    assert r.json() == {"version": "0.1.0", "sha": "dev", "short": "dev", "built": None}
