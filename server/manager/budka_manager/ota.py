"""OTA artifact store.

Preserves the legacy publish contract of firmware/tools/ota_upload.sh
(two-phase: write .new, fsync, rename bin FIRST, manifest SECOND — the
manifest is the commit point) on the shared `ota` volume that nginx serves
read-only with Basic auth. Adds a per-version archive so ota_rollback.sh has
server-side history too.

Layout:  <ota_dir>/<app>/<app>.bin + version.json
         <ota_dir>/<app>/archive/<version>/{<app>.bin,version.json}
"""

from __future__ import annotations

import gzip
import hashlib
import json
import logging
import os
import re
import shutil
from dataclasses import dataclass
from pathlib import Path

log = logging.getLogger("budka.ota")

APP_RE = re.compile(r"^[a-z0-9][a-z0-9_-]{0,63}$")
VERSION_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")
REQUIRED_MANIFEST_KEYS = ("app", "version", "sha256", "size")


class OtaError(Exception):
    """Validation failure — maps to HTTP 422."""


@dataclass
class OtaResult:
    app: str
    version: str
    sha256: str
    size: int


def parse_manifest(raw: bytes) -> dict:
    try:
        manifest = json.loads(raw)
    except ValueError as e:
        raise OtaError(f"manifest is not valid JSON: {e}") from e
    if not isinstance(manifest, dict):
        raise OtaError("manifest must be a JSON object")
    missing = [k for k in REQUIRED_MANIFEST_KEYS if k not in manifest]
    if missing:
        raise OtaError(f"manifest missing keys: {', '.join(missing)}")
    if not APP_RE.match(str(manifest["app"])):
        raise OtaError(f"bad app name {manifest['app']!r}")
    if not VERSION_RE.match(str(manifest["version"])):
        raise OtaError(f"bad version {manifest['version']!r}")
    return manifest


def publish(ota_dir: Path, bin_data: bytes, manifest_raw: bytes) -> OtaResult:
    manifest = parse_manifest(manifest_raw)
    app = str(manifest["app"])
    version = str(manifest["version"])

    digest = hashlib.sha256(bin_data).hexdigest()
    if digest != str(manifest["sha256"]).lower():
        raise OtaError(f"sha256 mismatch: manifest says {manifest['sha256']}, bin is {digest}")
    if int(manifest["size"]) != len(bin_data):
        raise OtaError(f"size mismatch: manifest says {manifest['size']}, bin is {len(bin_data)} B")

    app_dir = ota_dir / app
    app_dir.mkdir(parents=True, exist_ok=True)
    bin_path = app_dir / f"{app}.bin"
    manifest_path = app_dir / "version.json"

    # Two-phase atomic publish, bin before manifest (legacy ordering).
    for path, data in ((bin_path, bin_data), (manifest_path, manifest_raw)):
        tmp = path.with_suffix(path.suffix + ".new")
        with tmp.open("wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
        path.chmod(0o644)

    archive_dir = app_dir / "archive" / version
    archive_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(bin_path, archive_dir / bin_path.name)
    shutil.copy2(manifest_path, archive_dir / manifest_path.name)

    log.info("published %s %s (%d B, sha256 %s…)", app, version, len(bin_data), digest[:12])
    return OtaResult(app=app, version=version, sha256=digest, size=len(bin_data))


MAX_ELF_BYTES = 64 * 1024 * 1024
ELF_MAGIC = b"\x7fELF"


def elf_path(ota_dir: Path, sha256: str) -> Path:
    """Where the ELF with this sha256 (full hex) lives: <ota_dir>/elf/<sha>.elf.gz."""
    return ota_dir / "elf" / f"{sha256}.elf.gz"


def find_elf(ota_dir: Path, prefix: str) -> Path | None:
    """The stored ELF whose sha256 starts with `prefix` (a coredump names the
    build by the first 9 hex of it, #214); None when absent or ambiguous."""
    prefix = prefix.lower()
    if not re.fullmatch(r"[0-9a-f]{6,64}", prefix):
        return None
    hits = sorted((ota_dir / "elf").glob(f"{prefix}*.elf.gz"))
    return hits[0] if len(hits) == 1 else None


def store_elf(ota_dir: Path, elf_data: bytes, version: str | None = None) -> str:
    """Keep a firmware ELF (debug symbols — a coredump cannot be decoded
    without the exact build's ELF, #214) gzip'd under its own sha256, which
    the server computes itself. Returns the sha256. Idempotent. `version` (the
    release it belongs to) goes into <sha>.json so pruning can rank ELFs."""
    if not elf_data.startswith(ELF_MAGIC):
        raise OtaError("elf: not an ELF file")
    if len(elf_data) > MAX_ELF_BYTES:
        raise OtaError(f"elf: larger than {MAX_ELF_BYTES} B")
    digest = hashlib.sha256(elf_data).hexdigest()
    dest = elf_path(ota_dir, digest)
    meta = dest.with_name(f"{digest}.json")
    if version and VERSION_RE.match(version) and not meta.exists():
        dest.parent.mkdir(parents=True, exist_ok=True)
        meta.write_text(json.dumps({"version": version}))
    if dest.exists():
        return digest
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(".new")
    with tmp.open("wb") as f:
        f.write(gzip.compress(elf_data, compresslevel=6, mtime=0))
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, dest)
    dest.chmod(0o644)
    log.info("stored ELF %s… (%d B)", digest[:12], len(elf_data))
    return digest


def current_manifest(ota_dir: Path, app: str) -> dict | None:
    if not APP_RE.match(app):
        raise OtaError(f"bad app name {app!r}")
    path = ota_dir / app / "version.json"
    try:
        return json.loads(path.read_text())
    except OSError:
        return None
