"""
Phase A HIL fixtures — talk to a powered-on bench board over the
network. Future iterations will layer pytest-embedded on top of this
to add flash/monitor; the fixtures here are designed to stay valid
either way (HTTP/MQTT fixtures don't care whether the firmware came
from a USB flash or an OTA pull).

Environment overrides:
  CB_HIL_BOARD   — which wiring manifest (boards/<id>.toml) the run uses;
                   default cb-ex01, the bench (#131). Its MAC picks the
                   default port.
  CB_BENCH_PORT  — udev symlink, e.g. /dev/esp32-aabbccddee01.
                   Asserted to be a symlink so a bare /dev/ttyACMn
                   (which shuffles across replug) fails fast.
  CB_BENCH_IP    — overrides the IP discovered from the symlink MAC.
                   The default IP map is hardcoded for the two bench
                   boards the user has on hand; override for a new
                   board until that map grows.
  CB_MQTT_HOST   — broker host, default cb.example.com (the fleet broker).
  CB_MQTT_PORT   — broker port, default 8883 (mTLS).
  CB_MQTT_CERT / CB_MQTT_KEY / CB_MQTT_CAFILE — client certificate for the
                   mTLS listener; defaults to server/secrets/hil-runner.*
                   plus ca_chain.pem. Issue one with
                   server/scripts/issue-client-cert.sh hil-runner. The ACL
                   scopes that identity to the bench board only.
  CB_MQTT_USER / CB_MQTT_PASS — username/password instead, for pointing the
                   suite at a plain local broker. Only used when no client
                   certificate is present.

`bench_port` asserts the symlink target IS the bench board, not the
field board, before any test runs — this is the same allowlist idea
as tools/flash_safe.sh but enforced from the test side, so a stray
CB_BENCH_PORT=/dev/esp32-aabbccddee02 can't run a test that might
reboot the field unit.
"""

from __future__ import annotations

import json
import os
import re
import socket
import subprocess
import sys
import time
from collections.abc import Callable, Iterator
from pathlib import Path

import hil_board
import httpx
import paho.mqtt.client as mqtt
import pytest

# ── Bench identity ────────────────────────────────────────────────────────

# Allowed bench MAC suffixes (lowercase, no colons). Keep in sync with
# tools/devices.txt. Field boards (OTA-only) must NOT appear here.
BENCH_ALLOWLIST: dict[str, str] = {
    # Prefer the .lan hostname when possible (DHCP-stable, survives
    # router renumbering); the IP here is just the fallback for hosts
    # without local DNS. Update via `host cb-<id>.lan`.
    "aabbccddee01": "198.51.100.90",  # cb-ex01 — USB test rig
    "aabbccddee03": "198.51.100.107",  # cb-ex03 — onboarded 2026-07-10
    "aabbccddee04": "198.51.100.108",  # cb-ex04 — onboarded 2026-07-10
    "aabbccddee05": "198.51.100.109",  # cb-ex05 — onboarded 2026-07-10
}


def _default_port() -> str:
    """/dev/esp32-<mac> of the manifest's board (#131)."""
    return f"/dev/esp32-{hil_board.current().mac}"


# The fleet broker. Tests used to default to the house HA broker on
# 192.0.2.5 — that one carries zigbee2mqtt and the rest of the home, and
# leaning on it for firmware tests was borrowing a production service. 8883 is
# the port the fleet already exposes, so testing against the real thing costs
# nothing extra; the runner authenticates with its own scoped certificate.
FIELD_MACS = {"aabbccddee02"}  # OTA-only — never a HIL target, whatever a list says
_DEVICES_TXT = Path(__file__).resolve().parents[2] / "tools" / "devices.txt"


def _hil_allowed(mac: str) -> bool:
    """A board HIL may reboot: on BENCH_ALLOWLIST, or on flash_safe's
    devices.txt (where a new board — the rev4.3s — gets added once, #131).
    The field board never."""
    if mac in FIELD_MACS:
        return False
    if mac in BENCH_ALLOWLIST:
        return True
    try:
        lines = _DEVICES_TXT.read_text().splitlines()
    except OSError:
        return False
    return any(ln.split("#", 1)[0].strip().lower() == mac for ln in lines)


DEFAULT_MQTT_HOST = "cb.example.com"
DEFAULT_MQTT_PORT = 8883

_SECRETS_DIR = Path(__file__).resolve().parents[3] / "server" / "secrets"
DEFAULT_MQTT_CERT = _SECRETS_DIR / "hil-runner.pem"
DEFAULT_MQTT_KEY = _SECRETS_DIR / "hil-runner.key"
DEFAULT_MQTT_CAFILE = _SECRETS_DIR / "ca_chain.pem"


def _mqtt_auth(cli) -> None:
    """Apply mTLS (preferred) or username/password to a paho client.

    A client certificate is how the runner reaches the fleet broker. Falling
    back to username/password keeps a plain local broker usable — set
    CB_MQTT_USER/CB_MQTT_PASS and point CB_MQTT_HOST/PORT at it.
    """
    cert = Path(os.environ.get("CB_MQTT_CERT", DEFAULT_MQTT_CERT))
    key = Path(os.environ.get("CB_MQTT_KEY", DEFAULT_MQTT_KEY))
    cafile = Path(os.environ.get("CB_MQTT_CAFILE", DEFAULT_MQTT_CAFILE))
    if cert.exists() and key.exists() and cafile.exists():
        cli.tls_set(ca_certs=str(cafile), certfile=str(cert), keyfile=str(key))
        return
    user = os.environ.get("CB_MQTT_USER")
    pw = os.environ.get("CB_MQTT_PASS")
    if not user or not pw:
        pytest.skip(
            f"no MQTT client certificate at {cert} and no CB_MQTT_USER/"
            "CB_MQTT_PASS — issue one with "
            "server/scripts/issue-client-cert.sh hil-runner"
        )
    cli.username_pw_set(user, pw)


@pytest.fixture(scope="session")
def bench_port() -> str:
    """Validated symlink path to the bench board's USB serial.

    Fails fast if the path isn't a symlink (raw ttyACMn shuffles) or
    if its MAC tail isn't in the bench allowlist. This is the same
    allowlist idea as tools/flash_safe.sh — defensive against a
    distracted env var pointing at the field board.
    """
    port = os.environ.get("CB_BENCH_PORT") or _default_port()
    if not os.path.exists(port):
        pytest.skip(f"bench port {port} not present — is the board plugged in?")
    if not os.path.islink(port):
        pytest.fail(
            f"{port} is not a symlink. Use /dev/esp32-<mac> per the udev rule "
            "in host/README.md; raw /dev/ttyACMn shuffles across replug."
        )
    name = os.path.basename(port)
    m = re.match(r"^esp32-([0-9a-f]{12})$", name)
    if not m:
        pytest.fail(f"{port} basename '{name}' does not match esp32-<12-hex-mac>")
    mac = m.group(1)
    if not _hil_allowed(mac):
        pytest.fail(
            f"MAC {mac} is not on the HIL bench allowlist. Field boards stay "
            "off this list so tests can't accidentally reboot a deployed unit."
        )
    return port


@pytest.fixture(scope="session")
def bench_mac(request) -> str:
    """Bench MAC tail (12 hex, lowercase, no colons).

    Primary source: the USB symlink basename from `bench_port`. Fallback:
    `CB_BENCH_MAC=<12hex>` env var — lets tests that only need WiFi /
    MQTT / HTTP run when the bench is powered but not plugged in over
    USB (e.g. battery-only deployment under continuous observation).
    Either way the MAC must be on the allowlist.
    """
    env_mac = os.environ.get("CB_BENCH_MAC", "").lower()
    if env_mac:
        if not _hil_allowed(env_mac):
            pytest.fail(f"CB_BENCH_MAC={env_mac!r} is not on the bench allowlist.")
    else:
        # No env override → derive from the USB port symlink.
        port: str = request.getfixturevalue("bench_port")
        env_mac = os.path.basename(port).removeprefix("esp32-")
    board = hil_board.current()
    if env_mac != board.mac:
        pytest.fail(
            f"the run targets {env_mac} but the manifest {board.path.name} is for "
            f"{board.mac} — set CB_HIL_BOARD to the board you are testing"
        )
    return env_mac


@pytest.fixture(scope="session")
def bench_id(bench_mac: str) -> str:
    """Per-device MQTT root, e.g. cb-ex01."""
    # firmware/main/device_id.c renders the last 3 MAC bytes as 6 lowercase
    # hex (no separator) → suffix; id = "cb-<suffix>". bench_mac is the 12-hex
    # MAC, so the last 3 bytes are chars 6..12.
    tail = bench_mac[6:12]
    return f"cb-{tail}"


