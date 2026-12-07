"""test_devauth.py — CB-Sig verification in relay.py (pytest).

Builds a throwaway root → budka sub-CA → board leaf chain, signs requests the
way the firmware does (dev_auth.c) and checks what verify_device_sig accepts.

    pytest relay/test_devauth.py
"""

from __future__ import annotations

import base64
import datetime as dt
import time

import pytest
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

import relay

NOW = time.time()


def _name(cn: str) -> x509.Name:
    return x509.Name(
        [
            x509.NameAttribute(NameOID.ORGANIZATION_NAME, "example.com"),
            x509.NameAttribute(NameOID.COMMON_NAME, cn),
        ]
    )


def _cert(subject, issuer, key, issuer_key, *, ca: bool, eku=None, days=30):
    start = dt.datetime.fromtimestamp(NOW, dt.UTC) - dt.timedelta(days=1)
    b = (
        x509.CertificateBuilder()
        .subject_name(subject)
        .issuer_name(issuer)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(start)
        .not_valid_after(start + dt.timedelta(days=days))
        .add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True)
    )
    if eku:
        b = b.add_extension(x509.ExtendedKeyUsage(eku), critical=False)
    return b.sign(issuer_key, hashes.SHA256())


def _chain(subca_cn="Chytra Budka Sub-CA", leaf_cn="cb-005301", eku=None):
    root_key = ec.generate_private_key(ec.SECP256R1())
    root = _cert(_name("rfa Ansible CA"), _name("rfa Ansible CA"), root_key, root_key, ca=True)
    sub_key = ec.generate_private_key(ec.SECP256R1())
    subca = _cert(_name(subca_cn), root.subject, sub_key, root_key, ca=True)
    leaf_key = ec.generate_private_key(ec.SECP256R1())
    leaf = _cert(
        x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, leaf_cn)]),
        subca.subject,
        leaf_key,
        sub_key,
        ca=False,
        eku=eku or [ExtendedKeyUsageOID.SERVER_AUTH, ExtendedKeyUsageOID.CLIENT_AUTH],
    )
    return root, subca, leaf, leaf_key


def _headers(subca, leaf, key, method, path, ts):
    msg = f"CB-Sig-v1\n{method}\n{path}\n{ts}\n".encode()
    r, s = decode_dss_signature(key.sign(msg, ec.ECDSA(hashes.SHA256())))
    sig = r.to_bytes(32, "big") + s.to_bytes(32, "big")
    der = lambda c: base64.b64encode(c.public_bytes(serialization.Encoding.DER)).decode()  # noqa: E731
    return {
        "Authorization": f"CB-Sig ts={ts},sig={base64.b64encode(sig).decode()}",
        "X-CB-Cert": der(leaf),
        "X-CB-CA": der(subca),
    }


PATH = "/audio/chytra-budka-005301"


def test_valid_signature_returns_device_id():
    root, subca, leaf, key = _chain()
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW))
    dev = relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW)
    assert dev == "cb-005301"
    assert relay.stream_for_device(dev) == "chytra-budka-005301"


def test_any_budka_subca_under_the_root_passes():
    root, subca, leaf, key = _chain(subca_cn="Chytra Budka Sub-CA garage")
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW))
    assert relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW) == "cb-005301"


@pytest.mark.parametrize(
    "mutate, why",
    [
        (lambda h: {**h, "Authorization": "Bearer x"}, "no CB-Sig"),
        (lambda h: {k: v for k, v in h.items() if k != "X-CB-CA"}, "missing X-CB-CA"),
        (lambda h: {**h, "X-CB-Cert": "not base64!"}, "bad X-CB-Cert"),
    ],
)
def test_malformed_headers_rejected(mutate, why):
    root, subca, leaf, key = _chain()
    h = mutate(_headers(subca, leaf, key, "POST", PATH, int(NOW)))
    with pytest.raises(relay.DevAuthError, match=why):
        relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW)


def test_signature_is_bound_to_method_and_path():
    root, subca, leaf, key = _chain()
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW))
    with pytest.raises(relay.DevAuthError, match="bad signature"):
        relay.verify_device_sig(h, "POST", "/audio/chytra-budka-005302", [root], 300, now=NOW)
    with pytest.raises(relay.DevAuthError, match="bad signature"):
        relay.verify_device_sig(h, "GET", PATH, [root], 300, now=NOW)


def test_stale_timestamp_rejected():
    root, subca, leaf, key = _chain()
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW) - 301)
    with pytest.raises(relay.DevAuthError, match="skew"):
        relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW)


def test_foreign_root_rejected():
    _, subca, leaf, key = _chain()
    other_root, *_ = _chain()
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW))
    with pytest.raises(relay.DevAuthError, match="trusted root"):
        relay.verify_device_sig(h, "POST", PATH, [other_root], 300, now=NOW)


def test_non_budka_subca_rejected():
    # The rfa root signs other sub-CAs too; their leaves are not boards.
    root, subca, leaf, key = _chain(subca_cn="rfa Web Sub-CA")
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW))
    with pytest.raises(relay.DevAuthError, match="not a budka sub-CA"):
        relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW)


def test_leaf_without_client_auth_rejected():
    root, subca, leaf, key = _chain(eku=[ExtendedKeyUsageOID.SERVER_AUTH])
    h = _headers(subca, leaf, key, "POST", PATH, int(NOW))
    with pytest.raises(relay.DevAuthError, match="clientAuth"):
        relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW)


def test_key_not_matching_leaf_rejected():
    root, subca, leaf, _ = _chain()
    stranger = ec.generate_private_key(ec.SECP256R1())
    h = _headers(subca, leaf, stranger, "POST", PATH, int(NOW))
    with pytest.raises(relay.DevAuthError, match="bad signature"):
        relay.verify_device_sig(h, "POST", PATH, [root], 300, now=NOW)


def test_stream_binding():
    assert relay.stream_for_device("cb-005302") == "chytra-budka-005302"
    assert relay.stream_for_device("nope") is None
    assert relay.stream_for_device("cb-") is None
