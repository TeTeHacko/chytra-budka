#!/usr/bin/env python
"""Fake budka for stack development — behaves like the firmware's MQTT side:

  * publishes retained HA discovery configs (sensor/switch/number/select),
  * retained availability/profile/fw_version + periodic telemetry scalars,
  * echoes cmd/cfg/<key> as retained state/cfg/<key> after 200 ms
    (except SILENT_KEYS and a pin_<slot> text that misses the pattern, which
    simulate the firmware's silent rejection; "soil" echoes as "soil.1"),
  * publishes meta/cfg_groups + meta/cfg/<key> so the config editor renders,
  * answers cmd/photo with an event/photo + image/photo retained pair,
  * answers cmd/wifi|endpoint|cert|auth on state/* like mqtt.c does (status
    only — nothing is really changed), logs the rest (resets, oled_logo, …).

For a throwaway local broker: `mosquitto -p 18830` + `--port 18830 --plain`.

Run from the manager venv against the stack's ops listener:
    server/manager/.venv/bin/python server/scripts/fake-device.py \
        --host localhost --port 8884 --user svc-ops \
        --password-file server/secrets/svc_ops_pass [--id cb-fa4e01]

Requires: aiomqtt, pillow (both are manager deps).
"""

from __future__ import annotations

import argparse
import asyncio
import base64
import io
import json
import re
import ssl
import time

import aiomqtt
from PIL import Image, ImageDraw

SILENT_KEYS = {"cam_quality_reject_me"}

# pin map v2 (#84): pin_<slot> = "kind[.N]", what app_config.c publishes.
# pin_x10 is an expander slot (xp1 = tca9534 here); pin_d5 is unmapped.
PIN_FN_PATTERN = r"^[a-z0-9_]+(\.[1-8])?$"
TEXT_KEYS = ("pin_d4", "pin_d5", "pin_x10")
REPEATABLE = ("soil", "pump", "power", "sonar")  # canonicalised "soil" → "soil.1"

# meta/* (#77): the editor groups and labels knobs by these; without them it
# waits ("Waiting for the board's settings metadata").
CFG_GROUPS = [
    {"id": "mode", "cs": "Režim + napájení", "en": "Mode + power"},
    {"id": "camera", "cs": "Kamera", "en": "Camera"},
    {"id": "audio", "cs": "Zvuk", "en": "Audio"},
    {"id": "display", "cs": "Displej + LED", "en": "Display + LEDs"},
    {"id": "pins", "cs": "Piny + UART", "en": "Pins + UART"},
]
CFG_META = {
    "power_profile": ("mode", "Profil napájení", "Power profile"),
    "cam_quality": ("camera", "JPEG kvalita kamery (foto)", "Camera JPEG quality (photo)"),
    "cam_quality_reject_me": ("camera", "Tiše odmítnuto (test)", "Silently rejected (test)"),
    "ir_level": ("camera", "Síla IR přisvícení", "IR fill level"),
    "vad_enabled": ("audio", "VAD zapnuto", "VAD enabled"),
    "oled_enabled": ("display", "OLED displej", "OLED display"),
    "pin_d4": ("pins", "Pin D4", "Pin D4"),
    "pin_d4_inv": ("pins", "Pin D4 aktivní v nule", "Pin D4 active-low"),
    "pin_d5": ("pins", "Pin D5", "Pin D5"),
    "pin_x10": ("pins", "Pin X1.0 (expander)", "Pin X1.0 (expander)"),
    "xp1_type": ("pins", "Expander 1: typ", "Expander 1: type"),
    # power rails (#85, PINMAP_V2 §6.5): power.1 is mapped on d5 and feeds
    # the MeshCore radio (mc_pwr = 1)
    "pwr1_mode": ("mode", "Napájení 1: režim", "Power 1: mode"),
    "mc_pwr": ("mode", "MeshCore: napájecí větev", "MeshCore: power rail"),
}