@pytest.fixture(scope="session")
def bench_ip(bench_mac: str, provisioned_sta: str | None, board_wired) -> str:
    """IPv4 of the bench.

    In the lifecycle run this is the DHCP address the board picked up *after*
    the provision step (`provisioned_sta` discovers it by MAC). CB_BENCH_IP
    overrides; the allowlist entry is the last-resort fallback for ad-hoc runs
    against an already-provisioned board on the legacy VLAN.
    """
    if os.environ.get("CB_BENCH_IP"):
        ip = os.environ["CB_BENCH_IP"]
    elif provisioned_sta:
        ip = provisioned_sta
    else:
        ip = BENCH_ALLOWLIST.get(bench_mac, "")
    if ip:
        _wait_https_up(ip, timeout=90.0)  # board_wired may have just rebooted it
    return ip


# ── HTTP ──────────────────────────────────────────────────────────────────


@pytest.fixture(scope="session")
def http_basic_creds_optional() -> tuple[str, str] | None:
    """Web-admin (user, pass) from CB_HTTP_USER/CB_HTTP_PASS, else None (the
    bench runs with the gate off). Unlike http_basic_creds this does NOT skip —
    used to auto-auth the `http` client so it works whether or not the gate is
    on. Nothing comes from the firmware tree: the image has no login (#31)."""
    u = os.environ.get("CB_HTTP_USER")
    p = os.environ.get("CB_HTTP_PASS")
    return (u, p) if u and p else None


@pytest.fixture
def http(bench_ip: str, http_basic_creds_optional) -> Iterator[httpx.Client]:
    """Client for the bench web server as a logged-in operator sees it.

    Targets HTTPS and follows the :80→:443 redirect that an enrolled board
    serves (verify=False — the leaf is signed by the private rfa CA the test
    host doesn't trust), and carries the web-admin basic-auth creds so gated
    endpoints (/selftest, /capture, /stream.mjpg, …) return 200 for the smoke /
    contract tests. Tests that need UNauthenticated or scheme-specific behaviour
    use the `https` fixture with an explicit auth= instead.

    Function-scoped — each test gets a fresh connection pool. 5 s default
    timeout; longer ops (capture, OTA dry-run) pass timeout= explicitly.
    """
    with httpx.Client(
        base_url=f"https://{bench_ip}",
        verify=False,
        timeout=10.0,
        follow_redirects=True,
        auth=http_basic_creds_optional,
    ) as client:
        yield client


@pytest.fixture
def https(bench_ip: str) -> Iterator[httpx.Client]:
    """httpx.Client over HTTPS (:443), for tests that need the basic-auth
    gate active (the gate is HTTPS-only). verify=False because the leaf is
    signed by the per-fleet private rfa CA the test host doesn't trust;
    follow_redirects so a :80 hit lands on :443. Skips if HTTPS isn't up
    (board not enrolled — gate inactive, nothing to test)."""
    client = httpx.Client(
        base_url=f"https://{bench_ip}",
        verify=False,
        timeout=12.0,
        follow_redirects=True,
    )
    try:
        client.get("/", timeout=8.0)
    except httpx.HTTPError as e:
        client.close()
        pytest.skip(f"HTTPS not reachable on {bench_ip}:443 ({e}) — board not enrolled?")
    yield client
    client.close()


# ── AP-mode (onboarding portal) join, on the HIL host's wlan0 ──────────────
#
# The recovery / unprovisioned AP portal lives at 172.31.4.1 and is only
# reachable by JOINING the bench's SoftAP. With a single wlan0 that means
# disconnecting the host from its station LAN for the duration — invasive, so
# it's confined to the `ap_join` fixture used by @ap_mode tests. nmcli does the
# switching; the prior connection is restored on teardown. Everything skips
# gracefully if nmcli is absent or the AP can't be joined (e.g. the bench is
# currently provisioned/STA, not in AP mode).

AP_PORTAL_URL = "http://172.31.4.1"


def _nm(*args: str, timeout: float = 30.0) -> subprocess.CompletedProcess:
    return subprocess.run(["nmcli", *args], capture_output=True, text=True, timeout=timeout)


def _wifi_device() -> str | None:
    """The machine's WiFi interface, whatever NetworkManager calls it.

    This used to be hardcoded to "wlan0". On a predictable-names host it is
    wls17 / wlp3s0 / …, so the lookup below always came back empty, `prev` was
    always None, and the post-test reconnect became a no-op — the runner stayed
    parked on the bench's own AP. Every HTTP test then failed with "no route to
    host" while the board was perfectly healthy.
    """
    try:
        r = _nm("-t", "-f", "DEVICE,TYPE", "device")
    except (FileNotFoundError, subprocess.SubprocessError):
        return None
    for line in r.stdout.splitlines():
        dev, _, typ = line.rpartition(":")
        if typ == "wifi":
            return dev
    return None


def _active_wifi_con() -> str | None:
    """Name of the connection currently up on the WiFi interface."""
    dev = _wifi_device()
    if not dev:
        return None
    try:
        r = _nm("-t", "-f", "NAME,DEVICE", "connection", "show", "--active")
    except (FileNotFoundError, subprocess.SubprocessError):
        return None
    for line in r.stdout.splitlines():
        name, _, d = line.rpartition(":")  # rpartition: names may contain ':'
        if d == dev:
            return name
    return None


def _station_con() -> str | None:
    """The connection to return to after visiting a bench AP.

    Not simply "whatever was active": a run that died mid-test leaves the host
    on a bench AP, and restoring *that* would strand it again. Prefer the
    station network the boards are provisioned onto (CB_PROVISION_SSID, which
    is also the LAN the HTTP tests need to reach), and only fall back to the
    active connection when it is not itself a bench AP.
    """
    ssid = os.environ.get("CB_PROVISION_SSID")
    if ssid:
        try:
            r = _nm("-t", "-f", "NAME,TYPE", "connection", "show")
            for line in r.stdout.splitlines():
                name, _, typ = line.rpartition(":")
                if "wireless" in typ and name == ssid:
                    return name
        except (FileNotFoundError, subprocess.SubprocessError):
            pass
    active = _active_wifi_con()
    if active and not re.match(r"^(cb-[0-9a-f]{6}|chytra-budka-)", active):
        return active
    return None


def _join_ap(ssid: str, password: str, tries: int = 5) -> bool:
    """Connect wlan0 to the bench AP (retry — nmcli scan cache is flaky)."""
    for _ in range(tries):
        try:
            _nm("device", "wifi", "rescan")
            time.sleep(4)
            j = _nm("-w", "25", "device", "wifi", "connect", ssid, "password", password)
        except (FileNotFoundError, subprocess.SubprocessError):
            return False
        out = (j.stdout + j.stderr).lower()
        if "successfully" in out or "activated" in out:
            return True
    return False


def _reconnect(name: str | None, tries: int = 3) -> bool:
    """Bring the station connection back up and CONFIRM it took.

    Verified, not fire-and-forget: leaving the runner on a bench AP makes every
    later HTTP test fail with "no route to host", which reads like a dead board
    rather than a host still attached to the wrong network.
    """
    if not name:
        return False
    for _ in range(tries):
        try:
            _nm("connection", "up", name)
        except (FileNotFoundError, subprocess.SubprocessError):
            return False
        time.sleep(3)
        if _active_wifi_con() == name:
            return True
    print(
        f"[hil] WARNING: could not restore WiFi connection {name!r}; "
        "the runner may still be on the bench AP",
        file=sys.stderr,
    )
    return False


def _read_onboard_ap_pass(port: str, timeout: float = 45.0) -> str | None:
    """Read the bench's per-boot RANDOM SoftAP password from its serial console.

    A display-equipped unprovisioned bench uses a random AP password (so a fresh
    board isn't reachable on the public default) and shows it only on the OLED
    QR — unknowable to this serial-free harness. The firmware also echoes it to
    the LOCAL console every ~30 s while in the onboarding portal
    ("onboarding AP creds ... pass=<…>"), which we parse here. Best-effort:
    returns None if pyserial is absent, the port won't open, or no creds line
    appears within `timeout` (caller then falls back to the compiled default)."""
    try:
        import serial  # pyserial — optional dep (see requirements.txt)
    except ImportError:
        return None
    pat = re.compile(rb"onboarding AP creds.*pass=([a-z0-9]+)")
    try:
        ser = serial.Serial()
        ser.port = port
        ser.baudrate = 115200
        ser.timeout = 1.0
        # NOTE: opening the S3's USB-serial-JTAG port RESETS the board (a known
        # quirk — see memory/project_oled_bmp388). That's fine: we read through
        # the ~15 s reboot and grab the creds line the firmware logs on the AP
        # boot (and every ~30 s after). DTR/RTS left deasserted so we at least
        # don't hold it in reset / drop it into the download stub.
        ser.dtr = False
        ser.rts = False
        ser.open()
    except Exception:
        return None
    try:
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                line = ser.readline()
            except Exception:
                break
            m = pat.search(line)
            if m:
                return m.group(1).decode()
    finally:
        try:
            ser.close()
        except Exception:
            pass
    return None


