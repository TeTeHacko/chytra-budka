"""AutoWebLogin: a board online without a web login gets one — its old one
back after a reset, else a random one — and nothing else is touched."""

from __future__ import annotations

import asyncio
import json
from types import SimpleNamespace

import pytest
from budka_manager.models import Base, Device
from budka_manager.registry import Registry
from budka_manager.weblogin import AutoWebLogin
from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

DEV = "cb-0a1b2c"


@pytest.fixture
async def env():
    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)
    registry = Registry()
    pushed: list[tuple[str, str | None, str | None]] = []
    board = {"answer": "set"}

    async def set_web_login(device_id, user, password):
        pushed.append((device_id, user, password))
        return {"status": board["answer"]}

    settings = SimpleNamespace(web_login_auto=True, web_login_skip_set=set())
    auto = AutoWebLogin(settings, registry, SimpleNamespace(set_web_login=set_web_login), sessions)

    def state(dev: str, availability: str, auth: str) -> None:
        registry.on_state(dev, "availability", availability.encode())
        registry.on_state(dev, "security", json.dumps({"auth": auth}).encode())

    async def settle() -> None:
        while auto._tasks:
            await asyncio.gather(*auto._tasks)

    async def stored(dev: str) -> tuple[str | None, str | None] | None:
        async with sessions() as s:
            d = await s.get(Device, dev)
            return (d.web_user, d.web_pass) if d else None

    yield SimpleNamespace(
        auto=auto,
        pushed=pushed,
        board=board,
        settings=settings,
        state=state,
        settle=settle,
        stored=stored,
        sessions=sessions,
    )
    await engine.dispose()


async def test_new_board_gets_a_random_login_stored_after_the_answer(env):
    env.state(DEV, "online", "off")
    env.auto.check(DEV)
    env.auto.check(DEV)  # a second trigger while busy does nothing
    await env.settle()
    assert len(env.pushed) == 1
    _, user, pw = env.pushed[0]
    assert user == "admin" and pw and len(pw) >= 20
    assert await env.stored(DEV) == ("admin", pw)


async def test_reset_right_after_a_set_is_handled_at_once(env):
    env.state(DEV, "online", "off")
    env.auto.check(DEV)
    await env.settle()
    env.state(DEV, "online", "custom")  # the board confirms
    env.auto.check(DEV)
    env.state(DEV, "online", "off")  # factory reset seconds later
    env.auto.check(DEV)
    await env.settle()
    assert len(env.pushed) == 2 and env.pushed[0] == env.pushed[1]


async def test_reset_board_gets_its_old_login_back(env):
    async with env.sessions() as s:
        s.add(Device(device_id=DEV, approved=False, web_user="ops", web_pass="kept-password-1"))
        await s.commit()
    env.state(DEV, "online", "off")
    env.auto.check(DEV)
    await env.settle()
    assert env.pushed == [(DEV, "ops", "kept-password-1")]


@pytest.mark.parametrize(
    "availability,auth,skip,enabled",
    [
        ("offline", "off", set(), True),  # retained replay of a board that is away
        ("online", "custom", set(), True),  # already has one
        ("online", "off", {DEV}, True),  # HIL bench
        ("online", "off", set(), False),  # feature off
    ],
)
async def test_left_alone(env, availability, auth, skip, enabled):
    env.settings.web_login_skip_set = skip
    env.settings.web_login_auto = enabled
    env.state(DEV, availability, auth)
    env.auto.check(DEV)
    await env.settle()
    assert env.pushed == []


async def test_refusal_stores_nothing_and_backs_off(env):
    env.board["answer"] = "error"
    env.state(DEV, "online", "default")
    env.auto.check(DEV)
    await env.settle()
    assert len(env.pushed) == 1
    assert await env.stored(DEV) is None
    env.auto.check(DEV)  # within the back-off
    await env.settle()
    assert len(env.pushed) == 1