# #187: the schema half of a few knobs' meta — "def" + "dcs"/"den" as the
# firmware publishes them (no "def" on wiring knobs, "w": true), so the
# manager's description + reset-to-default can be tried here.
CFG_META_EXTRA = {
    "power_profile": {
        "t": "select",
        "opt": ["auto", "max", "active", "eco", "sentinel", "hibernate"],
        "def": "auto",
        "dcs": "Jak moc budka pracuje; auto volí podle baterie.",
        "den": "How hard the box works; auto picks by battery.",
    },
    "cam_quality": {
        "t": "int",
        "min": 4,
        "max": 32,
        "step": 1,
        "def": 12,
        "dcs": "JPEG kvalita fotek: menší číslo = lepší a větší soubor.",
        "den": "Photo JPEG quality: lower = better and bigger.",
    },
    "ir_level": {
        "t": "int",
        "min": 1,
        "max": 100,
        "step": 1,
        "u": "%",
        "def": 100,
        "dcs": "Síla IR přisvícení při focení v procentech. 100 = plný výkon (jako dřív), "
        "méně = slabší světlo, menší odběr a méně přepálené blízké věci.",
        "den": "IR fill strength for photos, in percent. 100 = full power (as before); "
        "lower = dimmer light, less current and fewer blown-out close objects.",
    },
    "vad_enabled": {
        "t": "bool",
        "def": True,
        "dcs": "Detekce zvuku spouští záznam a fotku.",
        "den": "Sound detection starts a recording and a photo.",
    },
    "oled_enabled": {"t": "bool", "def": True, "dcs": "Displej zapnutý.", "den": "Display on."},
    "pwr1_mode": {
        "t": "select",
        "opt": ["on", "awake", "lowbat", "demand", "off"],
        "def": "demand",
        "dcs": "Kdy je napájecí větev zapnutá; demand = jen když ji něco potřebuje.",
        "den": "When the rail is on; demand = only while something needs it.",
    },
    "pin_d4": {
        "t": "text",
        "w": True,
        "dcs": "Funkce pinu. Po restartu.",
        "den": "The pin's function. After a reboot.",
    },
}

PWR_MODES = ["on", "awake", "lowbat", "demand", "off"]
# the one mapped rail, as power.c keeps it
RAIL = {"ch": 1, "s": "d5", "mode": "demand", "on": False, "lvl": 0, "refs": 0, "ovr": "none"}


def power_state() -> bytes:
    """state/power as power.c publishes it (mapped rails only)."""
    r = dict(RAIL)
    if r["ovr"] != "none":
        r["on"] = r["ovr"] == "on"
    else:
        r["on"] = r["mode"] in ("on", "awake", "lowbat") or (
            r["mode"] == "demand" and r["refs"] > 0
        )
    r["lvl"] = 1 if r["on"] else 0
    return json.dumps({"rails": [r]}).encode()


def fake_power_cmd(payload: str) -> bool:
    """cmd/power {"ch":N,"op":"on"|"off"|"cycle"}; an unmapped channel is
    refused (no state change). cycle = off, 2 s, back to the mode, and it
    clears an override (it is a reset)."""
    try:
        cmd = json.loads(payload or "{}")
    except json.JSONDecodeError:
        return False
    if cmd.get("ch") != RAIL["ch"] or cmd.get("op") not in ("on", "off", "cycle"):
        return False
    RAIL["ovr"] = "none" if cmd["op"] == "cycle" else cmd["op"]
    return True


def fake_cfg_set(key: str, value: str) -> str | None:
    """The echo the firmware would publish for cmd/cfg/<key>, or None for a
    silent rejection (app_config.c returns ESP_ERR_INVALID_ARG, no echo)."""
    if key in SILENT_KEYS or key.endswith("_reject_me"):
        return None
    if key in TEXT_KEYS:
        if re.fullmatch(PIN_FN_PATTERN, value) is None:
            return None
        if value in REPEATABLE:
            return f"{value}.1"
    return value


def make_jpeg(seq: int) -> bytes:
    img = Image.new("RGB", (320, 240), (30, 90, 30))
    d = ImageDraw.Draw(img)
    d.text((20, 100), f"fake budka seq={seq} {time.strftime('%H:%M:%S')}", fill=(255, 255, 0))
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=80)
    return buf.getvalue()