def _resolve_ap_pass(port: str | None) -> str:
    """AP password to join the bench SoftAP: explicit CB_AP_PASS override, else
    the per-boot random password read from the bench console (display-equipped
    onboarding bench), else the compiled default (display-less bench). No port
    (a board on J1 only, CB_BENCH_MAC): straight to the default."""
    env = os.environ.get("CB_AP_PASS")
    if env:
        return env
    return (port and _read_onboard_ap_pass(port)) or "chytrabudka"


def _optional_port(request) -> str | None:
    """The bench USB port, or None when the board has none (CB_BENCH_MAC run).
    Provisioning needs the port only to read a display board's random AP
    password; requiring it skipped provisioning on a USB-less board right
    after reset_board had factory-reset it, which left cb-ex04 stranded in
    its SoftAP (#202)."""
    try:
        return request.getfixturevalue("bench_port")
    except pytest.skip.Exception:
        return None


@pytest.fixture(scope="session")
def ap_ssid(bench_id: str) -> str:
    """The bench AP SSID. AP_SSID_FMT is "cb-%s" with the device-id suffix,
    which equals bench_id. Override with CB_AP_SSID."""
    return os.environ.get("CB_AP_SSID", bench_id)


@pytest.fixture(scope="session")
def ap_pass(request) -> str:
    """Bench AP WPA2 password. CB_AP_PASS override → the per-boot random
    onboarding password read from the console (display-equipped bench) → the
    compiled default. See _resolve_ap_pass / _read_onboard_ap_pass."""
    return _resolve_ap_pass(_optional_port(request))


@pytest.fixture
def ap_join(ap_ssid: str, ap_pass: str) -> Iterator[httpx.Client]:
    """Join the bench AP on wlan0 and yield an httpx.Client for the portal
    (http://172.31.4.1). Restores the prior wlan0 connection on teardown.
    Skips if the AP can't be joined (bench not in AP mode / no nmcli)."""
    prev = _station_con()
    if not _join_ap(ap_ssid, ap_pass):
        _reconnect(prev)
        pytest.skip(
            f"could not join bench AP {ap_ssid!r} — is the bench in AP/"
            "unprovisioned mode and is nmcli available on the host?"
        )
    time.sleep(3)
    client = httpx.Client(base_url=AP_PORTAL_URL, timeout=15.0)
    try:
        yield client
    finally:
        client.close()
        _reconnect(prev)


@pytest.fixture(scope="session")
def provision_creds() -> dict[str, str]:
    """Real WiFi creds for the provisioning test, from the environment. Set
    CB_PROVISION_SSID + CB_PROVISION_PSK (e.g. exported from NetworkManager
    without echoing). Skips when absent so the test never hard-codes a secret."""
    ssid = os.environ.get("CB_PROVISION_SSID")
    psk = os.environ.get("CB_PROVISION_PSK")
    if not ssid or not psk:
        pytest.skip("set CB_PROVISION_SSID + CB_PROVISION_PSK to run the provisioning test")
    return {"ssid": ssid, "psk": psk}


@pytest.fixture(scope="session")
def http_basic_creds() -> dict[str, str]:
    """Web-admin (HTTP basic-auth) username/password from CB_HTTP_USER /
    CB_HTTP_PASS. Skips when unset (the bench's gate is off by default)."""
    u = os.environ.get("CB_HTTP_USER")
    p = os.environ.get("CB_HTTP_PASS")
    if not u or not p:
        pytest.skip("CB_HTTP_USER/CB_HTTP_PASS unset — bench web-auth gate is off")
    return {"user": u, "password": p}


# ── MQTT ──────────────────────────────────────────────────────────────────


class _MqttRecorder:
    """Records messages on subscribed topics for wait_for() lookups.

    paho's loop_start() runs callbacks on a background thread; we
    just stash every (topic, payload, timestamp) into a list under a
    lock so tests can call wait_for() to poll for the value they
    care about without writing their own threading boilerplate.
    """

    def __init__(self, client: mqtt.Client):
        self._client = client
        self._messages: list[tuple[str, bytes, float]] = []
        import threading

        self._lock = threading.Lock()
        client.on_message = self._on_message

    def _on_message(self, _c, _u, msg: mqtt.MQTTMessage) -> None:
        with self._lock:
            self._messages.append((msg.topic, msg.payload, time.time()))

    def wait_for(
        self,
        topic: str,
        predicate: Callable[[bytes], bool] = lambda _: True,
        *,
        timeout: float = 10.0,
        since: float = 0.0,
    ) -> bytes:
        """Wait until a message matching `predicate` arrives on `topic`.

        `since` lets a test ignore retained values older than a known
        timestamp (e.g. set right before publishing a cmd). Returns the
        raw payload, raises TimeoutError on timeout.
        """
        deadline = time.time() + timeout
        while time.time() < deadline:
            with self._lock:
                for t, payload, ts in self._messages:
                    if t == topic and ts >= since and predicate(payload):
                        return payload
            time.sleep(0.05)
        raise TimeoutError(f"no message on {topic!r} matching predicate within {timeout}s")

    def latest(self, topic: str) -> bytes | None:
        """Latest payload seen on `topic`, or None if never seen."""
        with self._lock:
            for t, payload, _ in reversed(self._messages):
                if t == topic:
                    return payload
        return None


@pytest.fixture(scope="session")
def mqtt_creds() -> dict[str, str]:
    """Username/password pair from env — may be empty.

    Only used when there is no client certificate (see _mqtt_auth), so a
    missing pair is not fatal: the fleet broker authenticates the runner with
    mTLS. _mqtt_auth is the one that decides and skips if neither is usable.
    """
    user = os.environ.get("CB_MQTT_USER")
    pw = os.environ.get("CB_MQTT_PASS")
    return {"user": user or "", "password": pw or ""}


@pytest.fixture
def mqtt_rec(
    bench_id: str, mqtt_creds: dict[str, str], provisioned_sta: str | None, board_wired
) -> Iterator[_MqttRecorder]:
    """paho-mqtt client subscribed to <bench_id>/# with a _MqttRecorder.

    Function-scoped to keep tests independent — each test starts with
    only the retained messages the broker replays on subscribe, no
    leakage from a prior test's transient publishes.

    Depends on `provisioned_sta` because the session opens with a factory reset
    (reset_board): the board is in its SoftAP and off the station LAN until
    something provisions it, so a board reachable over MQTT is a precondition
    here, not an assumption. Most MQTT-only modules never ask for `bench_ip`, so
    without this they could only ever pass as part of a full run that happened to
    include test_provision — alone, they factory-reset the bench and then timed
    out waiting for a board that was sitting in AP mode. Session-scoped, so in a
    full run this is the cache entry test_provision already created (and the
    phase ordering in pytest_collection_modifyitems still runs the @ap_mode
    tests, which want the AP up, before any of this).
    """
    host = os.environ.get("CB_MQTT_HOST", DEFAULT_MQTT_HOST)
    port = int(os.environ.get("CB_MQTT_PORT", DEFAULT_MQTT_PORT))

    # paho-mqtt 2.x requires callback_api_version; we pinned >=2.1 in
    # requirements.txt. Pyright sometimes runs against stale 1.x stubs
    # that don't know about CallbackAPIVersion — silence it here, the
    # runtime check in pip install enforces the actual minimum.
    client = mqtt.Client(  # type: ignore[call-arg]
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,  # type: ignore[attr-defined]
        client_id=f"hil-{os.getpid()}-{int(time.time())}",
    )
    _mqtt_auth(client)

    try:
        client.connect(host, port, keepalive=30)
    except (OSError, socket.gaierror) as e:
        pytest.skip(f"MQTT broker {host}:{port} unreachable: {e}")

    rec = _MqttRecorder(client)
    client.subscribe(f"{bench_id}/#")
    client.loop_start()
    # Give the broker a moment to replay retained messages.
    time.sleep(0.5)
    try:
        yield rec
    finally:
        client.loop_stop()
        client.disconnect()


@pytest.fixture
def cfg(mqtt_rec: _MqttRecorder, bench_id: str):
    """Setter for cmd/cfg/<key> with state/cfg/<key> echo verification.

    Usage:
        cfg("pir_enabled", "ON")
        cfg("vad_thr_dbfs", "-40")

    Publishes the value, waits up to 15s for the retained state echo
    to confirm the device accepted + persisted it. Returns the
    decoded echo string.

    The round-trip is normally ~0.2-0.8s; the generous default absorbs
    intermittent multi-second stalls on this bench (a cfg whose apply hook
    reconfigures the wedge-prone bus1 I2C — e.g. pin_d6/pin_d7 — or the
    prio-1 supervisor being momentarily starved). 5s was too tight and flaked
    different cfg-using tests run to run; the field round-trip is unaffected.
    """

    def _set(key: str, value: str | int | float, *, timeout: float = 15.0) -> str:
        sent_at = time.time()
        payload = str(value)
        mqtt_rec._client.publish(f"{bench_id}/cmd/cfg/{key}", payload, qos=1, retain=False)
        echo = mqtt_rec.wait_for(
            f"{bench_id}/state/cfg/{key}",
            lambda p: p.decode() == payload,
            timeout=timeout,
            since=sent_at,
        )
        return echo.decode()

    return _set


