"""CB-Sig device auth (#31): devauth.verify + the /ota/ auth_request endpoint."""

from __future__ import annotations

import base64
import time
from datetime import UTC, datetime, timedelta
from types import SimpleNamespace

import httpx
import pytest
from budka_manager import devauth
from budka_manager.api import ota_api
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID
from fastapi import FastAPI

NOW = time.time()
PATH = "/ota/chytra-budka/chytra-budka.bin"


def _cert(cn, key, issuer_name, issuer_key, *, ca, eku=None):
    start = datetime.fromtimestamp(NOW, UTC) - timedelta(days=1)
    b = (
        x509.CertificateBuilder()
        .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)]))
        .issuer_name(issuer_name)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(start)
        .not_valid_after(start + timedelta(days=30))
        .add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True)
    )
    if eku:
        b = b.add_extension(x509.ExtendedKeyUsage(eku), critical=False)
    return b.sign(issuer_key, hashes.SHA256())


def _subca(cn="Chytra Budka Sub-CA"):
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
    return _cert(cn, key, name, key, ca=True), key


def _leaf(subca, subca_key, cn="cb-005301", eku=None):
    key = ec.generate_private_key(ec.SECP256R1())
    eku = eku or [ExtendedKeyUsageOID.SERVER_AUTH, ExtendedKeyUsageOID.CLIENT_AUTH]
    return _cert(cn, key, subca.subject, subca_key, ca=False, eku=eku), key


def _headers(subca, leaf, key, method="GET", path=PATH, ts=None):
    ts = int(NOW) if ts is None else ts
    r, s = decode_dss_signature(
        key.sign(f"CB-Sig-v1\n{method}\n{path}\n{ts}\n".encode(), ec.ECDSA(hashes.SHA256()))
    )
    sig = r.to_bytes(32, "big") + s.to_bytes(32, "big")

    def der(c):
        return base64.b64encode(c.public_bytes(serialization.Encoding.DER)).decode()

    return {
        "Authorization": f"CB-Sig ts={ts},sig={base64.b64encode(sig).decode()}",
        "X-CB-Cert": der(leaf),
        "X-CB-CA": der(subca),
    }


def test_valid_signature():
    subca, sk = _subca()
    leaf, key = _leaf(subca, sk)
    assert devauth.verify(_headers(subca, leaf, key), "GET", PATH, [subca], now=NOW) == "cb-005301"


def test_second_subca_is_trusted_too():
    subca, sk = _subca("Chytra Budka Sub-CA garage")
    other, _ = _subca()
    leaf, key = _leaf(subca, sk)
    h = _headers(subca, leaf, key)
    assert devauth.verify(h, "GET", PATH, [other, subca], now=NOW) == "cb-005301"


def test_unknown_subca_rejected():
    subca, sk = _subca()
    ours, _ = _subca()  # same name, different key: not ours
    leaf, key = _leaf(subca, sk)
    with pytest.raises(devauth.DevAuthError, match="not one of our sub-CAs"):
        devauth.verify(_headers(subca, leaf, key), "GET", PATH, [ours], now=NOW)


def test_path_and_time_are_signed():
    subca, sk = _subca()
    leaf, key = _leaf(subca, sk)
    with pytest.raises(devauth.DevAuthError, match="bad signature"):
        devauth.verify(_headers(subca, leaf, key), "GET", "/ota/other.bin", [subca], now=NOW)
    with pytest.raises(devauth.DevAuthError, match="skew"):
        devauth.verify(_headers(subca, leaf, key, ts=int(NOW) - 400), "GET", PATH, [subca], now=NOW)


def test_server_only_leaf_rejected():
    subca, sk = _subca()
    leaf, key = _leaf(subca, sk, eku=[ExtendedKeyUsageOID.SERVER_AUTH])
    with pytest.raises(devauth.DevAuthError, match="clientAuth"):
        devauth.verify(_headers(subca, leaf, key), "GET", PATH, [subca], now=NOW)


@pytest.fixture
def app_and_chain():
    subca, sk = _subca()
    app = FastAPI()
    app.include_router(ota_api.router)
    app.state.enroll_service = SimpleNamespace(cas=[SimpleNamespace(cert=subca)])
    return app, subca, sk


async def _get(app, headers):
    transport = httpx.ASGITransport(app=app)
    async with httpx.AsyncClient(transport=transport, base_url="http://t") as c:
        return await c.get("/api/v1/ota/device-auth", headers=headers)


async def test_endpoint_accepts_signed_download(app_and_chain):
    app, subca, sk = app_and_chain
    leaf, key = _leaf(subca, sk)
    h = _headers(subca, leaf, key, ts=int(time.time()))
    h |= {"X-Original-URI": PATH + "?x=1", "X-Original-Method": "GET"}
    r = await _get(app, h)
    assert r.status_code == 204
    assert r.headers["x-cb-device"] == "cb-005301"


async def test_endpoint_rejects_basic_and_unsigned(app_and_chain):
    app, *_ = app_and_chain
    r = await _get(app, {"Authorization": "Basic Zm9vOmJhcg==", "X-Original-URI": PATH})
    assert r.status_code == 401
    r = await _get(app, {"X-Original-URI": PATH})
    assert r.status_code == 401


async def test_endpoint_503_without_enrollment(app_and_chain):
    app, *_ = app_and_chain
    app.state.enroll_service = None
    assert (await _get(app, {"X-Original-URI": PATH})).status_code == 503
