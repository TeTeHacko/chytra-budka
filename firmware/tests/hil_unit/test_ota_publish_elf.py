"""ota_publish.sh sends the build's debug ELF to the manager (#214).

Every release must be decodable by the manager's coredump collector, so the
ELF goes along with the image as the optional `elf` part of the upload. A
fake curl records the arguments; no network, no token (a dummy file)."""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "ota_publish.sh"


def _run(tmp: Path, *extra: str) -> tuple[int, str, list[str]]:
    fake = tmp / "bin"
    fake.mkdir(exist_ok=True)
    args_log = tmp / "curl.args"
    (fake / "curl").write_text(f'#!/bin/bash\nprintf "%s\\n" "$@" > "{args_log}"\nprintf "200"\n')
    (fake / "curl").chmod(0o755)
    token = tmp / "token"
    token.write_text("dummy\n")
    for f in ("x.bin", "v.json", "x.elf"):
        (tmp / f).write_bytes(b"x")
    env = dict(os.environ)
    env.update(
        PATH=f"{fake}:{env['PATH']}",
        CB_OTA_TOKEN_FILE=str(token),
        CB_OTA_UPLOAD_URL="http://127.0.0.1:9/api/v1/ota/upload",
    )
    r = subprocess.run(
        ["bash", str(SCRIPT), str(tmp / "x.bin"), str(tmp / "v.json"), *extra],
        capture_output=True,
        text=True,
        env=env,
    )
    args = args_log.read_text().splitlines() if args_log.exists() else []
    return r.returncode, r.stderr, args


def test_elf_part_sent(tmp_path):
    rc, err, args = _run(tmp_path, str(tmp_path / "x.elf"))
    assert rc == 0, err
    assert f"elf=@{tmp_path / 'x.elf'};type=application/octet-stream" in args
    assert any(a.startswith("bin=@") for a in args)
    assert "decodable" not in err


def test_no_elf_still_publishes_with_a_warning(tmp_path):
    rc, err, args = _run(tmp_path)
    assert rc == 0 and not any(a.startswith("elf=") for a in args)
    assert "won't be decodable" in err


def test_missing_elf_file_warns_and_publishes(tmp_path):
    rc, err, args = _run(tmp_path, str(tmp_path / "nope.elf"))
    assert rc == 0 and not any(a.startswith("elf=") for a in args)
    assert "no ELF at" in err