# ── Lifecycle: reset → AP phase → provision → STA phase ───────────────────
#
# The end-to-end flow the deploy gate runs (firmware/tests/hil/README.md):
#   0. reset_board (autouse) — factory-reset over MQTT → board boots
#      unprovisioned into the AP onboarding portal.
#   1. @ap_mode tests — the complete AP/onboarding suite (joins the SoftAP).
#   2. provisioned_sta — POST the station creds on /wifi, wait for STA + MQTT
#      online, discover the DHCP IP by MAC (the AP→STA transition is a test).
#   3. @sta_mode tests + everything unmarked — the complete connected suite
#      against the discovered IP.
# pytest_collection_modifyitems (below) enforces that order.


def _mqtt_client(client_id: str, mqtt_creds: dict) -> mqtt.Client | None:
    host = os.environ.get("CB_MQTT_HOST", DEFAULT_MQTT_HOST)
    port = int(os.environ.get("CB_MQTT_PORT", DEFAULT_MQTT_PORT))
    cli = mqtt.Client(  # type: ignore[call-arg]
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,  # type: ignore[attr-defined]
        client_id=client_id,
    )
    _mqtt_auth(cli)
    try:
        cli.connect(host, port, keepalive=30)
    except (OSError, socket.gaierror):
        return None
    return cli


def _wait_availability(bench_id, mqtt_creds, want: bytes, *, timeout, since=0.0) -> bool:
    """Wait until <bench_id>/state/availability == want. False on timeout.

    Keeps retrying the *connection* until the deadline instead of giving up the
    moment the first attempt fails. Callers reach here right after the host has
    hopped off the bench AP back onto the LAN, and name resolution is routinely
    still broken for a few seconds afterwards — a single failed connect used to
    return False instantly, which the fixtures then reported as "the board never
    came back", sending you to debug firmware that was already online.
    """
    deadline = time.time() + timeout
    connected_at_least_once = False
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            log_hint = " (never reached the broker at all)" if not connected_at_least_once else ""
            print(
                f"[hil] {bench_id}/state/availability != {want!r} within {timeout:.0f}s{log_hint}",
                file=sys.stderr,
            )
            return False
        cli = _mqtt_client(f"hil-wait-{os.getpid()}-{int(time.time())}", mqtt_creds)
        if cli is None:
            time.sleep(min(3.0, max(0.5, remaining)))
            continue
        connected_at_least_once = True
        rec = _MqttRecorder(cli)
        cli.subscribe(f"{bench_id}/state/availability")
        cli.loop_start()
        try:
            rec.wait_for(
                f"{bench_id}/state/availability",
                lambda p: p.strip() == want,
                timeout=deadline - time.time(),
                since=since,
            )
            return True
        except TimeoutError:
            return False
        finally:
            cli.loop_stop()
            cli.disconnect()


def _set_cfg_verified(bench_id, mqtt_creds, key, value, *, tries=6, per_try=8.0) -> bool:
    """Publish cmd/cfg/<key>=value and CONFIRM the state/cfg/<key> echo matches,
    retrying. Returns True once confirmed, False if it never echoed. Survives the
    reconnect blips that silently drop a fire-and-forget publish (the bug that
    let the bench self-OTA to a stale server image before ota_enabled=OFF took)."""
    cli = _mqtt_client(f"hil-cfg-{os.getpid()}-{int(time.time())}", mqtt_creds)
    if cli is None:
        return False
    rec = _MqttRecorder(cli)
    cli.subscribe(f"{bench_id}/state/cfg/{key}")
    cli.loop_start()
    try:
        for _ in range(tries):
            sent = time.time()
            cli.publish(f"{bench_id}/cmd/cfg/{key}", value, qos=1, retain=False)
            try:
                rec.wait_for(
                    f"{bench_id}/state/cfg/{key}",
                    lambda p: p.decode().strip() == value,
                    timeout=per_try,
                    since=sent,
                )
                return True
            except TimeoutError:
                continue
        return False
    finally:
        cli.loop_stop()
        cli.disconnect()


def _set_web_login_verified(bench_id, mqtt_creds, body: dict, *, tries=4, per_try=8.0) -> bool:
    """cmd/auth `body` and CONFIRM the state/auth answer ("set"/"reset"),
    retrying like _set_cfg_verified. The password travels only in the publish;
    nothing here prints it."""
    cli = _mqtt_client(f"hil-auth-{os.getpid()}-{int(time.time())}", mqtt_creds)
    if cli is None:
        return False
    rec = _MqttRecorder(cli)
    cli.subscribe(f"{bench_id}/state/auth")
    cli.loop_start()
    want = b'"reset"' if body.get("reset") else b'"set"'
    try:
        for _ in range(tries):
            sent = time.time()
            cli.publish(f"{bench_id}/cmd/auth", json.dumps(body), qos=1, retain=False)
            try:
                rec.wait_for(
                    f"{bench_id}/state/auth", lambda p: want in p, timeout=per_try, since=sent
                )
                return True
            except TimeoutError:
                continue
        return False
    finally:
        cli.loop_stop()
        cli.disconnect()


def _host_wlan_subnet() -> str | None:
    try:
        r = subprocess.run(
            ["ip", "-4", "addr", "show", "wlan0"], capture_output=True, text=True, timeout=5
        )
    except (FileNotFoundError, subprocess.SubprocessError):
        return None
    m = re.search(r"inet (\d+\.\d+\.\d+)\.\d+/\d+", r.stdout)
    return f"{m.group(1)}.0/24" if m else None


def _discover_ip_by_mac(mac12: str, *, tries: int = 8) -> str | None:
    """Find the bench's current IPv4 on the host's wlan0 subnet by MAC.

    The board's DHCP address on the station LAN isn't known ahead of time, so
    after provisioning we sweep the subnet (nmap if present) and match the MAC
    in `ip neigh`. mac12 e.g. 'aabbccddee01'."""
    import shutil

    mac = ":".join(mac12[i : i + 2] for i in range(0, 12, 2)).lower()
    subnet = _host_wlan_subnet()
    have_nmap = bool(shutil.which("nmap"))
    for _ in range(tries):
        if subnet and have_nmap:
            try:
                subprocess.run(
                    ["nmap", "-sn", "-n", "-T4", subnet], capture_output=True, text=True, timeout=90
                )
            except subprocess.SubprocessError:
                pass
        try:
            r = subprocess.run(["ip", "neigh"], capture_output=True, text=True, timeout=5)
            for line in r.stdout.splitlines():
                if mac in line.lower() and "FAILED" not in line:
                    return line.split()[0]
        except (FileNotFoundError, subprocess.SubprocessError):
            pass
        time.sleep(3)
    return None