def discovery(dev: str) -> dict[str, bytes]:
    base = "homeassistant"

    def cfg(component: str, obj: str, extra: dict) -> tuple[str, bytes]:
        payload = {
            "name": obj.replace("_", " "),
            "uniq_id": f"{dev}_{obj}",
            "dev": {"ids": [dev], "name": f"Chytra Budka {dev[3:]}"},
            **extra,
        }
        return f"{base}/{component}/{dev}/{obj}/config", json.dumps(payload).encode()

    out = dict(
        [
            cfg("sensor", "soc", {"stat_t": f"{dev}/state/soc", "unit_of_meas": "%"}),
            cfg("sensor", "rssi", {"stat_t": f"{dev}/state/rssi", "unit_of_meas": "dBm"}),
            cfg(
                "switch",
                "cfg_vad_enabled",
                {
                    "stat_t": f"{dev}/state/cfg/vad_enabled",
                    "cmd_t": f"{dev}/cmd/cfg/vad_enabled",
                    "pl_on": "ON",
                    "pl_off": "OFF",
                    "ent_cat": "config",
                },
            ),
            cfg(
                "number",
                "cfg_cam_quality",
                {
                    "stat_t": f"{dev}/state/cfg/cam_quality",
                    "cmd_t": f"{dev}/cmd/cfg/cam_quality",
                    "min": 4,
                    "max": 32,
                    "step": 1,
                    "ent_cat": "config",
                },
            ),
            cfg(
                "number",
                "cfg_cam_quality_reject_me",
                {
                    "stat_t": f"{dev}/state/cfg/cam_quality_reject_me",
                    "cmd_t": f"{dev}/cmd/cfg/cam_quality_reject_me",
                    "min": 4,
                    "max": 32,
                    "step": 1,
                    "ent_cat": "config",
                },
            ),
            cfg(
                "select",
                "cfg_power_profile",
                {
                    "stat_t": f"{dev}/state/cfg/power_profile",
                    "cmd_t": f"{dev}/cmd/cfg/power_profile",
                    "ops": ["auto", "max", "active", "eco", "sentinel", "hibernate"],
                    "ent_cat": "config",
                },
            ),
            cfg(
                "switch",
                "cfg_oled_enabled",
                {
                    "stat_t": f"{dev}/state/cfg/oled_enabled",
                    "cmd_t": f"{dev}/cmd/cfg/oled_enabled",
                    "pl_on": "ON",
                    "pl_off": "OFF",
                    "ent_cat": "config",
                },
            ),
            # pin map v2 (#84): T_STR knobs are HA `text` entities with the
            # board's pattern + max length, as app_config.c publishes them
            *(
                cfg(
                    "text",
                    f"cfg_{key}",
                    {
                        "stat_t": f"{dev}/state/cfg/{key}",
                        "cmd_t": f"{dev}/cmd/cfg/{key}",
                        "pattern": PIN_FN_PATTERN,
                        "max": 15,
                        "ent_cat": "config",
                    },
                )
                for key in TEXT_KEYS
            ),
            cfg(
                "switch",
                "cfg_pin_d4_inv",
                {
                    "stat_t": f"{dev}/state/cfg/pin_d4_inv",
                    "cmd_t": f"{dev}/cmd/cfg/pin_d4_inv",
                    "pl_on": "ON",
                    "pl_off": "OFF",
                    "ent_cat": "config",
                },
            ),
            cfg(
                "select",
                "cfg_pwr1_mode",
                {
                    "stat_t": f"{dev}/state/cfg/pwr1_mode",
                    "cmd_t": f"{dev}/cmd/cfg/pwr1_mode",
                    "ops": PWR_MODES,
                    "ent_cat": "config",
                },
            ),
            cfg(
                "number",
                "cfg_mc_pwr",
                {
                    "stat_t": f"{dev}/state/cfg/mc_pwr",
                    "cmd_t": f"{dev}/cmd/cfg/mc_pwr",
                    "min": 0,
                    "max": 8,
                    "step": 1,
                    "ent_cat": "config",
                },
            ),
            # one switch per mapped rail, exactly as mqtt.c publishes it
            cfg(
                "switch",
                "power1",
                {
                    "name": "Power 1 \u2014 MeshCore radio",
                    "cmd_t": f"{dev}/cmd/power",
                    "pl_on": '{"ch":1,"op":"on"}',
                    "pl_off": '{"ch":1,"op":"off"}',
                    "stat_t": f"{dev}/state/power",
                    "val_tpl": "{{ 'ON' if (value_json.rails | selectattr('ch','eq',1) "
                    "| map(attribute='on') | first) else 'OFF' }}",
                    "icon": "mdi:power-plug",
                },
            ),
            cfg(
                "select",
                "cfg_xp1_type",
                {
                    "stat_t": f"{dev}/state/cfg/xp1_type",
                    "cmd_t": f"{dev}/cmd/cfg/xp1_type",
                    "ops": ["none", "tca9534", "pcf8574", "pcf8574a"],
                    "ent_cat": "config",
                },
            ),
            cfg("camera", "photo", {"t": f"{dev}/image/photo"}),
        ]
    )
    return out


