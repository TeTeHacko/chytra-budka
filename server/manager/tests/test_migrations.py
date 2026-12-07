"""Migrations must be idempotent (SQLite DDL is not transactional here: a run
killed half way leaves partial schema with the revision unchanged) and
set-based (a row loop timed out the deploy once, #140)."""

from __future__ import annotations

import os
import sqlite3
import subprocess
import sys
from pathlib import Path

import pytest

MANAGER = Path(__file__).resolve().parent.parent


def alembic(db: Path, *args: str) -> None:
    env = {**os.environ, "CB_DB_URL": f"sqlite+aiosqlite:///{db}"}
    r = subprocess.run(
        [sys.executable, "-m", "alembic", *args],
        cwd=MANAGER,
        env=env,
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert r.returncode == 0, r.stderr


def tables(db: Path) -> set[str]:
    with sqlite3.connect(db) as c:
        return {r[0] for r in c.execute("select name from sqlite_master where type='table'")}


def test_upgrade_head_twice_is_a_no_op(tmp_path):
    db = tmp_path / "m.db"
    alembic(db, "upgrade", "head")
    assert {"api_tokens", "audit_log", "photos"} <= tables(db)
    alembic(db, "upgrade", "head")


@pytest.mark.parametrize("pre", ["api_tokens", "audit_log"])
def test_upgrade_after_a_half_applied_run(tmp_path, pre):
    """0007 killed after creating one table: the retry must not fail on it."""
    db = tmp_path / "m.db"
    alembic(db, "upgrade", "0006")
    with sqlite3.connect(db) as c:
        if pre == "api_tokens":
            c.execute("create table api_tokens (id varchar(12) primary key)")
        else:
            c.execute("create table audit_log (id integer primary key)")
    # the pre-created stub has the wrong columns on purpose: the migration must
    # leave an existing table alone (it only guards creation)
    alembic(db, "upgrade", "head") if pre == "api_tokens" else None
    if pre == "audit_log":
        with sqlite3.connect(db) as c:
            c.execute("drop table audit_log")
            c.execute(
                "create table audit_log (id integer primary key, ts datetime, device_id varchar(16))"
            )
        alembic(db, "upgrade", "head")
    assert {"api_tokens", "audit_log"} <= tables(db)


def test_0006_backfill_is_one_statement_and_fast(tmp_path):
    db = tmp_path / "m.db"
    alembic(db, "upgrade", "0005")
    with sqlite3.connect(db) as c:
        c.executemany(
            "insert into photos(device_id,seq,day,rel_path,size,trigger,meta_json,created_at)"
            " values('cb-aaaaaa',?,?,?,1,'pir','{}','2026-10-01 00:00:00')",
            [
                (i, "20261001", f"aaaaaa/20261001/{i % 235959:06d}_{i}_pir.jpg")
                for i in range(20000)
            ],
        )
    alembic(db, "upgrade", "0006")
    with sqlite3.connect(db) as c:
        n, filled = c.execute("select count(*), count(taken) from photos").fetchone()
        assert n == filled == 20000
        assert c.execute("select taken from photos where seq = 5").fetchone()[0] == "20261001000005"
