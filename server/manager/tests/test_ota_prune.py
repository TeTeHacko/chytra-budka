"""Old builds must not pile up on the OTA volume (#214 housekeeping)."""

from __future__ import annotations

import json
from pathlib import Path

from budka_manager import ota, ota_prune

APP = "chytra-budka"


def archive(ota_dir: Path, versions: list[str], current: str) -> None:
    app = ota_dir / APP
    for v in versions:
        d = app / "archive" / v
        d.mkdir(parents=True)
        (d / f"{APP}.bin").write_bytes(b"bin")
    (app / "version.json").write_text(json.dumps({"app": APP, "version": current}))


def elfs(ota_dir: Path, versions: dict[str, str | None]) -> dict[str, str]:
    """version → sha for ELFs stored with that version (None = stored without)."""
    out = {}
    for i, (name, ver) in enumerate(versions.items()):
        sha = ota.store_elf(ota_dir, b"\x7fELF" + name.encode() + bytes([i]), ver)
        out[name] = sha
    return out


def vs(n: int) -> list[str]:
    return [f"v0.19.{i}" for i in range(n)]


def have(ota_dir: Path) -> set[str]:
    return {d.name for d in (ota_dir / APP / "archive").iterdir()}


def test_archive_keeps_the_newest_ten_and_the_boundary(tmp_path):
    archive(tmp_path, vs(13), current="v0.19.12")
    removed = ota_prune.prune(tmp_path)
    assert have(tmp_path) == set(vs(13)[3:])  # v0.19.3 … v0.19.12 = the newest 10
    assert len(removed) == 3
    # exactly ten: nothing goes
    archive_dir = tmp_path / APP / "archive"
    assert len(list(archive_dir.iterdir())) == 10 and ota_prune.prune(tmp_path) == []


def test_versions_sort_numerically_not_alphabetically(tmp_path):
    archive(tmp_path, ["v0.19.9", "v0.19.10", "v0.19.100", *vs(8)[:7]], current="v0.19.100")
    ota_prune.prune(tmp_path, keep=3)
    assert have(tmp_path) == {"v0.19.100", "v0.19.10", "v0.19.9"}


def test_archive_never_drops_the_published_or_a_running_version(tmp_path):
    archive(tmp_path, vs(15), current="v0.19.0")  # the oldest is the published one
    ota_prune.prune(tmp_path, running_versions={"v0.19.1"})
    kept = have(tmp_path)
    assert {"v0.19.0", "v0.19.1"} <= kept and set(vs(15)[5:]) <= kept
    assert len(kept) == 12


def test_elf_store_keeps_newest_ten_plus_pins(tmp_path):
    shas = elfs(tmp_path, {f"v0.19.{i}": f"v0.19.{i}" for i in range(14)})
    pinned_board = shas["v0.19.1"]
    pinned_dump = shas["v0.19.2"]
    removed = ota_prune.prune(
        tmp_path,
        pinned_shas={pinned_board[:16], pinned_dump[:9]},  # a prefix is enough
    )
    left = {p.name.removesuffix(".elf.gz") for p in (tmp_path / "elf").glob("*.elf.gz")}
    expect = {shas[f"v0.19.{i}"] for i in range(4, 14)} | {pinned_board, pinned_dump}
    assert left == expect and len(removed) == 2  # v0.19.0 and v0.19.3 went
    # the sidecar goes with the ELF
    assert not (tmp_path / "elf" / f"{shas['v0.19.0']}.json").exists()


def test_elf_without_a_version_counts_as_oldest(tmp_path):
    shas = elfs(tmp_path, {**{f"v1.{i}": f"v1.{i}" for i in range(10)}, "nov": None})
    ota_prune.prune(tmp_path)
    assert not ota.elf_path(tmp_path, shas["nov"]).exists()
    assert all(ota.elf_path(tmp_path, shas[f"v1.{i}"]).exists() for i in range(10))
    # ...unless a board still needs it
    shas = elfs(tmp_path, {"nov2": None})
    ota_prune.prune(tmp_path, pinned_shas={shas["nov2"][:9]})
    assert ota.elf_path(tmp_path, shas["nov2"]).exists()


def test_a_second_run_removes_nothing(tmp_path):
    archive(tmp_path, vs(13), current="v0.19.12")
    elfs(tmp_path, {f"v0.19.{i}": f"v0.19.{i}" for i in range(13)})
    assert ota_prune.prune(tmp_path)
    assert ota_prune.prune(tmp_path) == []


def test_an_empty_or_missing_volume_is_fine(tmp_path):
    assert ota_prune.prune(tmp_path) == []
    assert ota_prune.prune(tmp_path / "nope") == []


async def test_pins_come_from_boards_and_unfinished_dumps(tmp_path, monkeypatch):
    from types import SimpleNamespace

    from budka_manager import db
    from budka_manager.models import Base, CoreDump
    from budka_manager.registry import Registry
    from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)
    monkeypatch.setattr(db, "session_factory", lambda: sessions)
    monkeypatch.setattr(ota_prune, "session_factory", lambda: sessions)
    async with sessions() as s:
        s.add(
            CoreDump(device_id="cb-0a1b2c", sha="aaaaaaaaa", size=1, crc="", status="undecodable")
        )
        s.add(CoreDump(device_id="cb-0a1b2c", sha="bbbbbbbbb", size=2, crc="", status="erased"))
        await s.commit()
    reg = Registry()
    reg.on_state(
        "cb-0a1b2c",
        "fw_version",
        json.dumps({"version": "v0.19.18", "sha": "CCCCCCCCCCCCCCCC"}).encode(),
    )
    reg.on_diag(
        "cb-0a1b2c", "boot", json.dumps({"coredump": True, "coredump_sha": "ddddddddd"}).encode()
    )
    versions, shas = await ota_prune.pins(SimpleNamespace(registry=reg))
    assert "v0.19.18" in versions
    assert shas == {"cccccccccccccccc", "ddddddddd", "aaaaaaaaa"}  # the erased row pins nothing
    await engine.dispose()
