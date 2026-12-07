"""Archiver dedup regression tests — exercising the real `_archive` write path.

Dedup must key on the JPEG bytes, never on the firmware's `seq`: seq restarts
at 1 on every boot, so a seq match is not evidence of a duplicate. A board that
rebooted, shot one frame (seq=1) and rebooted again had every later frame
silently dropped — observed on cb-005303 during the broker migration, which
reboots the board twice.
"""

from __future__ import annotations

import types
from pathlib import Path

import pytest
from budka_manager.archiver import Archiver


class _Session:
    """Enough of an AsyncSession for _archive: it only gets/adds/commits."""

    def __init__(self, store: dict) -> None:
        self._store = store

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc) -> bool:
        return False

    async def get(self, model, pk):
        return self._store.get(pk)

    def add(self, obj) -> None:
        pk = getattr(obj, "device_id", None)
        if type(obj).__name__ == "Device" and pk:
            self._store[pk] = obj

    async def commit(self) -> None: ...


@pytest.fixture
def archiver(tmp_path: Path):
    """A real Archiver with only persistence/fan-out stubbed out."""
    a = Archiver.__new__(Archiver)
    a.settings = types.SimpleNamespace(archive_root=tmp_path)  # type: ignore[assignment]
    a._last = {}
    devices: dict = {}
    a.sessions = lambda: _Session(devices)  # type: ignore[assignment]
    a.registry = types.SimpleNamespace(  # type: ignore[assignment]
        device=lambda _id: types.SimpleNamespace(latest_photo=None)
    )
    a.bus = types.SimpleNamespace(publish=lambda *args, **kw: None)  # type: ignore[assignment]
    return a


def _shots(root: Path, device_id: str) -> list[str]:
    return sorted(p.name for p in (root / device_id.removeprefix("cb-")).rglob("*.jpg"))


@pytest.fixture
def clock(monkeypatch: pytest.MonkeyPatch):
    """Advance the archiver's wall clock between shots.

    The filename carries HHMMSS, so two frames written inside the same second
    with the same seq would land on the same name. Real reboots are minutes
    apart; step the clock so the test reflects that rather than a collision
    that cannot occur in the field.
    """
    from datetime import datetime, timedelta

    import budka_manager.archiver as mod

    state = {"now": datetime(2026, 7, 27, 21, 30, 0)}

    class _DT(datetime):
        @classmethod
        def now(cls, tz=None):
            return state["now"]

    monkeypatch.setattr(mod, "datetime", _DT)
    return lambda minutes: state.__setitem__("now", state["now"] + timedelta(minutes=minutes))


async def test_same_seq_different_bytes_is_kept(archiver, clock, tmp_path: Path) -> None:
    """The regression: seq resets to 1 on reboot, but the frame is new."""
    await archiver._archive("cb-005303", b"first-frame", {"trigger": "pir"}, 1)
    clock(63)  # board rebooted an hour later; seq starts over at 1
    await archiver._archive("cb-005303", b"second-frame", {"trigger": "pir"}, 1)
    assert len(_shots(tmp_path, "cb-005303")) == 2


async def test_identical_bytes_are_deduped(archiver, tmp_path: Path) -> None:
    """A retained replay is byte-identical and must not be re-archived."""
    await archiver._archive("cb-005303", b"same-frame", {"trigger": "pir"}, 7)
    await archiver._archive("cb-005303", b"same-frame", {"trigger": "pir"}, 7)
    assert len(_shots(tmp_path, "cb-005303")) == 1


async def test_seq_going_backwards_is_kept(archiver, tmp_path: Path) -> None:
    """Post-reboot seq 27 → 1 is a new photo, not a duplicate."""
    await archiver._archive("cb-005305", b"before-reboot", {"trigger": "vad"}, 27)
    await archiver._archive("cb-005305", b"after-reboot", {"trigger": "vad"}, 1)
    assert len(_shots(tmp_path, "cb-005305")) == 2


async def test_dedup_is_per_device(archiver, tmp_path: Path) -> None:
    """Two boards may legitimately produce identical bytes."""
    await archiver._archive("cb-005303", b"frame", {"trigger": "pir"}, 1)
    await archiver._archive("cb-005304", b"frame", {"trigger": "pir"}, 1)
    assert len(_shots(tmp_path, "cb-005303")) == 1
    assert len(_shots(tmp_path, "cb-005304")) == 1


async def test_filename_contract(archiver, tmp_path: Path) -> None:
    """Downstream timelapse NAME_RE contract: HHMMSS_<seq>_<trigger>.jpg under <tail>/<day>."""
    import re

    await archiver._archive("cb-005303", b"frame", {"trigger": "pir"}, 3)
    day_dir = next((tmp_path / "005303").iterdir())
    assert re.fullmatch(r"\d{8}", day_dir.name)
    name = next(day_dir.iterdir()).name
    assert re.fullmatch(r"(\d{2})(\d{2})(\d{2})_3_pir\.jpg", name), name


async def test_latest_photo_and_its_caption_survive_a_restart(tmp_path):
    """#198: the caption strip (cap) must come back after a manager restart —
    the retained replay is dropped as a duplicate, so nothing else sets it."""
    import json

    from budka_manager.models import Base, Photo
    from budka_manager.registry import Registry
    from sqlalchemy.ext.asyncio import async_sessionmaker, create_async_engine

    engine = create_async_engine("sqlite+aiosqlite://")
    async with engine.begin() as conn:
        await conn.run_sync(Base.metadata.create_all)
    sessions = async_sessionmaker(engine, expire_on_commit=False)
    cap = "2026-11-08 22:41:25 · pir · -47 dBm · 997 hPa · AGC 32"
    async with sessions() as s:
        for seq, c in ((1, "old"), (2, cap)):
            s.add(
                Photo(
                    device_id="cb-0a1b2c",
                    seq=seq,
                    day="20261108",
                    rel_path=f"0a1b2c/20261108/22412{seq}_{seq}_pir.jpg",
                    size=10,
                    trigger="pir",
                    meta_json=json.dumps({"cap": c}),
                )
            )
        await s.commit()
    a = Archiver.__new__(Archiver)
    a.sessions = sessions  # type: ignore[assignment]
    a.registry = Registry()  # type: ignore[assignment]
    await a.restore_latest()
    lp = a.registry.devices["cb-0a1b2c"].latest_photo
    assert lp is not None and lp["cap"] == cap and lp["seq"] == 2
    assert lp["url"] == "/api/photos/0a1b2c/20261108/224122_2_pir.jpg"
    assert a.registry.devices["cb-0a1b2c"].summary()["latest_photo"]["cap"] == cap
    await engine.dispose()