def fake_answer(cmd: str, payload: str) -> tuple[str, dict] | None:
    """(state subtopic, body) mqtt.c would answer cmd/<cmd> with, or None."""
    try:
        body = json.loads(payload) if payload.startswith("{") else {}
    except ValueError:
        body = {}
    if cmd == "wifi":
        if body.get("reset"):
            return "wifi", {"status": "error", "reason": "no-candidate"}
        if "ap_only" in body:
            return "wifi", {"status": "ap-only-enabled" if body["ap_only"] else "ap-only-disabled"}
        if "ap_ssid" in body:
            return "wifi", {"status": "ap-creds-set"}
        return "wifi", {"status": "candidate-staged", "ssid": body.get("ssid", "")}
    if cmd == "endpoint":
        if body.get("show"):
            return "endpoint", {"status": "shown"}
        if body.get("clear"):
            return "endpoint", {"status": "cleared-reboot"}
        broker = any(k.startswith("mqtt_") for k in body.get("set", {}))
        return "endpoint", {"status": "staged-reboot-pending" if broker else "applied"}
    if cmd == "cert":
        if body.get("renew"):
            return "enroll", {"status": "requesting"}
        return "net", {"ip": "127.0.0.1", "https": True, "cert_days": 80}
    if cmd == "auth":
        return "auth", {"status": "reset" if body.get("reset") else "set"}
    return None


class Pusher:
    """cmd/stream {"on":true,"ttl":N} → MJPEG push to <ingest>/<id> signed
    with CB-Sig (budka_manager.devauth), until the TTL lapses or {"on":false}
    — what the firmware does for #67."""

    def __init__(self, dev: str, ingest: str, cert: str, key: str, ca: str) -> None:
        from cryptography import x509
        from cryptography.hazmat.primitives import serialization

        self.dev, self.url = dev, f"{ingest.rstrip('/')}/{dev}"
        self.path = "/" + self.url.split("://", 1)[1].split("/", 1)[1]
        der = lambda p: base64.b64encode(  # noqa: E731
            x509.load_pem_x509_certificate(open(p, "rb").read()).public_bytes(
                serialization.Encoding.DER
            )
        ).decode()
        self.cert_b64, self.ca_b64 = der(cert), der(ca)
        self.key = serialization.load_pem_private_key(open(key, "rb").read(), None)
        self.until = 0.0
        self.task: asyncio.Task | None = None

    def _headers(self) -> dict[str, str]:
        from cryptography.hazmat.primitives import hashes
        from cryptography.hazmat.primitives.asymmetric import ec
        from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

        ts = int(time.time())
        msg = f"CB-Sig-v1\nPOST\n{self.path}\n{ts}\n".encode()
        r, s = decode_dss_signature(self.key.sign(msg, ec.ECDSA(hashes.SHA256())))
        sig = base64.b64encode(r.to_bytes(32, "big") + s.to_bytes(32, "big")).decode()
        return {
            "Authorization": f"CB-Sig ts={ts},sig={sig}",
            "X-CB-Cert": self.cert_b64,
            "X-CB-CA": self.ca_b64,
            "Content-Type": "multipart/x-mixed-replace; boundary=frame",
        }

    def command(self, body: dict) -> None:
        if body.get("on"):
            self.until = time.monotonic() + float(body.get("ttl", 60))
            if self.task is None or self.task.done():
                self.task = asyncio.create_task(self._push())
        else:
            self.until = 0.0

    async def _push(self) -> None:
        import httpx

        async def body():
            n = 0
            while time.monotonic() < self.until:
                n += 1
                jpg = make_jpeg(n)
                yield (
                    (
                        f"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: {len(jpg)}\r\n\r\n"
                    ).encode()
                    + jpg
                    + b"\r\n"
                )
                await asyncio.sleep(0.2)

        print(f"[{self.dev}] push → {self.url}")
        try:
            async with httpx.AsyncClient(verify=False, timeout=None) as c:
                r = await c.post(self.url, content=body(), headers=self._headers())
            print(f"[{self.dev}] push ended: HTTP {r.status_code}")
        except httpx.HTTPError as e:
            print(f"[{self.dev}] push failed: {e!r}")