def _wait_https_up(ip: str, *, timeout: float = 150.0) -> bool:
    """Poll https://ip/ until the TLS handshake succeeds.

    A factory reset wipes the device cert; the board re-enrolls on its first STA
    boot and serves plain HTTP (:80) until the new cert lands, then HTTPS (:443).
    Waiting here keeps the @sta_mode HTTPS suite from racing the re-enrollment.
    Returns True once HTTPS answers; False on timeout (the STA tests then surface
    the enrollment failure themselves)."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            r = httpx.get(f"https://{ip}/", verify=False, timeout=8.0, follow_redirects=False)
            if r.status_code in (200, 301, 401):
                return True
        except httpx.HTTPError:
            pass
        time.sleep(4)
    return False


def _read_cfg_all(bench_id, mqtt_creds, *, settle=3.0, timeout=15.0) -> dict[str, str]:
    """Every retained state/cfg/<key> of the board, {key: echo}. Reads until no
    new key arrived for `settle` s (the broker replays them all at once)."""
    cli = _mqtt_client(f"hil-cfg-all-{os.getpid()}-{int(time.time() * 1000)}", mqtt_creds)
    if cli is None:
        return {}
    rec = _MqttRecorder(cli)
    prefix = f"{bench_id}/state/cfg/"
    cli.subscribe(prefix + "#")
    cli.loop_start()
    try:
        deadline = time.time() + timeout
        seen, last_new = 0, time.time()
        while time.time() < deadline:
            with rec._lock:
                n = len({t for t, _, _ in rec._messages})
            if n != seen:
                seen, last_new = n, time.time()
            elif n and time.time() - last_new >= settle:
                break
            time.sleep(0.2)
        with rec._lock:
            out = {
                t[len(prefix) :]: p.decode(errors="replace").strip() for t, p, _ in rec._messages
            }
        return {k: v for k, v in out.items() if k and "/" not in k}
    finally:
        cli.loop_stop()
        cli.disconnect()


# The board's whole config just before this session factory-reset it (#204).
# The session teardown puts it back and fails on any key that differs, so the
# run ends with the board as it found it — no hand-kept [restore] list to miss
# the next knob (cb-ex04 lost 6 that way).
_pre_snapshot: dict[str, str] = {}


@pytest.fixture(scope="session", autouse=True)
def reset_board(bench_id, mqtt_creds):
    """Lifecycle phase 0 — start from a RESET, unprovisioned board.

    If the board is online (STA), publish cmd/factory_reset and wait for it to
    drop offline + reboot into the AP portal. If already offline (AP /
    unprovisioned), it's taken as already reset. Set CB_HIL_NO_RESET=1 to skip
    (ad-hoc runs against a board you don't want to wipe)."""
    if os.environ.get("CB_HIL_NO_RESET"):
        return

    # Guard BEFORE the wipe, not after. This fixture is autouse + session-scoped,
    # so it factory-resets the bench before any test — and provisioned_sta only
    # discovers that the re-provisioning credentials are missing afterwards, by
    # which point the board is already stranded in its SoftAP and every later
    # test fails with "no route to host": a missing variable that reads exactly
    # like dead hardware. The creds live in the operator's ~/.bashrc behind a
    # keyring, so they are EMPTY in any non-interactive shell (a script, a CI
    # step, an agent) — and `pytest` invoked directly is precisely that case.
    # run.sh sources them from NetworkManager, which is why it is the documented
    # entry point. Refuse to start rather than wipe a board we cannot restore.
    if not os.environ.get("CB_PROVISION_SSID") or not os.environ.get("CB_PROVISION_PSK"):
        pytest.exit(
            "HIL refuses to start: this session factory-resets the bench, but "
            "CB_PROVISION_SSID / CB_PROVISION_PSK are not set, so it could not "
            "put the board back on the station LAN afterwards.\n"
            "  Run ./run.sh (it takes them from NetworkManager) instead of bare "
            "pytest,\n"
            "  or export both yourself,\n"
            "  or set CB_HIL_NO_RESET=1 to run against a board you don't want "
            "wiped.",
            returncode=2,
        )
    if _wait_availability(bench_id, mqtt_creds, b"online", timeout=3.0):
        t0 = time.time()
        _pre_snapshot.clear()
        _pre_snapshot.update(_read_cfg_all(bench_id, mqtt_creds))
        print(f"[hil] {bench_id}: config snapshot, {len(_pre_snapshot)} keys", file=sys.stderr)
        cli = _mqtt_client(f"hil-reset-{os.getpid()}", mqtt_creds)
        if cli is not None:
            cli.loop_start()
            cli.publish(f"{bench_id}/cmd/factory_reset", "1", qos=1)
            _reset_state["done"] = True
            time.sleep(1.0)
            cli.loop_stop()
            cli.disconnect()
        # graceful LWT offline, then reboot + SoftAP bring-up.
        _wait_availability(bench_id, mqtt_creds, b"offline", timeout=30.0, since=t0)
        time.sleep(15)


# Set once reset_board has factory-reset the board in this session. From then
# on, not provisioning it back is a failure, never a skip: a skip cascade after
# a reset leaves the board in its SoftAP while the run looks quiet (cb-ex04,
# #202).
_reset_state = {"done": False}


def _provision_skip(msg: str) -> None:
    if _reset_state["done"]:
        pytest.fail(
            f"{msg} — and this session factory-reset the board, so it is now "
            "stranded in its SoftAP. Provision it back (CB_HIL_BOARD=<id> ./restore.sh "
            "or a re-run) before anything else.",
            pytrace=False,
        )
    pytest.skip(msg)


@pytest.fixture(scope="session")
def provisioned_sta(request, bench_mac, bench_id, mqtt_creds) -> str | None:
    """Lifecycle phase 2 — provision the reset board onto the station LAN.

    Joins the bench AP, POSTs the station creds (CB_PROVISION_SSID +
    CB_PROVISION_PSK) on /wifi, waits for the board to reboot into STA and come
    back MQTT-online, then discovers its DHCP IP by MAC. Returns the IP, or None
    when provisioning isn't configured (CB_BENCH_IP set, or creds absent) so
    bench_ip falls back rather than skipping the whole STA phase."""
    if os.environ.get("CB_BENCH_IP"):
        return os.environ["CB_BENCH_IP"]
    ssid = os.environ.get("CB_PROVISION_SSID")
    psk = os.environ.get("CB_PROVISION_PSK")
    if not ssid or not psk:
        # Say so loudly. Without these the board is never provisioned, so it
        # sits in AP mode while bench_ip quietly falls back to the allowlist
        # address — and every HTTP test then fails with "no route to host",
        # which looks like a broken board instead of a missing variable. They
        # live in the operator's ~/.bashrc, so a non-interactive shell (a
        # script, an agent) will not have them.
        print(
            "[hil] CB_PROVISION_SSID/CB_PROVISION_PSK not set — skipping "
            "provisioning; the board stays in AP mode and the STA-phase "
            "tests will not be meaningful",
            file=sys.stderr,
        )
        return None
    ap_ssid = os.environ.get("CB_AP_SSID", bench_id)
    ap_pass = _resolve_ap_pass(_optional_port(request))
    prev = _station_con()
    if not _join_ap(ap_ssid, ap_pass):
        _reconnect(prev)
        _provision_skip("provisioned_sta: could not join bench AP (board not in AP mode?)")
    try:
        time.sleep(3)
        c = httpx.Client(base_url=AP_PORTAL_URL, timeout=12.0)
        try:
            c.post("/wifi", data={"ssid": ssid, "password": psk})
        except httpx.HTTPError:
            pass  # connection reset == board rebooted after staging the candidate
        finally:
            c.close()
    finally:
        _reconnect(prev)  # host back on the station LAN to observe the board
    if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=180.0):
        _provision_skip(
            f"provisioned_sta: {bench_id} never reported MQTT-online within "
            "180 s of provisioning. Check the stderr line above: if it says "
            "the broker was never reached, the runner's own connectivity is "
            "the problem (it has just hopped back off the bench AP), not the "
            "board — otherwise suspect the station creds or a boot crash."
        )
    # Pin the bench to the build under test: ota_enabled defaults ON (and an
    # erase-flash resets NVS to that default), and the firmware's first OTA poll
    # fires ~120 s after boot — so on a slow provision a fire-and-forget OFF
    # loses the race and the bench self-downgrades to whatever stale image sits
    # on ota.example.com, then the whole connected suite runs against the WRONG build
    # (observed: bench pulled an old field image → /debug/* 404, OTA churn broke
    # the reboot-recovery tests). So VERIFY the OFF landed (retry until the
    # state/cfg echo confirms), well within the 120 s window. test_ota re-enables
    # it itself.
    if not _set_cfg_verified(bench_id, mqtt_creds, "ota_enabled", "OFF", tries=6, per_try=8.0):
        _provision_skip(
            "provisioned_sta: could not confirm ota_enabled=OFF — the "
            "bench may self-OTA to a stale server image mid-run"
        )
    # The web login comes from the runner's env, not from whatever the bench
    # last held (#61): the reset above wiped it, so CB_HTTP_USER/PASS are pushed
    # via cmd/auth and the gate-on tests run against exactly those; without
    # them the gate stays off and those tests skip. (The manager must leave the
    # bench alone — it is in CB_WEB_LOGIN_AUTO_SKIP — or it would race this.)
    u, p = os.environ.get("CB_HTTP_USER"), os.environ.get("CB_HTTP_PASS")
    login = {"user": u, "pass": p} if u and p else {"reset": True}
    if not _set_web_login_verified(bench_id, mqtt_creds, login):
        _provision_skip("provisioned_sta: the bench did not confirm the web login (cmd/auth)")
    ip = _discover_ip_by_mac(bench_mac)
    if not ip:
        _provision_skip(
            "provisioned_sta: STA online but IP not discoverable — set "
            "CB_BENCH_IP (the ARP sweep needs nmap on the host)"
        )
    # The board re-enrolls TLS on first STA boot after the reset; wait for HTTPS
    # so the connected suite runs against a fully-up board, not mid-enrollment.
    _wait_https_up(ip)
    return ip


# ── Wiring manifest (#131) ────────────────────────────────────────────────


@pytest.fixture(scope="session")
def board() -> hil_board.Board:
    """The wiring manifest of the board under test (boards/<id>.toml)."""
    return hil_board.current()


