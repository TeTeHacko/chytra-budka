"""ota_upload.sh --from-ci: which changes after the tag block the OTA (#92).

image_diff (firmware/tools/image_diff.sh) lists the files that differ in what
goes into the image or the HIL run. Host-only harness tests (tests/hil_unit)
must not count: on v0.19.17 a tools commit touching test_seg7.py after the
tag made --from-ci refuse with "HEAD differs"."""

from __future__ import annotations

import subprocess
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "image_diff.sh"


def _git(repo: Path, *args: str) -> str:
    return subprocess.run(
        ["git", "-C", str(repo), *args], check=True, capture_output=True, text=True
    ).stdout.strip()


def _commit(repo: Path, rel: str, text: str) -> str:
    p = repo / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text)
    _git(repo, "add", "-A")
    _git(repo, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", rel)
    return _git(repo, "rev-parse", "HEAD")


def _image_diff(repo: Path, a: str, b: str) -> list[str]:
    out = subprocess.run(
        [
            "bash",
            "-c",
            f'. "{SCRIPT}"; image_diff "$1" "$2" "$3" "$4"',
            "x",
            str(repo),
            str(repo / "paths.txt"),
            a,
            b,
        ],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    return [ln for ln in out.splitlines() if ln]


def test_only_image_and_hil_paths_count(tmp_path):
    repo = tmp_path / "r"
    repo.mkdir()
    _git(repo, "init", "-q")
    (repo / "paths.txt").write_text("# comment\nfirmware\nserver/web/tokens.css\n")
    tag = _commit(repo, "firmware/main/app.c", "v1")
    # outside the image, or excluded: none of these may block the OTA
    _commit(repo, "firmware/tests/hil_unit/test_seg7.py", "hex")
    _commit(repo, "firmware/hw/rev4/board.kicad_pcb", "x")
    _commit(repo, "firmware/README.md", "doc")
    _commit(repo, "server/manager/app.py", "ui")
    assert _image_diff(repo, tag, "HEAD") == []
    # what does reach the board or the HIL run: listed
    _commit(repo, "firmware/tests/hil/test_x.py", "hil")
    _commit(repo, "firmware/main/app.c", "v2")
    _commit(repo, "server/web/tokens.css", "css")
    assert sorted(_image_diff(repo, tag, "HEAD")) == [
        "firmware/main/app.c",
        "firmware/tests/hil/test_x.py",
        "server/web/tokens.css",
    ]


def test_ota_upload_uses_it():
    src = (SCRIPT.parent / "ota_upload.sh").read_text()
    assert '. "${SCRIPT_DIR}/image_diff.sh"' in src
    assert 'image_diff "$REPO_ROOT"' in src
