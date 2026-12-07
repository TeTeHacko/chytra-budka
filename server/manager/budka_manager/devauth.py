"""CB-Sig — a board proves who it is by signing the request with its
enrollment key (#31), instead of sending a secret compiled into the image.

    Authorization: CB-Sig ts=<unix seconds>,sig=<base64 r||s>
    X-CB-Cert:     <base64 DER leaf>
    X-CB-CA:       <base64 DER issuing sub-CA>

sig = raw 64-byte r||s ECDSA-P256-SHA256 over "CB-Sig-v1\\n<METHOD>\\n<path>\\n<ts>\\n".

The manager trusts exactly the sub-CAs it issues from, so the X-CB-CA must
be one of them byte for byte. The relay (relay/relay.py) runs the same check
but anchors on the rfa root, because it has no copy of the sub-CAs; keep the
two in step.
"""

from __future__ import annotations

import base64
import binascii
import time
from collections.abc import Mapping, Sequence

from cryptography import x509
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import encode_dss_signature
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

SIG_PREFIX = "CB-Sig-v1"
DEFAULT_MAX_SKEW_S = 300


class DevAuthError(Exception):
    pass


def _b64_der_cert(value: str | None, what: str) -> x509.Certificate:
    if not value:
        raise DevAuthError(f"missing {what}")
    try:
        return x509.load_der_x509_certificate(base64.b64decode(value, validate=True))
    except (ValueError, binascii.Error) as exc:
        raise DevAuthError(f"bad {what}: {exc}") from exc


def _cn(cert: x509.Certificate) -> str:
    attrs = cert.subject.get_attributes_for_oid(NameOID.COMMON_NAME)
    return str(attrs[0].value) if attrs else ""


def _der(cert: x509.Certificate) -> bytes:
    return cert.public_bytes(serialization.Encoding.DER)


def verify(
    headers: Mapping[str, str],
    method: str,
    path: str,
    trusted_subcas: Sequence[x509.Certificate],
    max_skew: float = DEFAULT_MAX_SKEW_S,
    now: float | None = None,
) -> str:
    """Return the board's device id (leaf CN) or raise DevAuthError."""
    now = time.time() if now is None else now
    auth = headers.get("Authorization") or headers.get("authorization") or ""
    if not auth.startswith("CB-Sig "):
        raise DevAuthError("no CB-Sig authorization")
    fields = dict(part.strip().split("=", 1) for part in auth[7:].split(",") if "=" in part)
    try:
        ts = int(fields["ts"])
        sig = base64.b64decode(fields["sig"], validate=True)
    except (KeyError, ValueError, binascii.Error) as exc:
        raise DevAuthError(f"malformed CB-Sig: {exc}") from exc
    if len(sig) != 64:
        raise DevAuthError("sig is not a 64-byte P-256 r||s")
    if abs(now - ts) > max_skew:
        raise DevAuthError(f"timestamp skew {now - ts:.0f}s")

    leaf = _b64_der_cert(headers.get("X-CB-Cert") or headers.get("x-cb-cert"), "X-CB-Cert")
    subca = _b64_der_cert(headers.get("X-CB-CA") or headers.get("x-cb-ca"), "X-CB-CA")
    if _der(subca) not in {_der(c) for c in trusted_subcas}:
        raise DevAuthError(f"issuer {_cn(subca)!r} is not one of our sub-CAs")
    try:
        leaf.verify_directly_issued_by(subca)
    except (ValueError, TypeError, InvalidSignature) as exc:
        raise DevAuthError("leaf not issued by the sub-CA") from exc
    if not (leaf.not_valid_before_utc.timestamp() <= now <= leaf.not_valid_after_utc.timestamp()):
        raise DevAuthError("leaf outside its validity period")
    try:
        eku = leaf.extensions.get_extension_for_class(x509.ExtendedKeyUsage).value
    except x509.ExtensionNotFound as exc:
        raise DevAuthError("leaf without extendedKeyUsage") from exc
    if ExtendedKeyUsageOID.CLIENT_AUTH not in eku:
        raise DevAuthError("leaf lacks clientAuth")

    pub = leaf.public_key()
    if not isinstance(pub, ec.EllipticCurvePublicKey):
        raise DevAuthError("leaf key is not EC")
    msg = f"{SIG_PREFIX}\n{method}\n{path}\n{ts}\n".encode()
    try:
        der_sig = encode_dss_signature(
            int.from_bytes(sig[:32], "big"), int.from_bytes(sig[32:], "big")
        )
        pub.verify(der_sig, msg, ec.ECDSA(hashes.SHA256()))
    except InvalidSignature as exc:
        raise DevAuthError("bad signature") from exc
    return _cn(leaf)