async def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--host", default="localhost")
    ap.add_argument("--port", type=int, default=8884)
    ap.add_argument("--user", default="svc-ops")
    ap.add_argument("--password-file")
    ap.add_argument("--id", dest="dev", default="cb-fa4e01")
    ap.add_argument("--plain", action="store_true", help="no TLS, no login (local dev broker)")
    ap.add_argument(
        "--oneshot",
        action="store_true",
        help="publish state + one photo, handle commands for 30 s, exit",
    )
    ap.add_argument(
        "--ingest", help="push base URL for cmd/stream, e.g. http://127.0.0.1:18080/ingest"
    )
    ap.add_argument("--push-cert", help="leaf PEM (CN = --id, clientAuth) for CB-Sig")
    ap.add_argument("--push-key", help="leaf EC P-256 key PEM")
    ap.add_argument("--push-ca", help="issuing sub-CA PEM (one the manager signs with)")
    args = ap.parse_args()

    if not args.plain and not args.password_file:
        ap.error("--password-file is required unless --plain")
    password = None if args.plain else open(args.password_file).read().strip()
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE

    dev = args.dev
    seq = int(time.time()) % 100000
    pusher = (
        Pusher(dev, args.ingest, args.push_cert, args.push_key, args.push_ca)
        if args.ingest
        else None
    )

    async with aiomqtt.Client(
        hostname=args.host,
        port=args.port,
        username=None if args.plain else args.user,
        password=password,
        tls_context=None if args.plain else ctx,
        identifier=f"fake-{dev}",
        will=aiomqtt.Will(f"{dev}/state/availability", "offline", 1, True),
    ) as client:
        print(f"[{dev}] connected")

        async def publish_photo(trigger: str) -> None:
            nonlocal seq
            seq += 1
            jpg = make_jpeg(seq)
            meta = {
                "seq": seq,
                "size": len(jpg),
                "trigger": trigger,
                "path": f"/sdcard/fake/{seq}.jpg",
                "cap": f"fake · seq {seq} · {trigger}",
            }
            await client.publish(f"{dev}/event/photo", json.dumps(meta), 0, True)
            await asyncio.sleep(0.3)
            await client.publish(f"{dev}/image/photo", jpg, 1, True)
            print(f"[{dev}] photo seq={seq} trigger={trigger}")

        # subscribe before announcing anything, like mqtt.c: the manager answers
        # state/security with cmd/auth right away
        await client.subscribe(f"{dev}/cmd/#", qos=1)
        for topic, payload in discovery(dev).items():
            await client.publish(topic, payload, 0, True)
        await client.publish(f"{dev}/state/availability", "online", 1, True)
        await client.publish(f"{dev}/state/profile", "active", 1, True)
        await client.publish(
            f"{dev}/state/fw_version",
            json.dumps(
                {
                    "version": "fake-0.1",
                    "project_name": "chytra-budka",
                    "date": "Oct 30 2026",
                    "time": "12:00:00",
                    "idf_ver": "v6.1",
                    "sha": "0123456789abcdef0123456789abcdef",
                }
            ),
            1,
            True,
        )
        await client.publish(
            f"{dev}/diag/boot",
            json.dumps(
                {
                    "reset": "power_on",
                    "coredump": False,
                    "coredump_bytes": 0,
                    "consecutive_crashes": 0,
                    "version": "fake-0.1",
                    "built": "Oct 30 2026 12:00:00",
                    "idf": "v6.1",
                }
            ),
            1,
            True,
        )
        await client.publish(
            f"{dev}/state/ds",
            json.dumps(
                {
                    "sleeping": False,
                    "next_wake_s": 0,
                    "wake_count": 3,
                    "reason": "timer",
                    "reed_wake": False,
                }
            ),
            1,
            True,
        )
        await client.publish(
            f"{dev}/state/net",
            json.dumps({"ip": "127.0.0.1", "https": True, "cert_days": 80}),
            1,
            True,
        )
        # like a fresh image (#31): no web login until cmd/auth sets one
        await client.publish(
            f"{dev}/state/security", json.dumps({"auth": "off", "ap_default": True}), 1, True
        )
        await client.publish(
            f"{dev}/diag/selftest",
            json.dumps(
                {"summary": "ok (2/2)", "camera": True, "mic": False, "wifi": True, "mqtt": True}
            ),
            1,
            True,
        )
        for key, val in (
            ("vad_enabled", "ON"),
            ("cam_quality", "12"),
            ("cam_quality_reject_me", "12"),
            ("ir_level", "100"),
            ("power_profile", "auto"),
            ("oled_enabled", "ON"),
            ("pin_d4", "i2c0_sda"),
            ("pin_d4_inv", "OFF"),
            ("pin_d5", "power.1"),
            ("pwr1_mode", "demand"),
            ("mc_pwr", "1"),
            ("pin_x10", "pump.1"),
            ("xp1_type", "tca9534"),
        ):
            await client.publish(f"{dev}/state/cfg/{key}", val, 1, True)
        await client.publish(f"{dev}/state/power", power_state(), 1, True)
        await client.publish(f"{dev}/meta/cfg_groups", json.dumps(CFG_GROUPS), 1, True)
        for order, (key, (grp, cs, en)) in enumerate(CFG_META.items()):
            await client.publish(
                f"{dev}/meta/cfg/{key}",
                json.dumps(
                    {"g": grp, "o": order, "cs": cs, "en": en, **CFG_META_EXTRA.get(key, {})}
                ),
                1,
                True,
            )
        await client.publish(f"{dev}/state/soc", "77.5", 0, False)
        await client.publish(f"{dev}/state/rssi", "-58", 0, False)

        async def telemetry() -> None:
            while True:
                await asyncio.sleep(10)
                await client.publish(f"{dev}/state/soc", "77.4", 0, False)
                await client.publish(f"{dev}/state/rssi", "-59", 0, False)

        tele = asyncio.create_task(telemetry())
        deadline = time.monotonic() + (30 if args.oneshot else 10**9)
        try:
            while time.monotonic() < deadline:
                try:
                    message = await asyncio.wait_for(
                        anext(aiter(client.messages)), timeout=max(0.1, deadline - time.monotonic())
                    )
                except (TimeoutError, StopAsyncIteration):
                    break
                topic = str(message.topic)
                payload = bytes(message.payload or b"").decode(errors="replace")
                print(f"[{dev}] <- {topic} {payload!r}")
                cmd = topic.removeprefix(f"{dev}/cmd/")
                answer = fake_answer(cmd, payload)
                if answer is not None:
                    sub, body = answer
                    await asyncio.sleep(0.2)
                    await client.publish(f"{dev}/state/{sub}", json.dumps(body), 1, sub == "enroll")
                    if cmd == "auth":  # mqtt.c republishes the posture after cmd/auth
                        auth = "off" if body.get("status") == "reset" else "custom"
                        await client.publish(
                            f"{dev}/state/security",
                            json.dumps({"auth": auth, "ap_default": True}),
                            1,
                            True,
                        )
                    continue
                if topic == f"{dev}/cmd/stream" and pusher is not None:
                    pusher.command(json.loads(payload or "{}"))
                elif topic == f"{dev}/cmd/photo":
                    await publish_photo("mqtt")
                elif topic == f"{dev}/cmd/power":
                    if not fake_power_cmd(payload):
                        print(f"[{dev}]    refusing cmd/power {payload!r}")
                        continue
                    await client.publish(f"{dev}/state/power", power_state(), 1, True)
                elif topic.startswith(f"{dev}/cmd/cfg/"):
                    key = topic.rsplit("/", 1)[1]
                    echo = fake_cfg_set(key, payload)
                    if echo is None:
                        print(f"[{dev}]    silently rejecting {key}={payload!r}")
                        continue
                    await asyncio.sleep(0.2)
                    await client.publish(f"{dev}/state/cfg/{key}", echo, 1, True)
                    if key == "pwr1_mode" and echo in PWR_MODES:
                        RAIL["mode"], RAIL["ovr"] = echo, "none"  # a mode write clears an override
                        await client.publish(f"{dev}/state/power", power_state(), 1, True)
        finally:
            tele.cancel()
            await client.publish(f"{dev}/state/availability", "offline", 1, True)
        print(f"[{dev}] done")


if __name__ == "__main__":
    asyncio.run(main())
