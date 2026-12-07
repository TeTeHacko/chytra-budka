"""run.sh's pre-flight (#181): never erase a board the manager would hold for
operator approval. cb-ex05's first HIL run did exactly that and stranded
it offline. Tests enroll_trust.sh against fake compose files."""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

SCRIPT = Path(__file__).resolve().parents[1] / "hil" / "enroll_trust.sh"
REPO_COMPOSE = Path(__file__).resolve().parents[3] / "server" / "docker-compose.prod.yml"


def _check(board: str, compose: Path) -> tuple[int, str]:
    r = subprocess.run(
        ["bash", "-c", f'. "{SCRIPT}"; hil_enroll_trusted "$1" "$2"', "_", board, str(compose)],
        capture_output=True,
        text=True,
    )
    return r.returncode, r.stdout.strip()


def _compose(tmp_path: Path, value: str) -> Path:
    p = tmp_path / "compose.yml"
    p.write_text(
        "services:\n  manager:\n    environment:\n"
        f"      CB_ENROLL_TRUSTED_DEVICES: ${{CB_ENROLL_TRUSTED_DEVICES:-{value}}}\n"
    )
    return p


@pytest.mark.parametrize(
    "value,board,rc",
    [
        ("cb-ex01", "cb-ex01", 0),
        ("cb-ex01", "cb-ex05", 1),  # the #181 case
        ("cb-ex01,cb-ex05", "cb-ex05", 0),
        ("cb-ex01, cb-ex05", "cb-ex05", 0),
        ("cb-ex055", "cb-ex05", 1),  # no substring match
        ("xcb-ex05", "cb-ex05", 1),
    ],
)
def test_listed_or_not(tmp_path, value, board, rc):
    assert _check(board, _compose(tmp_path, value))[0] == rc


def test_no_list_or_no_file_refuses(tmp_path):
    empty = tmp_path / "empty.yml"
    empty.write_text("services: {}\n")
    assert _check("cb-ex01", empty)[0] == 2
    assert _check("cb-ex01", tmp_path / "missing.yml")[0] == 2


def test_the_real_compose_trusts_the_bench():
    assert _check("cb-ex01", REPO_COMPOSE)[0] == 0


def _skip(board: str, compose: Path) -> tuple[int, str]:
    r = subprocess.run(
        ["bash", "-c", f'. "{SCRIPT}"; hil_weblogin_skipped "$1" "$2"', "_", board, str(compose)],
        capture_output=True,
        text=True,
    )
    return r.returncode, r.stdout.strip()


def test_weblogin_skip_list(tmp_path):
    """run.sh refuses a board the manager would give a web login right after
    the run's factory reset (cb-ex05: every HTTP test read 401)."""
    p = tmp_path / "compose.yml"
    p.write_text(
        "services:\n  manager:\n    environment:\n"
        "      CB_WEB_LOGIN_AUTO_SKIP: ${CB_WEB_LOGIN_AUTO_SKIP:-cb-ex01,cb-ex05}\n"
    )
    assert _skip("cb-ex05", p) == (0, "cb-ex01,cb-ex05")
    assert _skip("cb-ex04", p)[0] == 1
    assert _skip("cb-ex05", tmp_path / "missing.yml")[0] == 2


def test_the_real_compose_skips_every_hil_manifest():
    """Every board with a HIL manifest is trusted for enroll AND skipped by the
    manager's web-login auto — or run.sh refuses it."""
    boards = sorted(p.stem for p in (SCRIPT.parent / "boards").glob("cb-*.toml"))
    missing = [b for b in boards if _skip(b, REPO_COMPOSE)[0] != 0]
    untrusted = [b for b in boards if _check(b, REPO_COMPOSE)[0] != 0]
    assert not missing, f"not in CB_WEB_LOGIN_AUTO_SKIP: {missing}"
    # cb-ex04 waits for the owner's enroll trust-list + ACL change (pm, #181/#202)
    assert set(untrusted) <= {"cb-ex04"}, untrusted
