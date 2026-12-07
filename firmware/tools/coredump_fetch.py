#!/usr/bin/env python3
"""coredump_fetch.py — pull a board's stored coredump over HTTPS and decode it (#124).

  coredump_fetch.py <cb-xxxxxx> [--host NAME|IP] [--sha HEX] [--elf PATH]
                    [--out DIR] [--decode]

1. GET https://<host>/coredump (web login, see below),
   written to <out>/<device>-<sha>.coredump (mode 0600; default out:
   ~/.local/share/chytra-budka/coredumps/, never inside a git tree — a dump
   can hold secrets from task stacks: WiFi PSK, web password, TLS keys, the
   DSN. Don't attach it to issues or GlitchTip; delete it after decoding).
   The web login comes from CB_HTTP_USER / CB_HTTP_PASS when set, else it
   is asked for (password via getpass, never on the command line).
   404 = no dump stored; 403 = the board has no web login set (it never
   serves a dump openly).
2. Picks the ELF that wrote it: --elf, else the ota_upload.sh archive
   (~/.local/share/chytra-budka/ota-elf/<version>/) whose elf_sha256 starts
   with the dump's sha. The sha comes from --sha, or from the board's
   diag/boot (coredump_sha) read via tools/mqtt.sh.
3. --decode runs `esp-coredump info_corefile` (IDF v6.1 env needed).

Read-only on the board. Clear the dump afterwards, on purpose:
  tools/mqtt.sh publish <device>/cmd/coredump '{"erase":true}'
"""

from __future__ import annotations

import argparse
import base64
import getpass
import json
import os
import re
import ssl
import subprocess
import sys
import urllib.error
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
ARCHIVE = Path.home() / ".local/share/chytra-budka/ota-elf"
DUMPS = Path.home() / ".local/share/chytra-budka/coredumps"


def main_checkout() -> Path:
    common = subprocess.run(
        ["git", "-C", str(HERE), "rev-parse", "--path-format=absolute", "--git-common-dir"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    return Path(common).parent


def diag_boot(device: str) -> dict:
    """The retained diag/boot, or {}."""
    mq = main_checkout() / "tools" / "mqtt.sh"
    try:
        out = (
            subprocess.run(
                [str(mq), "read-one", f"{device}/diag/boot"],
                capture_output=True,
                text=True,
                timeout=10,
            )
            .stdout.strip()
            .splitlines()
        )
        d = json.loads(out[-1]) if out else {}
    except (subprocess.TimeoutExpired, json.JSONDecodeError, OSError):
        return {}
    print(
        f"diag/boot: coredump={d.get('coredump')} sha={d.get('coredump_sha')} "
        f"this_build={d.get('coredump_this_build')} running={d.get('version')}"
    )
    return d if isinstance(d, dict) else {}


def find_elf(sha: str) -> Path | None:
    for info in sorted(ARCHIVE.glob("*/info.txt")):
        m = re.search(r"^elf_sha256\s*:\s*([0-9a-f]+)", info.read_text(), re.M)
        if m and m.group(1).startswith(sha):
            return info.parent / "chytra-budka.elf"
    return None


def file_sha(p: Path) -> str:
    import hashlib

    return hashlib.sha256(p.read_bytes()).hexdigest()


def fetch(host: str) -> bytes | None:
    ctx = ssl.create_default_context()
    ca = main_checkout() / "server" / "secrets" / "ca_chain.pem"
    if ca.is_file():
        ctx.load_verify_locations(str(ca))
    req = urllib.request.Request(f"https://{host}/coredump")
    # The board only serves a dump with a web login set; ask for it rather
    # than taking it on the command line (shell history).
    u = os.environ.get("CB_HTTP_USER") or input("web login user: ")
    p = os.environ.get("CB_HTTP_PASS") or getpass.getpass(f"web login password for {u}: ")
    if u and p:
        tok = base64.b64encode(f"{u}:{p}".encode()).decode()
        req.add_header("Authorization", f"Basic {tok}")
    try:
        with urllib.request.urlopen(req, context=ctx, timeout=120) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        if e.code == 403:
            sys.exit("403 — the board has no web login set; set one (cmd/auth) first")
        if e.code == 401:
            sys.exit("401 — set CB_HTTP_USER / CB_HTTP_PASS to the board's web login")
        raise


def main() -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("device", help="device id, e.g. cb-ex02")
    ap.add_argument("--host", help="default <device>.lan")
    ap.add_argument("--sha", help="dump's ELF sha prefix (default: from diag/boot)")
    ap.add_argument("--elf", type=Path, help="ELF to decode against (default: archive)")
    ap.add_argument("--out", type=Path, default=DUMPS, help=f"default {DUMPS}")
    ap.add_argument("--decode", action="store_true", help="run esp-coredump")
    a = ap.parse_args()
    if not re.fullmatch(r"cb-[0-9a-f]{6}", a.device):
        ap.error("device must look like cb-xxxxxx")

    a.out.mkdir(mode=0o700, parents=True, exist_ok=True)
    inside_git = subprocess.run(
        ["git", "-C", str(a.out), "rev-parse", "--is-inside-work-tree"],
        capture_output=True,
        text=True,
    ).stdout.strip()
    if inside_git == "true":
        sys.exit(f"refusing to write a dump inside a git tree ({a.out}) — it may hold secrets")
    diag = diag_boot(a.device)
    sha = a.sha or diag.get("coredump_sha")
    if not (isinstance(sha, str) and re.fullmatch(r"[0-9a-f]{1,64}", sha)):
        sha = None  # a garbled retained value must not shape the file name
    raw = fetch(a.host or f"{a.device}.lan")
    if raw is None:
        print("404 — no coredump stored on the board")
        return 1
    want = diag.get("coredump_bytes")
    if isinstance(want, int) and want != len(raw):
        print(f"WARNING: got {len(raw)} bytes, diag/boot says {want}")
    out = a.out / f"{a.device}-{sha or 'unknown'}.coredump"
    fd = os.open(out, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        os.fchmod(f.fileno(), 0o600)  # O_CREAT's mode doesn't apply to an existing file
        f.write(raw)
    print(f"wrote {out} ({len(raw)} bytes)")

    elf = a.elf
    if elf is None and sha:
        elf = find_elf(sha)
    if elf is None or not elf.is_file():
        print(
            f"no ELF for sha {sha!r} in {ARCHIVE} — pass --elf <path> (a reproducible "
            "rebuild of that commit matches)"
        )
        return 2
    if sha and not file_sha(elf).startswith(sha):
        print(f"WARNING: {elf} sha {file_sha(elf)[:8]} != dump sha {sha} — decode will be wrong")
    cmd = ["esp-coredump", "info_corefile", "--core", str(out), "-t", "raw", str(elf)]
    print("decode:", " ".join(cmd))
    if a.decode:
        return subprocess.run(cmd).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
