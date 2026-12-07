"""ota_upload.sh --only: a chosen subset of boards, in rollout order, and a
refusal while any other board would pull the image on its own.

Boards poll the published manifest by themselves (2 min after boot, then
every OTA period) whenever ota_enabled=ON; cmd/ota only makes it
immediate. So --only is safe only when every board NOT chosen reads
ota_enabled=OFF. Checked through tools/ota_devices.sh with a fake reader;
no broker, no network."""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[2] / "tools"
HELPER = TOOLS / "ota_devices.sh"
UPLOAD = TOOLS / "ota_upload.sh"
ALL = ["cb-ex01", "cb-ex04", "cb-ex05", "cb-ex02", "cb-ex03"]


def _bash(script: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["bash", "-c", f'set -euo pipefail; . "{HELPER}"; {script}'],
        capture_output=True,
        text=True,
    )


def _select(lst: str) -> tuple[int, list[str], str]:
    r = _bash(f'ota_select "{lst}"')
    return r.returncode, r.stdout.split(), r.stderr


def test_empty_is_every_board_in_rollout_order():
    assert _select("") == (0, ALL, "")


def test_subset_keeps_canary_order_not_the_given_order():
    rc, out, _ = _select("cb-ex02,cb-ex04")
    assert rc == 0 and out == ["cb-ex04", "cb-ex02"]  # the field board never first


def test_unknown_duplicate_or_empty_entries_refused():
    for bad, word in (
        ("cb-ex04,cb-nope", "unknown"),
        ("cb-ex04,cb-ex04", "twice"),
        ("cb-ex04,,cb-ex02", "empty"),
        ("ex04", "unknown"),
    ):
        rc, _out, err = _select(bad)
        assert rc == 2 and word in err, (bad, err)


def _guard(states: dict[str, str], chosen: list[str]) -> subprocess.CompletedProcess[str]:
    cases = " ".join(f'{b}) echo "{v}";;' for b, v in states.items())
    return _bash(
        f'rd() {{ case "$1" in {cases} *) echo "";; esac; }}; ota_only_guard rd {" ".join(chosen)}'
    )


def test_guard_passes_when_every_other_board_is_paused():
    states = {
        "cb-ex01": "OFF",
        "cb-ex05": "OFF",
        "cb-ex03": "OFF",
        "cb-ex04": "ON",
        "cb-ex02": "ON",
    }
    r = _guard(states, ["cb-ex04", "cb-ex02"])
    assert r.returncode == 0, r.stderr


def test_guard_refuses_a_board_that_would_self_pull():
    """Today's fleet: ex03 has ota_enabled=ON and would take an rc meant
    for ex04 + ex02 at its next poll."""
    states = {
        "cb-ex01": "OFF",
        "cb-ex05": "OFF",
        "cb-ex03": "ON",
        "cb-ex04": "ON",
        "cb-ex02": "ON",
    }
    r = _guard(states, ["cb-ex04", "cb-ex02"])
    assert r.returncode == 3 and "cb-ex03(ota_enabled=ON)" in r.stderr
    assert "cmd/cfg/ota_enabled OFF" in r.stderr


def test_guard_fails_closed_on_an_unreadable_board():
    states = {"cb-ex01": "OFF", "cb-ex05": "", "cb-ex03": "OFF"}
    r = _guard(states, ["cb-ex04", "cb-ex02"])
    assert r.returncode == 3 and "cb-ex05(ota_enabled=unknown)" in r.stderr


def test_upload_refuses_a_bad_list_before_doing_anything(tmp_path):
    """--only is validated right after the arguments: nothing built, signed or
    published. A fake idf.py on PATH keeps the script from sourcing IDF."""
    fake = tmp_path / "bin"
    fake.mkdir()
    (fake / "idf.py").write_text("#!/bin/bash\nexit 99\n")
    (fake / "idf.py").chmod(0o755)

    env = dict(os.environ, PATH=f"{fake}:{os.environ['PATH']}")
    r = subprocess.run(
        ["bash", str(UPLOAD), "--only", "cb-ex04,cb-nope", "--dry-run"],
        capture_output=True,
        text=True,
        env=env,
    )
    assert r.returncode == 2 and "unknown board 'cb-nope'" in r.stderr


def test_upload_uses_the_helper_list():
    src = UPLOAD.read_text()
    assert '. "${SCRIPT_DIR}/ota_devices.sh"' in src
    assert 'DEVICES=("${ROLLOUT[@]}")' in src
    assert "DEVICES=(cb-" not in src  # one list, in ota_devices.sh
