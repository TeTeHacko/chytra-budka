"""Password login: failures are counted per client address and back off (#143)."""

from __future__ import annotations

import httpx
import pytest
from budka_manager.api import auth_api
from budka_manager.ratelimit import FailLimiter
from budka_manager.settings import get_settings
from fastapi import FastAPI


def test_limiter_blocks_after_max_fails_and_recovers():
    now = [0.0]
    lim = FailLimiter(max_fails=3, window_s=60, clock=lambda: now[0])
    for _ in range(3):
        assert lim.retry_after("1.2.3.4") == 0
        lim.fail("1.2.3.4")
    assert lim.retry_after("1.2.3.4") > 0
    assert lim.retry_after("5.6.7.8") == 0  # per key
    now[0] = 61.0
    assert lim.retry_after("1.2.3.4") == 0
    lim.fail("1.2.3.4")
    lim.ok("1.2.3.4")
    assert lim.retry_after("1.2.3.4") == 0


def test_limiter_memory_is_bounded(monkeypatch):
    monkeypatch.setattr("budka_manager.ratelimit.MAX_KEYS", 10)
    lim = FailLimiter()
    for i in range(50):
        lim.fail(f"10.0.0.{i}")
    assert len(lim._fails) <= 10


@pytest.fixture
async def client(tmp_path, monkeypatch):
    pw = tmp_path / "pw"
    pw.write_text("right-horse")
    monkeypatch.setenv("CB_AUTH_MODE", "password")
    monkeypatch.setenv("CB_OPERATOR_PASSWORD_FILE", str(pw))
    monkeypatch.setenv("CB_SESSION_SECRET_FILE", str(tmp_path / "sec"))
    (tmp_path / "sec").write_text("s" * 32)
    get_settings.cache_clear()
    auth_api.login_limiter = FailLimiter()
    app = FastAPI()
    app.include_router(auth_api.router)
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        yield c
    get_settings.cache_clear()


async def test_login_backs_off_then_still_works_after_success(client):
    for _ in range(5):
        r = await client.post("/api/login", json={"password": "wrong"})
        assert r.status_code == 401
    r = await client.post("/api/login", json={"password": "wrong"})
    assert r.status_code == 429 and int(r.headers["retry-after"]) > 0
    # even the right password waits: the block is on the address
    r = await client.post("/api/login", json={"password": "right-horse"})
    assert r.status_code == 429


async def test_good_login_resets_the_count(client):
    for _ in range(4):
        await client.post("/api/login", json={"password": "wrong"})
    assert (await client.post("/api/login", json={"password": "right-horse"})).status_code == 200
    for _ in range(4):
        assert (await client.post("/api/login", json={"password": "wrong"})).status_code == 401
