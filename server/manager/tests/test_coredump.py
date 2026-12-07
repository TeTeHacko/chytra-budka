"""The coredump collector (#214): ask → receive → ELF → decode → report → erase.
The erase goes out only after the decode AND the report succeeded."""

from __future__ import annotations

import asyncio
import json
from pathlib import Path
from types import SimpleNamespace

import httpx
import pytest
from budka_manager import coredump as cdm
from budka_manager import coredump_decode as dec
from budka_manager import ota
from budka_manager.models import Base, CoreDump
from budka_manager.registry import Registry
from sqlalchemy import select
from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

DEV = "cb-0a1b2c"
ELF = b"\x7fELF" + b"\x07" * 64
SHA = __import__("hashlib").sha256(ELF).hexdigest()[:9]
GOOD = dec.Decoded(
    ok=True,
    reason="LoadProhibitedCause",
    task="httpd",
    frames=[dec.Frame("photos_json_get", "/src/main/http_server.c", 2301, "0x42012345")],
)
SECRET = "hunter2-psk"


def boot(**kw):
    b = {
        "coredump": True,
        "coredump_sha": SHA,
        "coredump_bytes": 13000,
        "coredump_crc": "ab12",
        "version": "v0.19.18",
    }
    b.update(kw)
    return json.dumps(b).encode()


@pytest.fixture
async def env(tmp_path):
    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)
    registry = Registry()
    sent: list[bytes] = []

    async def publish_raw(device_id, cmd, payload):
        assert device_id == DEV and cmd == "coredump"
        sent.append(payload if isinstance(payload, bytes) else payload.encode())

    calls = {"decode": 0, "report": 0, "report_err": None, "decode_out": GOOD}
    reported: list[dict] = []

    async def decoder(raw, elf, gdb):
        calls["decode"] += 1
        out = calls["decode_out"]
        if isinstance(out, Exception):
            raise out
        return out

    async def reporter(device_id, d, meta):
        calls["report"] += 1
        if calls["report_err"]:
            raise calls["report_err"]
        reported.append(cdm.build_event(device_id, d, meta, "e" * 32, 0.0))
        return "e" * 32

    settings = SimpleNamespace(
        coredump_auto=True, ota_dir=tmp_path, coredump_gdb="", coredump_skip_set={"cb-bench1"}
    )
    col = cdm.CoreDumpCollector(
        settings, registry, SimpleNamespace(publish_raw=publish_raw), sessions, decoder, reporter
    )

    async def settle():
        while col._tasks:
            await asyncio.gather(*col._tasks)

    async def rows():
        async with sessions() as s:
            return list((await s.scalars(select(CoreDump))).all())

    yield SimpleNamespace(
        col=col,
        registry=registry,
        sent=sent,
        calls=calls,
        reported=reported,
        settle=settle,
        rows=rows,
        ota=tmp_path,
    )
    await engine.dispose()


def test_identity_needs_a_dump_with_sha_and_size():
    assert cdm.CoreDumpCollector.identity(json.loads(boot())) == (SHA, 13000, "ab12")
    assert cdm.CoreDumpCollector.identity({"coredump": False}) is None
    assert (
        cdm.CoreDumpCollector.identity({"coredump": True, "coredump_sha": SHA}) is None
    )  # no size
    assert cdm.CoreDumpCollector.identity({"coredump": True, "coredump_bytes": 5}) is None  # no sha
    # firmware without the crc field
    old = json.loads(boot())
    del old["coredump_crc"]
    assert cdm.CoreDumpCollector.identity(old) == (SHA, 13000, "")


async def test_a_dump_is_asked_for_once(env):
    env.registry.on_diag(DEV, "boot", boot())
    env.col.on_boot(DEV)
    await env.settle()
    assert env.sent == [b'{"send":true}']
    # a repeated diag/boot (same dump) does not ask again
    env.col.on_boot(DEV)
    await env.settle()
    assert len(env.sent) == 1
    assert [r.status for r in await env.rows()] == ["requested"]


async def test_no_dump_no_request(env):
    env.registry.on_diag(DEV, "boot", boot(coredump=False))
    env.col.on_boot(DEV)
    await env.settle()
    assert env.sent == [] and await env.rows() == []