@pytest.fixture
def power_cycle(board, mqtt_rec, mqtt_creds):
    """Cut the board's supply and give it back (#213): a relay rail on another
    board ([attached] supply = { "<this board>" = N } in its manifest) is
    cycled over MQTT, so this board starts with reset reason `poweron`. Call
    it as power_cycle(off_s=3); it returns when the controller reports the
    rail back on. The controller times the cut itself (2..30 s). Skips when
    no relay switches this board or the controller is offline."""
    sw = hil_board.supply_switch(board.id)
    if sw is None:
        pytest.skip(f"{board.id}: no relay rail switches its supply (#213)")
    ctl, ch = sw
    if not _wait_availability(ctl, mqtt_creds, b"online", timeout=5.0):
        pytest.skip(f"{board.id}: its supply is switched by {ctl}, which is offline")
    topic = f"{ctl}/state/power"
    mqtt_rec._client.subscribe(topic)  # the recorder only follows <bench_id>/#

    def _on(p: bytes) -> bool | None:
        try:
            r = next((r for r in json.loads(p).get("rails", []) if r.get("ch") == ch), None)
        except ValueError:
            return None
        return None if r is None else bool(r.get("on"))

    def cycle(off_s: int = 3) -> None:
        sent = time.time()
        body = json.dumps({"ch": ch, "op": "cycle", "off_s": off_s})
        mqtt_rec._client.publish(f"{ctl}/cmd/power", body, qos=1)
        mqtt_rec.wait_for(topic, lambda p: _on(p) is False, timeout=10, since=sent)
        mqtt_rec.wait_for(topic, lambda p: _on(p) is True, timeout=off_s + 15, since=sent)

    yield cycle


def _reboot_and_wait(bench_id, mqtt_creds) -> float:
    t0 = time.time()
    cli = _mqtt_client(f"hil-wire-reboot-{os.getpid()}", mqtt_creds)
    if cli is None:
        raise RuntimeError("wire_board: broker unreachable for the reboot")
    cli.loop_start()
    cli.publish(f"{bench_id}/cmd/reboot", "1", qos=1)
    time.sleep(1.0)
    cli.loop_stop()
    cli.disconnect()
    _wait_availability(bench_id, mqtt_creds, b"offline", timeout=30.0, since=t0)
    if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=120.0, since=t0):
        raise RuntimeError(f"wire_board: {bench_id} did not come back after the reboot")
    return t0


def _read_retained(bench_id, mqtt_creds, topics: list[str], *, since=0.0, timeout=10.0):
    """{topic: payload} for each topic, newest message at/after `since`."""
    cli = _mqtt_client(f"hil-wire-read-{os.getpid()}-{int(time.time())}", mqtt_creds)
    if cli is None:
        return {}
    rec = _MqttRecorder(cli)
    for t in topics:
        cli.subscribe(t)
    cli.loop_start()
    try:
        deadline = time.time() + timeout
        out: dict[str, bytes] = {}
        while time.time() < deadline and len(out) < len(topics):
            for t in topics:
                with rec._lock:
                    hits = [p for tt, p, ts in rec._messages if tt == t and ts >= since]
                if hits:
                    out[t] = hits[-1]
            time.sleep(0.1)
        return out
    finally:
        cli.loop_stop()
        cli.disconnect()


def _reboot_and_read_pins(bench_id, mqtt_creds) -> bytes | None:
    """Reboot the board and return the state/pins that boot published.

    Subscribes BEFORE the reboot, so the retained copy (the previous boot's
    map) replays now and is ignored; only a message arriving after the reboot
    command counts. Subscribing afterwards raced the board's own publish: the
    stale retained copy came first and failed board_wired with the default
    map (v0.19.9 ota_upload gate, #172)."""
    topic = f"{bench_id}/state/pins"
    cli = _mqtt_client(f"hil-wire-pins-{os.getpid()}-{int(time.time())}", mqtt_creds)
    if cli is None:
        return None
    rec = _MqttRecorder(cli)
    cli.subscribe(topic)
    cli.loop_start()
    try:
        time.sleep(2.0)  # the retained replay lands before t0
        t0 = _reboot_and_wait(bench_id, mqtt_creds)
        deadline = time.time() + 30.0
        while time.time() < deadline:
            with rec._lock:
                got = hil_board.newest_since(list(rec._messages), topic, t0)
            if got is not None:
                return got
            time.sleep(0.1)
        return None
    finally:
        cli.loop_stop()
        cli.disconnect()


def _pinmap_note(bench_id, mqtt_creds) -> str:
    """diag/pinmap as one line: tells a #164 fallback from a wrong map."""
    topic = f"{bench_id}/diag/pinmap"
    got = _read_retained(bench_id, mqtt_creds, [topic], timeout=5.0).get(topic)
    return f"  diag/pinmap: {got.decode(errors='replace') if got else '(none)'}"


def _state_pins_since(bench_id, mqtt_creds, since: float) -> bytes | None:
    """state/pins published by this boot. The retained copy replays first on
    subscribe; a fresh one follows the MQTT connect (pins_publish_state)."""
    topic = f"{bench_id}/state/pins"
    got = _read_retained(bench_id, mqtt_creds, [topic], since=since, timeout=30.0)
    return got.get(topic)


def wire_board(board: hil_board.Board, bench_id: str, mqtt_creds) -> list[str]:
    """Bring the board's config to its manifest and prove the pin map took.
    Returns the problems, one readable line each; [] = wired.

    Pushes every [cfg] key echo-checked in the #125 order, reboots once if a
    boot-time key (board, xpK_*, sd_enabled, pin_*) changed, then diffs
    state/pins against the manifest. Used by board_wired once per session and
    by tests that put the config back to defaults (cfg_reset, factory_reset).
    """
    keys = hil_board.push_order(board.cfg)
    before = _read_retained(
        bench_id, mqtt_creds, [f"{bench_id}/state/cfg/{k}" for k in keys], timeout=10.0
    )
    changed: list[str] = []
    refused: list[str] = []
    for k in keys:
        want = board.cfg[k]
        prev = before.get(f"{bench_id}/state/cfg/{k}", b"").decode().strip()
        if not _set_cfg_verified(bench_id, mqtt_creds, k, want):
            refused.append(k)
            continue
        if prev != want:
            changed.append(f"{k}: {prev or '?'} → {want}")
    # A key refused because an earlier one had not landed yet gets one more go.
    refused = [
        k for k in refused if not _set_cfg_verified(bench_id, mqtt_creds, k, board.cfg[k], tries=2)
    ]
    if refused:
        return [
            f"{board.id} refused manifest keys {refused} ({board.path.name}) — "
            "check them against the setter rules"
        ]
    if changed:
        print(f"[hil] {board.id}: manifest changed " + "; ".join(changed), file=sys.stderr)
    rebooted = any(hil_board.needs_reboot(c.split(":", 1)[0]) for c in changed)
    if rebooted:
        pins = _reboot_and_read_pins(bench_id, mqtt_creds)
    else:
        pins = _state_pins_since(bench_id, mqtt_creds, 0.0)
    diff = hil_board.pins_diff(board, pins) if pins else ["no state/pins from the board"]
    if diff:
        # The retained state/cfg or state/pins we compared against can lag the
        # board (a run with CB_HIL_NO_RESET, or the publish race above); one
        # more reboot with a fresh read settles it either way.
        pins = _reboot_and_read_pins(bench_id, mqtt_creds)
        diff = hil_board.pins_diff(board, pins) if pins else ["no state/pins from the board"]
    if diff:
        return (
            [f"{board.id} does not match {board.path.name}:"]
            + [f"  {d}" for d in diff]
            + [_pinmap_note(bench_id, mqtt_creds)]
        )
    return []


@pytest.fixture(scope="session")
def board_wired(board, bench_id, mqtt_creds, provisioned_sta) -> hil_board.Board:
    """The board wired as its manifest says, once per session after
    provisioning (the board is factory-reset and on its build defaults). A
    refused key or a pin-map diff aborts the session with the diff — one
    readable line per slot instead of twenty confusing reds."""
    if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=10.0):
        pytest.skip(f"board_wired: {bench_id} is not MQTT-online — nothing to wire")
    problems = wire_board(board, bench_id, mqtt_creds)
    if problems:
        pytest.exit("board_wired: " + "\n".join(problems), returncode=1)
    return board


DSN_FILE = Path.home() / ".config/chytra-budka/glitchtip_dsn"


def _publish_and_wait(bench_id, mqtt_creds, cmd, payload, topic, ok, *, tries=4, per_try=10.0):
    """Publish cmd (payload str) until `topic` shows a message after it for
    which ok(bytes) holds. True once seen."""
    cli = _mqtt_client(f"hil-restore-{os.getpid()}-{int(time.time() * 1000)}", mqtt_creds)
    if cli is None:
        return False
    rec = _MqttRecorder(cli)
    cli.subscribe(topic)
    cli.loop_start()
    # Let the retained replay land first: its receive time would otherwise be
    # after `sent` and pass as the answer (a stale selftest did, #181).
    time.sleep(2.0)
    try:
        for _ in range(tries):
            sent = time.time()
            cli.publish(cmd, payload, qos=1, retain=False)
            try:
                rec.wait_for(topic, ok, timeout=per_try, since=sent)
                return True
            except TimeoutError:
                continue
        return False
    finally:
        cli.loop_stop()
        cli.disconnect()


