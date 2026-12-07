"""ota_upload.sh's HIL-pass cache (#242): firmware/tools/hil_pass.sh.

A passed gate is remembered under a key of (bench image, board, HIL suite);
a re-run of the same bundle skips the ~35 min suite, anything that changes
the verdict's inputs runs it again, and --rehil always does."""

from __future__ import annotations

import subprocess
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "hil_pass.sh"
DAY = 86400
NOW = 1_800_000_000


def _sh(func: str, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["bash", "-c", f'set -euo pipefail; . "{SCRIPT}"; {func} "$@"', "x", *args],
        capture_output=True,
        text=True,
    )


def _out(func: str, *args: str) -> str:
    r = _sh(func, *args)
    assert r.returncode == 0, r.stderr
    return r.stdout.strip()


def _bench(d: Path, app: bytes = b"app-v1") -> Path:
    """A bench image dir laid out like build/ and the CI bundle's bench/."""
    (d / "bootloader").mkdir(parents=True, exist_ok=True)
    (d / "partition_table").mkdir(exist_ok=True)
    (d / "flash_args").write_text(
        "--flash_mode dio --flash_freq 80m --flash_size 8MB\n"
        "0x0 bootloader/bootloader.bin\n"
        "0x8000 partition_table/partition-table.bin\n"
        "0x20000 chytra-budka.bin\n"
    )
    (d / "bootloader" / "bootloader.bin").write_bytes(b"boot")
    (d / "partition_table" / "partition-table.bin").write_bytes(b"pt")
    (d / "chytra-budka.bin").write_bytes(app)
    return d


def _git(repo: Path, *args: str) -> str:
    return subprocess.run(
        ["git", "-C", str(repo), *args], check=True, capture_output=True, text=True
    ).stdout.strip()


def _repo(tmp: Path) -> Path:
    repo = tmp / "r"
    (repo / "firmware" / "tests" / "hil").mkdir(parents=True)
    (repo / "firmware" / "tests" / "hil" / "test_x.py").write_text("def test(): pass\n")
    (repo / "firmware" / "main.c").write_text("int x;\n")
    _git(repo, "init", "-q")
    _git(repo, "add", "-A")
    _git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "a")
    return repo


def test_image_sha_covers_every_flashed_file(tmp_path):
    a = _out("hil_pass_image_sha", str(_bench(tmp_path / "a")))
    assert len(a) == 64
    # the same bytes elsewhere (CI bundle vs local build/) → the same hash
    assert _out("hil_pass_image_sha", str(_bench(tmp_path / "b"))) == a
    # any flashed file changes the hash: app, bootloader, partition table
    assert _out("hil_pass_image_sha", str(_bench(tmp_path / "c", b"app-v2"))) != a
    d = _bench(tmp_path / "d")
    (d / "partition_table" / "partition-table.bin").write_bytes(b"pt2")
    assert _out("hil_pass_image_sha", str(d)) != a
    # a listed file missing → no hash (never a hash of a partial image)
    e = _bench(tmp_path / "e")
    (e / "bootloader" / "bootloader.bin").unlink()
    r = _sh("hil_pass_image_sha", str(e))
    assert r.returncode != 0 and r.stdout == ""
    assert _sh("hil_pass_image_sha", str(tmp_path / "nothing")).returncode != 0


def test_suite_hash_is_the_hil_tree_and_dirty_means_none(tmp_path):
    repo = _repo(tmp_path)
    s1 = _out("hil_pass_suite", str(repo))
    assert s1 == _git(repo, "rev-parse", "HEAD:firmware/tests/hil")
    # a commit outside tests/hil leaves the suite hash alone
    (repo / "firmware" / "main.c").write_text("int y;\n")
    _git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qam", "b")
    assert _out("hil_pass_suite", str(repo)) == s1
    # an uncommitted suite change: no hash → the gate neither looks up nor records
    (repo / "firmware" / "tests" / "hil" / "test_x.py").write_text("def test(): assert 0\n")
    r = _sh("hil_pass_suite", str(repo))
    assert r.returncode != 0 and r.stdout == ""
    # committed → a different hash
    _git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qam", "c")
    assert _out("hil_pass_suite", str(repo)) not in ("", s1)


def test_key_needs_all_three_parts():
    k = _out("hil_pass_key", "a" * 64, "cb-ex01", "b" * 40)
    assert k == "cb-ex01-" + "a" * 16 + "-" + "b" * 12
    assert _out("hil_pass_key", "a" * 64, "cb-ex05", "b" * 40) != k
    for args in (("", "cb-ex01", "b"), ("a", "", "b"), ("a", "cb-ex01", "")):
        assert _sh("hil_pass_key", *args).returncode != 0


def test_hit_miss_expiry_and_force(tmp_path):
    cache = tmp_path / "hil-pass"
    key = "cb-ex01-aaaaaaaaaaaaaaaa-bbbbbbbbbbbb"
    # miss: nothing recorded → run the suite
    assert _sh("hil_pass_check", str(cache), key, "false", "7", str(NOW)).returncode == 1
    # a green gate records it
    _out("hil_pass_record", str(cache), key, "v0.19.21", "141 passed, 44 skipped", str(NOW))
    rec = (cache / key).read_text()
    assert "version=v0.19.21" in rec and "result=141 passed, 44 skipped" in rec
    assert not list(cache.glob(".*.tmp"))
    # hit: the same key within max_days → skip, with the record to print
    r = _sh("hil_pass_check", str(cache), key, "false", "7", str(NOW + 6 * DAY))
    assert r.returncode == 0 and "result=141 passed" in r.stdout
    # --rehil: run anyway
    assert _sh("hil_pass_check", str(cache), key, "true", "7", str(NOW)).returncode == 1
    # expired: older than max_days → run again
    assert _sh("hil_pass_check", str(cache), key, "false", "7", str(NOW + 8 * DAY)).returncode == 1
    # another image / board / suite = another key → miss
    other = "cb-ex01-cccccccccccccccc-bbbbbbbbbbbb"
    assert _sh("hil_pass_check", str(cache), other, "false", "7", str(NOW)).returncode == 1
    # no key (dirty suite, unhashable image) → always run
    assert _sh("hil_pass_check", str(cache), "", "false", "7", str(NOW)).returncode == 1
    # a corrupt record is a miss, not a pass
    (cache / other).write_text("epoch=garbage\n")
    assert _sh("hil_pass_check", str(cache), other, "false", "7", str(NOW)).returncode == 1


def test_ota_upload_wires_the_cache():
    """The gate looks the pass up before taking the bench and records only on
    a green suite; --rehil reaches hil_pass_check."""
    src = (SCRIPT.parent / "ota_upload.sh").read_text()
    gate = src[src.index("Step 1b2") : src.index("Step 1c")]
    assert "--rehil)" in src and "REHIL=true" in src
    i_check = gate.index("hil_pass_check")
    i_lock = gate.index('bench_lock "ota_upload HIL gate"')
    i_run = gate.index("./run.sh")
    i_record = gate.index("hil_pass_record")
    assert i_check < i_lock < i_run < i_record
    green = gate[
        gate.index("✓ HIL gate green") : gate.index("else", gate.index("✓ HIL gate green"))
    ]
    assert "hil_pass_record" in green