async def test_decoded_and_reported_then_erased(env):
    ota.store_elf(env.ota, ELF)
    env.registry.on_diag(DEV, "boot", boot())
    row = await env.col.received(DEV, SHA, "ab12", b"raw-dump")
    assert row.status == "erase-pending" and row.task == "httpd" and row.event_id
    assert env.sent == [b'{"erase":true}']  # after decode + report
    assert json.loads(row.frames)[0]["fn"] == "photos_json_get"
    # the board confirms: diag/boot coredump:false
    env.registry.on_diag(DEV, "boot", boot(coredump=False))
    await env.col.confirm_erased(DEV)
    assert [r.status for r in await env.rows()] == ["erased"]


async def test_missing_elf_keeps_the_dump(env):
    env.registry.on_diag(DEV, "boot", boot())
    row = await env.col.received(DEV, SHA, "ab12", b"raw")
    assert row.status == "undecodable" and "ELF" in row.detail and SHA in row.detail
    assert env.sent == [] and env.calls["decode"] == 0


@pytest.mark.parametrize(
    "out", [dec.Decoded(ok=False, reason="esp-coredump rc 3: bad core"), RuntimeError("boom")]
)
async def test_decode_failure_keeps_the_dump(env, out):
    ota.store_elf(env.ota, ELF)
    env.calls["decode_out"] = out
    env.registry.on_diag(DEV, "boot", boot())
    row = await env.col.received(DEV, SHA, "ab12", b"raw")
    assert row.status == "undecodable"
    assert env.sent == [] and env.calls["report"] == 0


async def test_report_failure_keeps_the_dump(env):
    ota.store_elf(env.ota, ELF)
    env.calls["report_err"] = cdm.CollectError("report-failed", "GlitchTip answered 500")
    env.registry.on_diag(DEV, "boot", boot())
    row = await env.col.received(DEV, SHA, "ab12", b"raw")
    assert row.status == "report-failed" and "500" in row.detail
    assert env.sent == []  # not erased: nothing reported it


async def test_no_dsn_decodes_but_keeps_the_dump(tmp_path):
    s = SimpleNamespace(read_token=lambda p: None, glitchtip_dsn_file=tmp_path / "none")
    with pytest.raises(cdm.CollectError) as e:
        await cdm.GlitchTipReporter(s)(DEV, GOOD, {})
    assert e.value.status == "not-reported"


def test_the_event_has_frames_only_and_groups(env=None):
    d = dec.Decoded(
        ok=True,
        reason="LoadProhibitedCause",
        task="httpd",
        frames=[dec.Frame("a", "/s/a.c", 1, "0x1"), dec.Frame("b", "/s/b.c", 2, "0x2")],
    )
    ev = cdm.build_event(DEV, d, {"release": "v0.19.18", "sha": SHA}, "e" * 32, 0.0)
    assert ev["server_name"] == DEV and ev["release"] == "v0.19.18"
    assert ev["tags"]["source"] == "manager" and ev["tags"]["coredump_sha"] == SHA
    assert ev["fingerprint"] == ["coredump", "httpd", "a", "b"]
    frames = ev["exception"]["values"][0]["stacktrace"]["frames"]
    assert [f["function"] for f in frames] == ["b", "a"]  # oldest first
    assert SECRET not in json.dumps(ev)


async def test_glitchtip_envelope_is_posted_with_the_key(tmp_path):
    dsn = tmp_path / "dsn"
    dsn.write_text("https://abc123@gt.example.cz/7")
    seen = {}

    def handler(req: httpx.Request) -> httpx.Response:
        seen["url"], seen["auth"], seen["body"] = (
            str(req.url),
            req.headers["x-sentry-auth"],
            req.content.decode(),
        )
        return httpx.Response(200, json={})

    settings = SimpleNamespace(
        read_token=lambda p: Path(p).read_text().strip(), glitchtip_dsn_file=dsn
    )
    client = httpx.AsyncClient(transport=httpx.MockTransport(handler))
    eid = await cdm.GlitchTipReporter(settings, client)(DEV, GOOD, {"release": "v1", "sha": SHA})
    assert seen["url"] == "https://gt.example.cz/api/7/envelope/"
    assert "sentry_key=abc123" in seen["auth"] and eid in seen["body"]
    lines = seen["body"].split("\n")
    assert json.loads(lines[1]) == {"type": "event"}
    assert json.loads(lines[2])["server_name"] == DEV