def restore_board(board: hil_board.Board, bench_id: str, mqtt_creds) -> list[str]:
    """Put back what the run's factory resets wiped, per the manifest's
    [restore] (#181); [] = all of it echoed back. The DSN is read from the
    operator's file and published, never printed or logged.

        [restore]
        cfg       = { ble_enabled = true }
        ble_saved = [ { id = "<12 hex>", name = "UC96_BLE" } ]
        glitchtip_dsn = true
    """
    r = board.restore
    if not r:
        return []
    if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=120.0):
        return [f"restore: {bench_id} not MQTT-online after the run — nothing restored"]
    problems: list[str] = []
    for k, v in (r.get("cfg") or {}).items():
        want = hil_board._as_echo(v)
        if not _set_cfg_verified(bench_id, mqtt_creds, k, want):
            problems.append(f"restore: cfg {k}={want} never echoed")
    for dev in r.get("ble_saved") or []:
        dev_id = str(dev["id"]).lower()
        body = json.dumps({"id": dev_id, "name": str(dev.get("name", ""))})
        if not _publish_and_wait(
            bench_id,
            mqtt_creds,
            f"{bench_id}/cmd/ble/save",
            body,
            f"{bench_id}/state/ble/saved",
            lambda p, i=dev_id: i in p.decode(errors="replace").lower(),
        ):
            problems.append(f"restore: BLE device {dev.get('name') or 'id'} not on state/ble/saved")
    if r.get("glitchtip_dsn"):
        try:
            dsn = DSN_FILE.read_text().strip()
        except OSError:
            dsn = ""
        if not dsn:
            problems.append(f"restore: no operator DSN in {DSN_FILE}")
        else:
            body = json.dumps({"set": {"glitchtip_dsn": dsn}})
            del dsn
            if not _publish_and_wait(
                bench_id,
                mqtt_creds,
                f"{bench_id}/cmd/endpoint",
                body,
                f"{bench_id}/state/net",
                lambda p: b'"glitchtip":true' in p,
                per_try=20.0,
            ):
                problems.append(
                    "restore: GlitchTip DSN pushed, but state/net never said glitchtip:true"
                )
            del body
    # BLE starts only at boot (ble_apply_config never runtime-starts NimBLE),
    # so a restored ble_enabled=ON needs a reboot, and then proof it runs.
    if hil_board._as_echo((r.get("cfg") or {}).get("ble_enabled", False)) == "ON" and not problems:
        t0 = time.time()
        _reboot_and_read_pins(bench_id, mqtt_creds)
        if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=120.0, since=t0):
            problems.append("restore: no MQTT-online after the BLE reboot")
        else:

            def _ble_up(p: bytes) -> bool:
                try:
                    ble = json.loads(p).get("ble")
                except ValueError:
                    return False
                return bool(ble) and ble != "off"

            # A fresh selftest (cmd/selftest), not the retained one.
            if not _publish_and_wait(
                bench_id,
                mqtt_creds,
                f"{bench_id}/cmd/selftest",
                "1",
                f"{bench_id}/diag/selftest",
                _ble_up,
                per_try=15.0,
            ):
                problems.append(
                    "restore: BLE not running after the reboot (fresh selftest ble off)"
                )
    return problems


def replay_snapshot(bench_id, mqtt_creds) -> list[str]:
    """Push back every key that differs from the pre-reset snapshot, in the
    #125 order, and reboot once if a boot-time key was among them (#204).
    [] = all echoed. No snapshot (the board was already reset/offline when
    the session began): nothing to replay."""
    if not _pre_snapshot:
        return []
    if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=120.0):
        return [f"restore: {bench_id} not MQTT-online after the run — nothing restored"]
    keys, reboot = hil_board.replay_plan(
        _pre_snapshot,
        _read_cfg_all(bench_id, mqtt_creds),
        hil_board.wiring_keys(hil_board.current().cfg),
    )
    refused = [k for k in keys if not _set_cfg_verified(bench_id, mqtt_creds, k, _pre_snapshot[k])]
    # a key refused because an earlier one hadn't landed yet gets one more go
    refused = [
        k
        for k in refused
        if not _set_cfg_verified(bench_id, mqtt_creds, k, _pre_snapshot[k], tries=2)
    ]
    if keys:
        print(
            f"[hil] {bench_id}: snapshot replay put back {len(keys)} keys: {', '.join(keys)}",
            file=sys.stderr,
        )
    if reboot and not refused:
        t0 = time.time()
        _reboot_and_read_pins(bench_id, mqtt_creds)
        if not _wait_availability(bench_id, mqtt_creds, b"online", timeout=120.0, since=t0):
            return ["restore: no MQTT-online after the snapshot replay reboot"]
    return [f"restore: {k}={_pre_snapshot[k]} never echoed" for k in refused]


@pytest.fixture(scope="session", autouse=True)
def board_restored(reset_board, board, bench_id, mqtt_creds):
    """Session teardown (#181): after the last test, put back the manifest's
    [restore] — on a second bench that is also a working board (the desk
    UC96 meter on cb-ex05). It is part of the run: a restore that doesn't
    echo fails it."""
    yield
    if os.environ.get("CB_HIL_NO_RESET"):
        return  # nothing was wiped
    problems = replay_snapshot(bench_id, mqtt_creds) + restore_board(board, bench_id, mqtt_creds)
    if not problems and _pre_snapshot:
        left = hil_board.snapshot_diff(
            _pre_snapshot, _read_cfg_all(bench_id, mqtt_creds), hil_board.wiring_keys(board.cfg)
        )
        problems = [f"restore: {k} is not back to {_pre_snapshot[k]!r}" for k in left]
        if not problems:
            print(
                f"[hil] {bench_id}: config back to its snapshot (0 of {len(_pre_snapshot)} keys differ)",
                file=sys.stderr,
            )
    if problems:
        pytest.fail("\n".join(problems), pytrace=False)


@pytest.fixture(scope="module")
def board_rewired(board_wired, board, bench_id, mqtt_creds) -> hil_board.Board:
    """board_wired, re-checked per module (#181). Something in a full run puts
    the config back to its defaults after the session's wiring — on the bench
    the defaults ARE its wiring, so nothing notices; on cb-ex05 the rev4
    preset was gone by test_rev4 (board unset, sd on). Tests that read the
    board as its manifest describes take this instead; wire_board is
    idempotent and prints what it had to change."""
    problems = wire_board(board, bench_id, mqtt_creds)
    if problems:
        pytest.fail("board_rewired: " + "\n".join(problems), pytrace=False)
    return board


_drift_reported: set[str] = set()


@pytest.fixture(scope="session")
def _cfg_watch(bench_id):
    """One session-long subscriber to <bench>/state/cfg/#, so the drift check
    below works after every test, not only after those that opened mqtt_rec
    (#181: the reset that hid behind board_rewired came from a test the old
    check never looked after, #203)."""
    creds = {
        "user": os.environ.get("CB_MQTT_USER") or "",
        "password": os.environ.get("CB_MQTT_PASS") or "",
    }
    cli = _mqtt_client(f"hil-cfg-watch-{os.getpid()}", creds)
    if cli is None:
        yield None
        return
    rec = _MqttRecorder(cli)
    cli.subscribe(f"{bench_id}/state/cfg/#")
    cli.loop_start()
    try:
        yield rec
    finally:
        cli.loop_stop()
        cli.disconnect()


@pytest.fixture(autouse=True)
def _wiring_watch(request, board):
    """After each test: does the board still hold the manifest's [cfg]?
    Names the first test after which a key didn't — finds what resets the
    config mid-run (#181, #203). One line per key per run."""
    yield
    if not board.cfg:
        return
    try:
        rec = request.getfixturevalue("_cfg_watch")
        bench_id = request.getfixturevalue("bench_id")
    except Exception:
        return
    if rec is None:
        return
    time.sleep(0.3)  # let a just-sent echo land
    for key, want in board.cfg.items():
        if key in _drift_reported:
            continue
        got = rec.latest(f"{bench_id}/state/cfg/{key}")
        if got is not None and got.decode().strip() != str(want):
            _drift_reported.add(key)
            print(
                f"\n[hil] WIRING DRIFT after {request.node.nodeid}: state/cfg/{key}={got.decode()!r}, "
                f"manifest {want!r}",
                file=sys.stderr,
            )


_detected_counts: dict[str, int] = {}  # what board_detected saw, by count name

PIR_ALIVE_WINDOW = 60.0  # s to watch /debug/pir for a sign of life
_PIR_LINE = re.compile(r"^pir\.(\d+) .*level=(\d) motion_count=(\d+) .*present=(\d)", re.M)


