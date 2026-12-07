"""Issuer selection across several budka sub-CAs by their name constraints."""

import shutil
import subprocess
import tempfile
from datetime import UTC, datetime, timedelta
from ipaddress import IPv4Address
from pathlib import Path

import pytest
from budka_manager import ca as ca_mod
from budka_manager.ca import CABundle, CAConfig, CSRRejected
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

NOW = datetime.now(UTC)


def _name(cn: str) -> x509.Name:
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def _ca_cert(cn, key, issuer_cert, issuer_key, permitted=None):
    b = (
        x509.CertificateBuilder()
        .subject_name(_name(cn))
        .issuer_name(issuer_cert.subject if issuer_cert else _name(cn))
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(NOW - timedelta(days=1))
        .not_valid_after(NOW + timedelta(days=365))
        .add_extension(
            x509.BasicConstraints(ca=True, path_length=None if not issuer_cert else 0),
            critical=True,
        )
        .add_extension(
            x509.KeyUsage(True, False, False, False, False, True, True, False, False), critical=True
        )
        .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
    )
    if issuer_cert is not None:
        ski = issuer_cert.extensions.get_extension_for_class(x509.SubjectKeyIdentifier).value
        b = b.add_extension(
            x509.AuthorityKeyIdentifier.from_issuer_subject_key_identifier(ski), critical=False
        )
    if permitted:
        b = b.add_extension(
            x509.NameConstraints([x509.DNSName(p) for p in permitted], None), critical=True
        )
    return b.sign(issuer_key or key, hashes.SHA256())


@pytest.fixture(scope="module")
def pki():
    root_key = ec.generate_private_key(ec.SECP256R1())
    root = _ca_cert("Test Root", root_key, None, None)
    main_key = ec.generate_private_key(ec.SECP256R1())
    main = _ca_cert(
        "Chytra Budka Sub-CA",
        main_key,
        root,
        root_key,
        [".home.example", ".cabin.example", ".local", "cb.example.com"],
    )
    grg_key = ec.generate_private_key(ec.SECP256R1())
    garage = _ca_cert("Chytra Budka Sub-CA garage", grg_key, root, root_key, [".test", ".local"])
    cas = [CABundle(cert=main, key=main_key), CABundle(cert=garage, key=grg_key)]
    cfg = CAConfig(
        cert_path=Path("unused"),
        key_path=Path("unused"),
        validity_days=90,
        permitted_suffixes=(".home.example", ".cabin.example", ".local", ".test"),
    )
    return root, cas, cfg


def _csr(cn: str, dns: list[str], ip: str = "192.0.2.100"):
    key = ec.generate_private_key(ec.SECP256R1())
    sans: list[x509.GeneralName] = [x509.DNSName(d) for d in dns]
    sans.append(x509.IPAddress(IPv4Address(ip)))
    return (
        x509.CertificateSigningRequestBuilder()
        .subject_name(_name(cn))
        .add_extension(x509.SubjectAlternativeName(sans), critical=False)
        .sign(key, hashes.SHA256())
    )


def _dns_sans(cert: x509.Certificate) -> list[str]:
    ext = cert.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
    return ext.get_values_for_type(x509.DNSName)


class VerificationError(Exception):
    pass


def _pem(c: x509.Certificate) -> bytes:
    return c.public_bytes(serialization.Encoding.PEM)


def _verify(root, leaf, issuer, host):
    """Path validation incl. nameConstraints with OpenSSL — the stack behind
    Python ssl (HA) and close to what browsers do. (cryptography's own
    verifier refuses the leading-dot ".test" constraint form that the real
    sub-CAs use, so it can't stand in here.)"""
    if shutil.which("openssl") is None:
        pytest.skip("openssl CLI not available")
    with tempfile.TemporaryDirectory() as d:
        dp = Path(d)
        (dp / "root.pem").write_bytes(_pem(root))
        (dp / "sub.pem").write_bytes(_pem(issuer.cert))
        (dp / "leaf.pem").write_bytes(_pem(leaf))
        r = subprocess.run(
            [
                "openssl",
                "verify",
                "-x509_strict",
                "-CAfile",
                dp / "root.pem",
                "-untrusted",
                dp / "sub.pem",
                "-verify_hostname",
                host,
                dp / "leaf.pem",
            ],
            capture_output=True,
            text=True,
        )
    if r.returncode != 0:
        raise VerificationError(r.stdout + r.stderr)


def test_home_domain_uses_primary(pki):
    root, cas, cfg = pki
    csr = _csr("cb-0a1b2c.home.example", ["cb-0a1b2c", "cb-0a1b2c.home.example", "cb-0a1b2c.local"])
    ca_mod.validate_csr(csr, "cb-0a1b2c", cfg)
    issuer = ca_mod.select_ca(csr, cas, cfg)
    assert issuer is cas[0]
    leaf = ca_mod.sign_csr(csr, issuer, cfg, subject_cn="cb-0a1b2c")
    assert _dns_sans(leaf) == ["cb-0a1b2c.home.example", "cb-0a1b2c.local"]
    _verify(root, leaf, issuer, "cb-0a1b2c.home.example")


