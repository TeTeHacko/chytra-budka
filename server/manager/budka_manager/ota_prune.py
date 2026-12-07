"""Housekeeping for the OTA volume: old builds must not pile up (owner, #214).

  * <ota>/<app>/archive/<version>/  — kept for ota_rollback: the newest KEEP
    versions, the published one, and any version a board runs;
  * <ota>/elf/<sha256>.elf.gz       — the debug ELFs a coredump needs: the
    newest KEEP by release version (ELFs stored without a version count as
    oldest), any sha a board reports (running build or a pending dump) and any
    sha with an unfinished coredump row.

Runs after every upload and once a day; idempotent; logs what it removed.
"""

from __future__ import annotations

import asyncio
import json
import logging
import re
import shutil
from pathlib import Path
from typing import Any

from sqlalchemy import select

from .db import session_factory
from .models import CoreDump
from .ota import APP_RE

log = logging.getLogger("budka.ota.prune")

KEEP = 10
UNFINISHED_EXCLUDED = ("erased",)  # coredump rows in any other status still need their ELF


def version_key(v: str) -> tuple[int, ...]:
    """v0.19.18 → (0, 19, 18); anything without numbers sorts oldest."""
    nums = re.findall(r"\d+", v)
    return tuple(int(n) for n in nums) if nums else (-1,)


def prune(
    ota_dir: Path,
    *,
    running_versions: set[str] = frozenset(),  # type: ignore[assignment]
    pinned_shas: set[str] = frozenset(),  # type: ignore[assignment]
    keep: int = KEEP,
) -> list[str]:
    """Delete what is no longer needed; returns what was removed (paths)."""
    removed: list[str] = []

    # ---- the per-version archive -------------------------------------------
    if ota_dir.is_dir():
        for app_dir in sorted(p for p in ota_dir.iterdir() if p.is_dir() and APP_RE.match(p.name)):
            archive = app_dir / "archive"
            if not archive.is_dir():
                continue
            current = ""
            try:
                current = str(json.loads((app_dir / "version.json").read_text()).get("version", ""))
            except (OSError, ValueError):
                pass
            versions = sorted(
                (d.name for d in archive.iterdir() if d.is_dir()), key=version_key, reverse=True
            )
            keepers = set(versions[:keep]) | {current} | set(running_versions)
            for v in versions:
                if v not in keepers:
                    shutil.rmtree(archive / v, ignore_errors=True)
                    removed.append(str(archive / v))

    # ---- the ELF store -----------------------------------------------------
    elf_dir = ota_dir / "elf"
    if elf_dir.is_dir():
        entries: list[tuple[tuple[int, ...], str]] = []
        for f in elf_dir.glob("*.elf.gz"):
            sha = f.name.removesuffix(".elf.gz")
            ver = ""
            try:
                ver = str(json.loads(f.with_name(f"{sha}.json").read_text()).get("version", ""))
            except (OSError, ValueError):
                pass
            entries.append((version_key(ver) if ver else (-2,), sha))
        entries.sort(reverse=True)
        newest = {sha for _, sha in entries[:keep]}
        for _, sha in entries:
            if sha in newest or any(sha.startswith(p) for p in pinned_shas if len(p) >= 6):
                continue
            for name in (f"{sha}.elf.gz", f"{sha}.json"):
                (elf_dir / name).unlink(missing_ok=True)
            removed.append(str(elf_dir / f"{sha}.elf.gz"))

    for r in removed:
        log.info("pruned %s", r)
    return removed


async def pins(state: Any) -> tuple[set[str], set[str]]:
    """(running versions, pinned ELF shas): what the boards report right now and
    the coredump rows that are not finished."""
    versions: set[str] = set()
    shas: set[str] = set()
    for dev in state.registry.devices.values():
        fw = dev.fw or {}
        if fw.get("version"):
            versions.add(str(fw["version"]))
        if fw.get("sha"):
            shas.add(str(fw["sha"]).lower())
        boot = dev.boot or {}
        if boot.get("coredump") and boot.get("coredump_sha"):
            shas.add(str(boot["coredump_sha"]).lower())
        if boot.get("version"):
            versions.add(str(boot["version"]))
    async with session_factory()() as session:
        rows = await session.scalars(
            select(CoreDump.sha).where(CoreDump.status.notin_(UNFINISHED_EXCLUDED))
        )
        shas.update(r.lower() for r in rows)
    return versions, shas


async def run(state: Any) -> list[str]:
    """After an upload and daily; never raises."""
    from .settings import get_settings

    try:
        versions, shas = await pins(state)
        return await asyncio.to_thread(
            prune, get_settings().ota_dir, running_versions=versions, pinned_shas=shas
        )
    except Exception:
        log.exception("OTA prune failed")
        return []


async def daily(state: Any, every_s: float = 86400.0, first_s: float = 300.0) -> None:
    await asyncio.sleep(first_s)  # a few minutes after a (re)start, then daily
    while True:
        await run(state)
        await asyncio.sleep(every_s)
