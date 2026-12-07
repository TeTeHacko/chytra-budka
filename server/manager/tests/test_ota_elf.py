"""The build's debug ELF is stored by sha256 so a coredump can be decoded (#214)."""

from __future__ import annotations

import gzip
import hashlib
import json

import httpx
import pytest
from budka_manager import ota
from budka_manager.api import ota_api
from budka_manager.settings import get_settings
from fastapi import FastAPI

ELF = b"\x7fELF" + b"\x01" * 200


def test_store_elf_by_its_own_sha_and_find_by_prefix(tmp_path):
    sha = ota.store_elf(tmp_path, ELF)
    assert sha == hashlib.sha256(ELF).hexdigest()
    p = ota.find_elf(tmp_path, sha[:9])
    assert p == ota.elf_path(tmp_path, sha)
    assert gzip.decompress(p.read_bytes()) == ELF
    assert ota.store_elf(tmp_path, ELF) == sha  # idempotent
    assert ota.find_elf(tmp_path, "deadbeef0") is None
    assert ota.find_elf(tmp_path, "../..") is None  # not hex → never a path


def test_store_elf_refuses_non_elf_and_huge(tmp_path, monkeypatch):
    with pytest.raises(ota.OtaError):
        ota.store_elf(tmp_path, b"MZ nope")
    monkeypatch.setattr(ota, "MAX_ELF_BYTES", 10)
    with pytest.raises(ota.OtaError):
        ota.store_elf(tmp_path, ELF)


async def _client(tmp_path, monkeypatch):
    tok = tmp_path / "tok"
    tok.write_text("secret\n")
    monkeypatch.setenv("CB_OTA_DIR", str(tmp_path / "ota"))
    monkeypatch.setenv("CB_OTA_TOKEN_FILE", str(tok))
    get_settings.cache_clear()
    app = FastAPI()
    app.include_router(ota_api.router)
    return httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://t")


async def test_elf_endpoint_and_upload_part(tmp_path, monkeypatch):
    H = {"Authorization": "Bearer secret"}
    async with await _client(tmp_path, monkeypatch) as c:
        r = await c.post("/api/v1/ota/elf", files={"elf": ("a.elf", ELF)})
        assert r.status_code == 401
        r = await c.post("/api/v1/ota/elf", headers=H, files={"elf": ("a.elf", ELF)})
        assert r.status_code == 200 and r.json()["sha256"] == hashlib.sha256(ELF).hexdigest()
        r = await c.post("/api/v1/ota/elf", headers=H, files={"elf": ("a.elf", b"junk")})
        assert r.status_code == 422

        binary = b"\xe9" + b"\x00" * 100
        man = json.dumps(
            {
                "app": "chytra-budka",
                "version": "v9.9.9",
                "sha256": hashlib.sha256(binary).hexdigest(),
                "size": len(binary),
            }
        ).encode()
        elf2 = ELF + b"2"
        r = await c.post(
            "/api/v1/ota/upload",
            headers=H,
            files={"bin": ("b.bin", binary), "manifest": ("v.json", man), "elf": ("a.elf", elf2)},
        )
        assert r.status_code == 200
        assert r.json()["elf_sha256"] == hashlib.sha256(elf2).hexdigest()
        # without elf the upload still works and reports none
        r = await c.post(
            "/api/v1/ota/upload",
            headers=H,
            files={"bin": ("b.bin", binary), "manifest": ("v.json", man)},
        )
        assert r.status_code == 200 and "elf_sha256" not in r.json()
    get_settings.cache_clear()