def _pir_channels(text: str) -> dict[int, tuple[int, int, int]]:
    """{ch: (level, motion_count, present)} from a /debug/pir body."""
    return {int(c): (int(lv), int(mc), int(pr)) for c, lv, mc, pr in _PIR_LINE.findall(text)}


def _pir_alive(get, want: int) -> tuple[int, list[str]]:
    """(alive, unconfirmed) PIR channels, watched for up to PIR_ALIVE_WINDOW.

    `present` is per boot: firmware seeds it only from a confidently LOW line
    at boot, so a sensor that was asserting at boot (someone at the desk)
    reads present=0 until enough edges promote it
    (PIR_PROMOTE_EDGE_THRESHOLD — one motion is not enough). A channel is alive
    when it is present, has any motion since boot (a bare leaky pad makes no
    edges), or its level changes in the window.
    A line held HIGH the whole time is unconfirmed (an asserting sensor and a
    leaky bare pad look the same) — reported, not a gap. Only a line that sits
    LOW with no motion all along (an unplugged sensor behind the pull-down)
    stays missing."""
    first = _pir_channels(get())
    alive = {c for c, (_lv, mc, pr) in first.items() if pr or mc}
    levels = {c: {lv} for c, (lv, _mc, _pr) in first.items()}
    deadline = time.time() + PIR_ALIVE_WINDOW
    while len(alive) < want and time.time() < deadline:
        time.sleep(2.0)
        for c, (lv, mc, pr) in _pir_channels(get()).items():
            levels.setdefault(c, set()).add(lv)
            if pr or mc or len(levels[c]) > 1:
                alive.add(c)
    held_high = sorted(c for c, lv in levels.items() if c not in alive and lv == {1})
    return len(alive), [
        f"pir.{c} held HIGH the whole {PIR_ALIVE_WINDOW:.0f} s (unconfirmed)" for c in held_high
    ]


@pytest.fixture(scope="session")
def board_detected(board_wired, bench_ip, http_basic_creds_optional):
    """What the wired board really sees vs its manifest's [attached] (#131 §4):
    (gaps {name: why}, unchecked [names]). Read from the board's own selftest and
    /debug/pir — not an I²C scan (the bit-bang probe can false-ACK). One re-read
    after a pause, so a sensor still initialising is not a gap; PIRs get a
    watch window (_pir_alive)."""
    want_pir = board_wired.count("pir")

    def read():
        with httpx.Client(
            base_url=f"https://{bench_ip}",
            verify=False,
            timeout=15.0,
            follow_redirects=True,
            auth=http_basic_creds_optional,
        ) as c:
            st = c.get("/selftest").json()
            r = c.get("/debug/pir")
            present, notes = None, []
            if r.status_code == 200:
                present, notes = _pir_alive(lambda: c.get("/debug/pir").text, want_pir)
                present += len(notes)  # unconfirmed ≠ missing
                _detected_counts["pir"] = present
            elif st.get("pir"):
                _detected_counts["pir"] = 1
        gaps, unchecked = hil_board.detection_gaps(board_wired, st, present)
        return gaps, unchecked + notes

    gaps, unchecked = read()
    if gaps:
        time.sleep(10)
        gaps, unchecked = read()
    return gaps, unchecked


@pytest.fixture(autouse=True)
def _needs_detected(request):
    """A test whose needs() names something declared but not detected skips —
    test_wiring_matches_board carries the one red for it (#131 §4)."""
    names: list[str] = []
    counts: dict[str, int] = {}
    for m in request.node.iter_markers("needs"):
        names.extend(m.args)
        counts.update(m.kwargs)
    if (names or counts) and request.node.name != "test_wiring_matches_board":
        gaps, _ = request.getfixturevalue("board_detected")
        n = hil_board.blocking_gap(gaps, tuple(names), counts, _detected_counts)
        if n:
            pytest.skip(
                f"{n} declared but not detected ({gaps[n]}) — see test_wiring_matches_board"
            )


# ── Phase ordering: AP suite → provision → STA suite ──────────────────────
def pytest_collection_modifyitems(config, items):
    """Order the lifecycle: @ap_mode first (board fresh in AP), the AP→STA
    provisioning test last in that phase, then @sta_mode + everything else
    (board on STA). Stable sort preserves collection order within a phase."""

    def phase(item) -> int:
        if item.get_closest_marker("ap_mode"):
            return 1 if "provision" in item.nodeid else 0
        return 2

    items.sort(key=phase)
    _apply_needs(items)


# ── @pytest.mark.needs(...) against the wiring manifest (#131) ─────────────
# needs("sd", "camera", pir=2): names must be attached (a flag, a table, or a
# device on an I²C bus), counts must be at least that; pump/rail/supply names
# must be marked dry. Unmet → skipped at collection, listed in the summary.
_needs_why: dict[str, str] = {}  # nodeid → why it can't run on this board
_not_covered: list[tuple[str, str]] = []  # the ones that actually ran (skipped)


def _apply_needs(items) -> None:
    board = hil_board.current()
    for item in items:
        names: list[str] = []
        counts: dict[str, int] = {}
        for m in item.iter_markers("needs"):
            names.extend(m.args)
            counts.update(m.kwargs)
        if not names and not counts:
            continue
        why = board.unmet(tuple(names), counts)
        if why:
            item.add_marker(pytest.mark.skip(reason=why))
            _needs_why[item.nodeid] = why


# ── A run in which nothing passed is not green (#94) ───────────────────────
# Every HIL test skips itself when a prerequisite is missing (no broker cert,
# bench unreachable, …). A run where ALL of them skipped exited 0 — the
# ota_upload HIL gate could go green having tested nothing. Count real passes
# and fail the session when there were none.
_hil_passed = 0
_hil_all_skipped = False


def pytest_runtest_logreport(report):
    global _hil_passed
    if report.when == "call" and report.passed:
        _hil_passed += 1
    if report.skipped and report.nodeid in _needs_why:
        _not_covered.append((report.nodeid, _needs_why.pop(report.nodeid)))


def pytest_sessionfinish(session, exitstatus):
    if (
        exitstatus == pytest.ExitCode.OK
        and session.testscollected
        and _hil_passed == 0
        and not session.config.option.collectonly
    ):
        global _hil_all_skipped
        _hil_all_skipped = True
        session.exitstatus = pytest.ExitCode.TESTS_FAILED


def pytest_terminal_summary(terminalreporter, exitstatus, config):
    _stack_summary(terminalreporter)
    if _not_covered:
        board = hil_board.current()
        terminalreporter.write_sep(
            "-", f"not covered on {board.id} (manifest {board.path.name}, wired {board.wired})"
        )
        for nodeid, why in _not_covered:
            terminalreporter.write_line(f"{nodeid}: {why}")
    if _hil_all_skipped:
        terminalreporter.write_line(
            "HIL: no test passed — every selected test was skipped (see the skip "
            "reasons above). That proves nothing, so the run is failed (#94).",
            red=True,
            bold=True,
        )


# ── Opt-in: per-task stack low-water marks across the run (#101) ─────────────
# CB_HIL_STACK_REPORT=1 reads /debug/cores after every STA-phase test and keeps
# the lowest stack_hwm (free bytes) seen per task, plus the test after which it
# was seen. A watermark only spans one boot, so sampling after each test covers
# every boot of the run (provisioning, enrollment, cfg/OTA paths) — this is how
# a task stack is sized from measured paths instead of a guess (#96, #101).
_stack_min: dict[str, tuple[int, str]] = {}


@pytest.fixture(autouse=True)
def _stack_report(request):
    ip = None
    if os.environ.get("CB_HIL_STACK_REPORT") and not request.node.get_closest_marker("ap_mode"):
        try:
            ip = request.getfixturevalue("bench_ip")
        except Exception:  # best-effort: the report never fails a test
            ip = None
    yield
    if not ip:
        return
    u, p = os.environ.get("CB_HTTP_USER"), os.environ.get("CB_HTTP_PASS")
    try:
        r = httpx.get(
            f"https://{ip}/debug/cores",
            verify=False,
            timeout=10.0,
            follow_redirects=True,
            auth=(u, p) if u and p else None,
        )
        j = r.json()
    except Exception:
        return
    for t in j.get("tasks", []) if isinstance(j, dict) else j:
        name, hwm = t.get("name"), t.get("stack_hwm")
        if name is None or hwm is None:
            continue
        if name not in _stack_min or hwm < _stack_min[name][0]:
            _stack_min[name] = (hwm, request.node.nodeid)


def _stack_summary(terminalreporter):
    if not _stack_min:
        return
    terminalreporter.write_sep("-", "task stack low-water marks (free bytes, min over the run)")
    for name, (hwm, nodeid) in sorted(_stack_min.items(), key=lambda kv: kv[1][0]):
        terminalreporter.write_line(f"{name:<16} {hwm:>6}  after {nodeid}")
