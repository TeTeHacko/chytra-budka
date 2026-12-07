"""#67 live video: push parser, hub fan-out + cmd/stream TTL, ingest auth."""

from __future__ import annotations

import asyncio
import json
from types import SimpleNamespace

import httpx
import pytest
from budka_manager import devauth, stream
from budka_manager.api import stream_api
from budka_manager.registry import Registry
from budka_manager.stream import MjpegError, MjpegParser, StreamHub
from fastapi import FastAPI

DEV = "cb-0a1b2c"
JPEG = b"\xff\xd8" + b"x" * 100 + b"\xff\xd9"


def part(jpeg: bytes) -> bytes:
    head = f"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: {len(jpeg)}\r\n\r\n"
    return head.encode() + jpeg + b"\r\n"


def test_parser_handles_arbitrary_chunking():
    body = part(JPEG) + part(JPEG[::-1][:-2] + b"\xff\xd9") + part(JPEG)
    for size in (1, 7, 64, len(body)):
        p = MjpegParser()
        frames = []
        for i in range(0, len(body), size):
            frames += p.feed(body[i : i + size])
        assert frames == [JPEG, JPEG]  # the non-JPEG part is dropped


@pytest.mark.parametrize(
    "bad",
    [
        b"--frame\r\nContent-Type: image/jpeg\r\n\r\n",  # no length
        b"--frame\r\nContent-Length: 99999999\r\n\r\n",  # too big
        b"x" * 2000,  # no header end
    ],
)
def test_parser_rejects_garbage(bad):
    with pytest.raises(MjpegError):
        MjpegParser().feed(bad)


@pytest.fixture
def fast(monkeypatch):
    monkeypatch.setattr(stream, "GRACE_S", 0.2)


async def test_viewer_turns_the_push_on_and_off(fast):
    sent: list[tuple[str, str, dict]] = []

    async def publish_raw(device_id, cmd, payload):
        sent.append((device_id, cmd, json.loads(payload)))

    hub = StreamHub(SimpleNamespace(publish_raw=publish_raw))

    async def board():
        while not sent:
            await asyncio.sleep(0.01)

        async def chunks():
            for _ in range(3):
                yield part(JPEG)
                await asyncio.sleep(0.01)

        return await hub.ingest(DEV, chunks())

    pusher = asyncio.create_task(board())
    got = []
    async for frame in hub.watch(DEV, first_frame_timeout=2.0):
        got.append(frame)
        if len(got) == 2:
            break
    assert got == [JPEG, JPEG]
    assert sent[0] == (DEV, "stream", {"on": True, "ttl": stream.TTL_S})
    assert await pusher == 3
    for _ in range(40):  # GRACE_S after the last viewer → off
        if sent[-1][2] == {"on": False}:
            break
        await asyncio.sleep(0.1)
    assert sent[-1] == (DEV, "stream", {"on": False})
    assert hub.status(DEV)["viewers"] == 0


@pytest.fixture
async def client(monkeypatch):
    app = FastAPI()
    app.include_router(stream_api.ingest_router)
    registry = Registry()
    registry.device(DEV)
    app.state.registry = registry
    app.state.enroll_service = SimpleNamespace(cas=[])
    fed: list[bytes] = []

    async def ingest(device_id, chunks):
        async for c in chunks:
            fed.append(c)
        return 1

    app.state.stream = SimpleNamespace(ingest=ingest)
    who = {"cn": DEV}

    def verify(headers, method, path, cas):
        if headers.get("authorization") != "CB-Sig ok":
            raise devauth.DevAuthError("nope")
        assert (method, path) == ("POST", f"/ingest/{DEV}")
        return who["cn"]

    monkeypatch.setattr(devauth, "verify", verify)
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        yield SimpleNamespace(post=c.post, fed=fed, who=who)


async def test_ingest_requires_the_boards_own_signature(client):
    assert (await client.post(f"/ingest/{DEV}", content=part(JPEG))).status_code == 401
    client.who["cn"] = "cb-ffffff"  # a valid board pushing as another one
    r = await client.post(
        f"/ingest/{DEV}", content=part(JPEG), headers={"Authorization": "CB-Sig ok"}
    )
    assert r.status_code == 403 and client.fed == []
    client.who["cn"] = "cb-ffffff.home.example"  # another board, domain-qualified CN
    r = await client.post(
        f"/ingest/{DEV}", content=part(JPEG), headers={"Authorization": "CB-Sig ok"}
    )
    assert r.status_code == 403
    client.who["cn"] = f"{DEV}.home.example"  # the bench's real CN shape — must pass
    r = await client.post(
        f"/ingest/{DEV}", content=part(JPEG), headers={"Authorization": "CB-Sig ok"}
    )
    assert r.status_code == 204
    client.fed.clear()
    client.who["cn"] = DEV
    r = await client.post(
        f"/ingest/{DEV}", content=part(JPEG), headers={"Authorization": "CB-Sig ok"}
    )
    assert r.status_code == 204 and b"".join(client.fed) == part(JPEG)


async def test_a_viewer_session_is_capped(monkeypatch):
    """#201: a tab left on Live must not keep the board pushing for ever."""
    sent: list[dict] = []

    async def publish_raw(device_id, cmd, payload):
        sent.append(json.loads(payload))

    monkeypatch.setattr(stream, "MAX_VIEW_S", 0.3)
    hub = StreamHub(SimpleNamespace(publish_raw=publish_raw))

    async def board():  # a healthy, endless push
        async def chunks():
            while True:
                yield part(JPEG)
                await asyncio.sleep(0.02)

        await hub.ingest(DEV, chunks())

    pusher = asyncio.create_task(board())
    n = 0
    async for _ in hub.watch(DEV, first_frame_timeout=2.0):
        n += 1
    assert n > 0  # the generator ended by itself although frames kept coming
    pusher.cancel()
    assert hub.status(DEV)["viewers"] == 0