async def test_glitchtip_error_is_a_report_failure(tmp_path):
    dsn = tmp_path / "dsn"
    dsn.write_text("https://k@gt.example.cz/7")
    client = httpx.AsyncClient(transport=httpx.MockTransport(lambda r: httpx.Response(503)))
    settings = SimpleNamespace(
        read_token=lambda p: Path(p).read_text().strip(), glitchtip_dsn_file=dsn
    )
    with pytest.raises(cdm.CollectError) as e:
        await cdm.GlitchTipReporter(settings, client)(DEV, GOOD, {})
    assert e.value.status == "report-failed" and "503" in e.value.detail
    assert "k@" not in e.value.detail  # the DSN never reaches a message


def test_parse_dsn_rejects_junk():
    assert cdm.parse_dsn("https://k@h.example/3") == ("https://h.example/api/3/envelope/", "k")
    for bad in ("", "nonsense", "https://h.example/3", "https://k@h.example"):
        with pytest.raises(ValueError):
            cdm.parse_dsn(bad)


# ---- the ingest route -------------------------------------------------------


async def _post(env, monkeypatch, body: bytes, who="cb-0a1b2c", sha=SHA, length=None):
    from budka_manager.api import stream_api
    from fastapi import FastAPI

    monkeypatch.setattr(stream_api.devauth, "verify", lambda *a, **k: who)
    app = FastAPI()
    app.include_router(stream_api.ingest_router)
    app.state.enroll_service = SimpleNamespace(cas=[])
    app.state.registry = env.registry
    app.state.coredumps = env.col
    headers = {"x-coredump-sha": sha, "x-coredump-crc": "ab12"}
    if length is not None:
        headers["content-length"] = str(length)
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t") as c:
        return await c.post(f"/ingest/{DEV}/coredump", content=body, headers=headers)


async def test_ingest_accepts_the_boards_own_dump(env, monkeypatch):
    ota.store_elf(env.ota, ELF)
    env.registry.on_diag(DEV, "boot", boot())
    r = await _post(env, monkeypatch, b"x" * 100)
    assert r.status_code == 202 and r.json()["status"] == "accepted"  # answered before the decode
    await env.settle()
    assert [x.status for x in await env.rows()] == ["erase-pending"]
    assert env.sent == [b'{"erase":true}']


async def test_ingest_refuses_another_boards_cert_a_big_body_and_a_wrong_sha(env, monkeypatch):
    env.registry.on_diag(DEV, "boot", boot())
    assert (await _post(env, monkeypatch, b"x", who="cb-ffffff")).status_code == 403
    assert (await _post(env, monkeypatch, b"x" * (cdm.MAX_DUMP_BYTES + 1))).status_code == 413
    assert (await _post(env, monkeypatch, b"x" * 10, sha="deadbeef0")).status_code == 409
    assert (await _post(env, monkeypatch, b"x" * 10, length=99)).status_code in (400, 413)
    assert env.sent == [] and await env.rows() == []


def test_detail_shows_decoded_facts_only():
    from budka_manager.api.devices import _coredump_json

    assert _coredump_json(None) is None
    row = CoreDump(
        device_id=DEV,
        sha=SHA,
        size=5,
        crc="",
        status="erased",
        detail="x",
        task="httpd",
        reason="LoadProhibitedCause",
        frames=json.dumps([{"fn": f"f{i}", "file": "", "line": 0, "addr": ""} for i in range(9)]),
        release="v1",
        event_id="e",
        updated_at=__import__("datetime").datetime(2026, 11, 11, 12, 0),
    )
    out = _coredump_json(row)
    assert (
        out["status"] == "erased"
        and len(out["frames"]) == 4
        and out["updated_at"].startswith("2026-11-11T12:00")
    )
    assert set(out) == {
        "status",
        "detail",
        "sha",
        "size",
        "task",
        "reason",
        "frames",
        "release",
        "event_id",
        "updated_at",
    }


async def test_bench_boards_are_left_alone(env):
    env.col.settings.coredump_skip_set = {DEV}
    env.registry.on_diag(DEV, "boot", boot())
    env.col.on_boot(DEV)
    env.col.accept(DEV, SHA, "ab12", b"raw")  # a HIL test's own POST: accepted, dropped
    await env.settle()
    assert env.sent == [] and await env.rows() == [] and env.calls["decode"] == 0
