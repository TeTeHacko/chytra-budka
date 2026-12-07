"""The UC96 keep-alive for a ex05 HIL run (#181): the manifest names a meter
and a keeper, run.sh reads them the same way, and the script refuses bad
arguments before touching the broker."""

from __future__ import annotations

import subprocess
import tomllib
from pathlib import Path

HIL = Path(__file__).resolve().parents[1] / "hil"
SCRIPT = Path(__file__).resolve().parents[3] / "tools" / "uc96_keepalive.sh"


def _sed(manifest: Path, key: str) -> str:
    """run.sh's own extraction."""
    expr = f'/^\\[keepalive\\]/,/^\\[/s/^{key}[[:space:]]*=[[:space:]]*"\\([^"]*\\)".*/\\1/p'
    return subprocess.run(
        ["sed", "-n", expr, str(manifest)], capture_output=True, text=True
    ).stdout.strip()


def test_ex05_manifest_names_meter_and_keeper() -> None:
    m = HIL / "boards" / "cb-ex05.toml"
    ka = tomllib.loads(m.read_text())["keepalive"]
    assert len(ka["meter"]) == 12 and int(ka["meter"], 16) >= 0
    assert ka["keeper"].startswith("cb-") and ka["keeper"] != "cb-ex05"
    assert ka["meter"] in {d["id"] for d in tomllib.loads(m.read_text())["restore"]["ble_saved"]}
    assert _sed(m, "meter") == ka["meter"] and _sed(m, "keeper") == ka["keeper"]


def test_no_keepalive_section_reads_empty(tmp_path: Path) -> None:
    m = tmp_path / "b.toml"
    m.write_text('board = "cb-000000"\nmeter = "ffffffffffff"\n[restore]\nmeter = "eeeeeeeeeeee"\n')
    assert _sed(m, "meter") == ""


def test_script_rejects_bad_arguments() -> None:
    for args in (
        ["hold"],
        ["hold", "ex01", "aabbcc000001"],
        ["hold", "cb-ex01", "xyz"],
        ["bogus", "cb-ex01", "aabbcc000001"],
    ):
        r = subprocess.run(["bash", str(SCRIPT), *args], capture_output=True, text=True, timeout=10)
        assert r.returncode != 0 and "usage" in r.stderr, (args, r.stderr)
    r = subprocess.run(
        ["bash", str(SCRIPT), "release", "cb-ex01", "aabbcc000001"],
        capture_output=True,
        text=True,
        timeout=10,
    )
    assert r.returncode != 0 and "target" in r.stderr


def _flock_free(path: Path) -> bool:
    return subprocess.run(["flock", "-n", str(path), "true"], timeout=5).returncode == 0


def test_hold_owns_the_keepers_bench_lock_until_release(tmp_path: Path) -> None:
    """From hold to release the keeper's lock is taken, so another session's
    run.sh / flash_safe.sh on the keeper refuses (or queues) instead of
    wiping it while it holds the meter (pm, #181)."""
    env = {"XDG_RUNTIME_DIR": str(tmp_path), "CB_BENCH_LOCK_NO_MQTT": "1", "PATH": "/usr/bin:/bin"}
    run = lambda *a: subprocess.run(  # noqa: E731
        ["bash", str(SCRIPT), *a], capture_output=True, text=True, timeout=20, env=env
    )
    lock = tmp_path / "cb-bench.lock"  # cb-ex01 keeps the bench's lock name
    assert run("_lock", "cb-ex01", "aabbcc000001").returncode == 0
    try:
        assert not _flock_free(lock), "keeper lock not held after hold"
        assert "UC96 keep-alive" in (tmp_path / "cb-bench.lock.who").read_text()
        second = run("_lock", "cb-ex01", "aaaaaaaaaaaa")
        assert second.returncode != 0, "a second holder got the same keeper"
    finally:
        run("_unlock", "cb-ex01", "aabbcc000001")
    assert _flock_free(lock), "keeper lock still held after release"


def test_a_hold_that_fails_half_way_frees_the_keeper(tmp_path: Path) -> None:
    """hold took the keeper's lock, then died (the keeper wasn't online: it
    had just been erase-flashed). `die` is an exit, which a `trap … ERR`
    never sees, so the holder kept the bench lock and blocked the next run.sh
    on it (2026-11-11). A failed hold must leave the lock free."""
    stub = tmp_path / "mqtt.sh"
    stub.write_text("#!/bin/sh\nexit 0\n")  # nobody online, nothing retained
    stub.chmod(0o755)
    env = {
        "XDG_RUNTIME_DIR": str(tmp_path),
        "CB_BENCH_LOCK_NO_MQTT": "1",
        "CB_MQTT_SH": str(stub),
        "KA_HOLD_ONLINE_S": "1",
        "PATH": "/usr/bin:/bin",
    }
    r = subprocess.run(
        ["bash", str(SCRIPT), "hold", "cb-ex01", "aabbcc000001"],
        capture_output=True,
        text=True,
        timeout=30,
        env=env,
    )
    assert r.returncode != 0 and "not online" in r.stderr, r.stderr
    assert _flock_free(tmp_path / "cb-bench.lock"), "a failed hold left the keeper locked"
    assert not (tmp_path / "uc96-keepalive.aabbcc000001.hold").exists()