def test_garage_domain_uses_grg_subca(pki):
    root, cas, cfg = pki
    csr = _csr("cb-0a1b2c.test", ["cb-0a1b2c", "cb-0a1b2c.test", "cb-0a1b2c.local"])
    ca_mod.validate_csr(csr, "cb-0a1b2c", cfg)
    issuer = ca_mod.select_ca(csr, cas, cfg)
    assert issuer is cas[1]
    leaf = ca_mod.sign_csr(csr, issuer, cfg, subject_cn="cb-0a1b2c")
    assert _dns_sans(leaf) == ["cb-0a1b2c.test", "cb-0a1b2c.local"]
    # A real path validator accepts it under the garage sub-CA's constraints …
    _verify(root, leaf, issuer, "cb-0a1b2c.test")
    # … and the primary sub-CA could never have produced a valid one.
    assert not cas[0].permits_dns("cb-0a1b2c.test")


def test_names_outside_chosen_issuer_are_dropped(pki):
    root, cas, cfg = pki
    # garage issuer can't cover .home.example; the leaf must not carry it (a validator
    # would reject the whole chain otherwise).
    csr = _csr("cb-0a1b2c.test", ["cb-0a1b2c.test", "cb-0a1b2c.home.example"])
    issuer = ca_mod.select_ca(csr, cas, cfg)
    leaf = ca_mod.sign_csr(csr, issuer, cfg, subject_cn="cb-0a1b2c")
    assert _dns_sans(leaf) == ["cb-0a1b2c.test"]
    _verify(root, leaf, issuer, "cb-0a1b2c.test")


def test_unknown_domain_rejected(pki):
    _, cas, cfg = pki
    cfg2 = CAConfig(cfg.cert_path, cfg.key_path, 90, (*cfg.permitted_suffixes, ".lab"))
    csr = _csr("cb-0a1b2c.lab", ["cb-0a1b2c.lab"])
    with pytest.raises(CSRRejected, match="no loaded sub-CA permits"):
        ca_mod.select_ca(csr, cas, cfg2)


def test_bare_cn_prefers_primary(pki):
    _, cas, cfg = pki
    csr = _csr("cb-0a1b2c", ["cb-0a1b2c", "cb-0a1b2c.local"])
    assert ca_mod.select_ca(csr, cas, cfg) is cas[0]


def test_wrong_issuer_fails_validation(pki):
    """Sanity check of the test harness: the primary sub-CA signing a .test
    name yields a chain a validator refuses."""
    root, cas, cfg = pki
    csr = _csr("cb-0a1b2c.test", ["cb-0a1b2c.test"])
    leaf = ca_mod.sign_csr(csr, cas[1], cfg, subject_cn="cb-0a1b2c")
    forged = (
        x509.CertificateBuilder()
        .subject_name(leaf.subject)
        .issuer_name(cas[0].cert.subject)
        .public_key(leaf.public_key())
        .serial_number(leaf.serial_number)
        .not_valid_before(leaf.not_valid_before_utc)
        .not_valid_after(leaf.not_valid_after_utc)
    )
    for ext in leaf.extensions:
        if isinstance(ext.value, x509.AuthorityKeyIdentifier):
            continue
        forged = forged.add_extension(ext.value, ext.critical)
    ski = cas[0].cert.extensions.get_extension_for_class(x509.SubjectKeyIdentifier).value
    forged = forged.add_extension(
        x509.AuthorityKeyIdentifier.from_issuer_subject_key_identifier(ski), critical=False
    ).sign(cas[0].key, hashes.SHA256())
    with pytest.raises(VerificationError, match=r"name constraint|permitted subtree"):
        _verify(root, forged, cas[0], "cb-0a1b2c.test")


def test_load_cas_checks_key_pairs(tmp_path, pki):
    _, cas, _ = pki
    for i, b in enumerate(cas):
        (tmp_path / f"ca{i}.pem").write_bytes(b.cert_pem)
        (tmp_path / f"ca{i}.key").write_bytes(
            b.key.private_bytes(
                serialization.Encoding.PEM,
                serialization.PrivateFormat.PKCS8,
                serialization.NoEncryption(),
            )
        )
    cfg = CAConfig(
        tmp_path / "ca0.pem",
        tmp_path / "ca0.key",
        90,
        (".home.example",),
        extra=((tmp_path / "ca1.pem", tmp_path / "ca1.key"),),
    )
    loaded = ca_mod.load_cas(cfg)
    assert [b.name for b in loaded] == ["Chytra Budka Sub-CA", "Chytra Budka Sub-CA garage"]
    bad = CAConfig(cfg.cert_path, tmp_path / "ca1.key", 90, (".home.example",))
    with pytest.raises(RuntimeError, match="is not the key of"):
        ca_mod.load_cas(bad)


def test_extra_ca_setting_forms():
    from budka_manager.settings import Settings

    s = Settings(ca_extra_certs=" /secrets/a.pem , /c/b.pem:/run/secrets/b_key ,")
    assert s.ca_extra_pairs == (
        (Path("/secrets/a.pem"), Path("/secrets/a.key")),
        (Path("/c/b.pem"), Path("/run/secrets/b_key")),
    )
