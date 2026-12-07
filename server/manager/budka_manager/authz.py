"""One place that decides what a principal may do (#141).

A browser session (cookie) is the operator: everything the API offers. A token
is narrower and the policy here is an explicit allow-list, default deny:

  * OPS maps an operation name to the scope it needs (read | control);
  * TOKEN_ROUTES maps (method, route template) to an operation, so a route
    that is not listed here is session-only for tokens, whatever its HTTP
    method (web-login, local-link, enrolment, OTA, Prusa, token management,
    audit, destructive operations ... are simply absent);
  * TOKEN_COMMANDS is the list of cmd/* names a token may send (`ota`,
    `reboot`, `alarm`, `pcm` and the destructive ones are not in it);
  * config writes refuse the keys that need the typed-id gate;
  * the device allow-list narrows every operation, and every list.

The REST layer calls authorize_route(); the service functions that act
(MqttService.command / set_cfg) call authorize_command / authorize_config
again, so a caller that skips the HTTP layer (the MCP tools, phase 2) still
passes the same checks.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass

from fastapi import HTTPException

LEVELS = {"read": 1, "control": 2}

OPS: dict[str, str] = {
    "whoami": "read",
    "devices.list": "read",
    "device.get": "read",
    "config.get": "read",
    "gallery.list": "read",
    "photo.file": "read",
    "photo.latest": "read",
    "command.send": "control",
    "config.set": "control",
    "device.rename": "control",
}

# (HTTP method, route template as FastAPI registers it) -> operation
TOKEN_ROUTES: dict[tuple[str, str], str] = {
    ("GET", "/api/whoami"): "whoami",
    ("GET", "/api/devices"): "devices.list",
    ("GET", "/api/devices/{device_id}"): "device.get",
    ("GET", "/api/devices/{device_id}/config"): "config.get",
    ("GET", "/api/gallery"): "gallery.list",
    ("GET", "/api/photos/{mactail}/{day}/{name}"): "photo.file",
    ("GET", "/api/devices/{device_id}/photo/latest"): "photo.latest",
    ("POST", "/api/devices/{device_id}/command/{name}"): "command.send",
    ("PUT", "/api/devices/{device_id}/config/{key}"): "config.set",
    ("PATCH", "/api/devices/{device_id}"): "device.rename",
}

# Operator routes a token can never use. Listed so a test can prove that every
# authenticated route is classified one way or the other: a NEW route fails the
# build until someone decides.
SESSION_ONLY: frozenset[tuple[str, str]] = frozenset(
    {
        ("GET", "/api/enroll/pending"),
        ("POST", "/api/enroll/{device_id}/{decision}"),
        ("DELETE", "/api/devices/{device_id}"),
        ("POST", "/api/devices/{device_id}/web-login"),
        ("GET", "/api/devices/{device_id}/web-login"),
        ("POST", "/api/fleet/web-login"),
        ("PUT", "/api/fleet/order"),  # the custom board order (#197)
        ("GET", "/api/melodies"),  # the melody bank (#215)
        ("POST", "/api/melodies"),
        ("POST", "/api/melodies/rtttl"),
        ("PUT", "/api/melodies/{melody_id}"),
        ("DELETE", "/api/melodies/{melody_id}"),
        ("GET", "/api/devices/{device_id}/prusa"),
        ("PUT", "/api/devices/{device_id}/prusa"),
        ("DELETE", "/api/devices/{device_id}/prusa/token"),
        ("GET", "/api/devices/{device_id}/local-link"),
        ("POST", "/api/devices/{device_id}/ble/{action}"),
        ("PUT", "/api/devices/{device_id}/config"),
        ("POST", "/api/devices/{device_id}/cert"),
        ("POST", "/api/devices/{device_id}/endpoint"),
        ("POST", "/api/devices/{device_id}/wifi"),
        ("POST", "/api/devices/{device_id}/oled-logo"),
        ("POST", "/api/devices/{device_id}/log"),  # board log dump (#176)
        ("DELETE", "/api/photos/{photo_id}"),
        ("GET", "/api/devices/{device_id}/live"),
        ("GET", "/api/devices/{device_id}/live.mjpg"),
        ("GET", "/api/events"),
        ("GET", "/api/tokens"),
        ("POST", "/api/tokens"),
        ("DELETE", "/api/tokens/{token_id}"),
        ("POST", "/api/tokens/revoke-all"),
        ("GET", "/api/audit"),
    }
)

# cmd/* a token may send. NOT: ota, reboot (decided: out of v1), alarm, pcm
# (audio the owner did not ask a script to play), cfg_reset, factory_reset.
TOKEN_COMMANDS = frozenset({"photo", "snapshot", "beep", "melody", "sfx"})


@dataclass(frozen=True)
class Principal:
    kind: str  # "session" | "token"
    subject: str  # who, for logs and the audit (display)
    token_id: str | None = None
    scope: str = "full"  # sessions: full; tokens: read | control
    devices: frozenset[str] | None = None  # token allow-list; None = every device
    ident: tuple[str, str] | None = None  # session: (issuer, stable subject), owner of new tokens

    @property
    def is_token(self) -> bool:
        return self.kind == "token"

    def sees(self, device_id: str) -> bool:
        return self.devices is None or device_id in self.devices


def _deny(status: int, detail: str) -> HTTPException:
    return HTTPException(status, detail)


def authorize_op(p: Principal, operation: str, device_id: str | None = None) -> None:
    """Raises 403 (operation not allowed for this token) or 404 (a device the
    token may not see, answered like an unknown one)."""
    if not p.is_token:
        return
    need = OPS.get(operation)
    if need is None:
        raise _deny(403, "this operation is not available to API tokens")
    if LEVELS.get(p.scope, 0) < LEVELS[need]:
        raise _deny(403, f"this token's scope ({p.scope}) is too small")
    if device_id is not None and not p.sees(device_id):
        raise _deny(404, "unknown device")


def route_device(path_params: dict[str, str]) -> str | None:
    if "device_id" in path_params:
        return path_params["device_id"]
    if "mactail" in path_params:  # /api/photos/<mactail>/<day>/<name>
        return f"cb-{path_params['mactail']}"
    return None


def authorize_route(p: Principal, method: str, template: str, path_params: dict[str, str]) -> str:
    """For the REST layer. Returns the operation name (for the audit)."""
    op = TOKEN_ROUTES.get((method, template))
    if not p.is_token:
        return op or f"{method} {template}"
    if op is None:
        raise _deny(403, "this endpoint is not available to API tokens")
    authorize_op(p, op, route_device(path_params))
    return op


# Config keys that need the typed-id gate for a session. Kept here, not in the
# API module, so the policy and the REST handler read one definition.
DANGER_CFG_RE = re.compile(
    r"^(pin_d\d+_fn|pin_[dx]\d+(_inv|_pwr)?|xp\d+_(type|addr|irq)|xp_poll_ms"
    r"|sd_enabled|oled_pwr|pwr\d+_mode|mc_pwr|uart_baud|board)$"
)


# Payload limits for what a token may send. The board clamps out-of-range
# numbers itself, but a script should not be able to queue 40 minutes of
# melody or smuggle bytes into a command that takes none.
MAX_NOTES = 40  # the board's own limit (mqtt.c: speaker_note_t notes[40])
MAX_NOTE_HZ = 12000
NOTE_MS = (10, 5000)
MAX_TUNE_MS = 30_000
MAX_PAYLOAD = 383  # the board reads at most 383 bytes (char body[384])
_INT = re.compile(r"^\d{1,6}$")


def _int_in(text: str, lo: int, hi: int, what: str) -> int:
    if not _INT.match(text) or not lo <= int(text) <= hi:
        raise _deny(422, f"{what} must be a whole number {lo}..{hi}")
    return int(text)


def _tune(payload: str, *, allow_empty: bool) -> None:
    """ "f:ms,f:ms,..." (ms optional) as the board's melody_parse reads it."""
    s = payload.strip()
    if not s:
        if allow_empty:  # melody: the built-in demo
            return
        raise _deny(422, "sfx needs a note list like 523:150,659:150")
    notes = [n.strip() for n in s.split(",")]
    if len(notes) > MAX_NOTES:
        raise _deny(422, f"at most {MAX_NOTES} notes")
    total = 0
    for n in notes:
        f, _, ms = n.partition(":")
        _int_in(f.strip(), 0, MAX_NOTE_HZ, "frequency")
        total += _int_in(ms.strip(), *NOTE_MS, "note length") if ms else 120
    if total > MAX_TUNE_MS:
        raise _deny(422, f"the tune may last at most {MAX_TUNE_MS // 1000} s")


POWER_OPS = ("on", "off", "cycle")
POWER_RAILS = 8  # firmware PWR_RAILS


def validate_power(payload: bytes | str | None) -> None:
    """cmd/power {"ch":N,"op":"on|off|cycle"} — for everyone: the board would
    refuse a bad one anyway, but a rail switch should never leave the manager
    malformed. 422 otherwise."""
    text = (payload.decode("utf-8", "replace") if isinstance(payload, bytes) else payload) or ""
    try:
        v = json.loads(text)
    except ValueError:
        v = None
    ok = (
        isinstance(v, dict)
        and set(v) == {"ch", "op"}
        and isinstance(v["ch"], int)
        and not isinstance(v["ch"], bool)
        and 1 <= v["ch"] <= POWER_RAILS
        and v["op"] in POWER_OPS
    )
    if not ok:
        raise _deny(422, 'power takes {"ch":1..8,"op":"on|off|cycle"}')


def validate_payload(name: str, payload: bytes | str | None) -> None:
    """Token callers only (a session keeps the board's clamping). 422 on a
    payload the command does not take or that is out of range."""
    text = (payload.decode("utf-8", "replace") if isinstance(payload, bytes) else payload) or ""
    if len(text) > MAX_PAYLOAD:
        raise _deny(422, f"payload too long (max {MAX_PAYLOAD})")
    if name in ("photo", "snapshot"):
        if text.strip():
            raise _deny(422, f"{name} takes no payload")
    elif name == "beep":  # "freq,ms"
        f, _, ms = text.strip().partition(",")
        _int_in(f.strip(), 0, MAX_NOTE_HZ, "frequency")
        if ms:
            _int_in(ms.strip(), *NOTE_MS, "length")
    elif name == "melody":
        _tune(text, allow_empty=True)
    elif name == "sfx":
        _tune(text, allow_empty=False)


def authorize_command(
    p: Principal | None, device_id: str, name: str, payload: bytes | str | None = ""
) -> None:
    if p is None or not p.is_token:
        return
    authorize_op(p, "command.send", device_id)
    if name not in TOKEN_COMMANDS:
        raise _deny(403, f"command {name!r} is not available to API tokens")
    validate_payload(name, payload)


# MCP tools (#141 phase 2): tool -> the operation it is, so the REST and the
# MCP surface share one scope table (OPS). A tool that is not listed does not
# exist for a token; the gate answers 403 before the SDK sees the call, and
# each handler checks again (device allow-list, command / key policy).
TOOLS: dict[str, str] = {
    "list_devices": "devices.list",
    "get_device": "device.get",
    "get_gallery": "gallery.list",
    "get_photo": "photo.file",
    "take_photo": "command.send",
    "send_command": "command.send",
    "set_config": "config.set",
}


def authorize_tool(p: Principal, tool: str, device_id: str | None = None) -> str:
    """For the MCP layer. Returns the operation. 403 for an unknown tool or too
    small a scope, 404 for a device outside the allow-list."""
    op = TOOLS.get(tool)
    if op is None:
        raise _deny(403, f"tool {tool!r} is not available")
    authorize_op(p, op, device_id)
    return op


def visible_tools(p: Principal) -> list[str]:
    return [t for t, op in TOOLS.items() if LEVELS.get(p.scope, 0) >= LEVELS[OPS[op]]]


# Config keys a token may write: a positive allow-list, default deny, like the
# routes and the commands (#141 review). Camera / stream / IR / audio-trigger /
# OLED / status LED / time-lapse / power profile / UI language. Deliberately NOT
# in it (they cut power, storage, radio or the camera, or are the next step
# after a mistake): bq_ichg_ma, bat_cut_mv, pump_*, pumpN_*, ota_enabled,
# ble_enabled, ds_sleep_s and the other ds_*, sd_*, cam_enabled, every pin and
# rail key. The owner can widen the list here; the explicit exclusions below
# win over the patterns.
TOKEN_CFG_KEYS = re.compile(
    r"^(cam_[a-z0-9_]+|mjpg_[a-z0-9_]+|ir_[a-z0-9_]+|vad_[a-z0-9_]+"
    r"|oled_enabled|status_led_[a-z0-9_]+|tlapse_min|power_profile|ui_lang"
    r"|cap_[a-z0-9]+_en)$"
)
TOKEN_CFG_NEVER = frozenset({"cam_enabled"})


def authorize_config(p: Principal | None, device_id: str, key: str, force: bool = False) -> None:
    if p is None or not p.is_token:
        return
    authorize_op(p, "config.set", device_id)
    if force:
        # force skips the range check that protects the board from a bad value
        raise _deny(403, "force is not available to API tokens")
    if key in TOKEN_CFG_NEVER or DANGER_CFG_RE.match(key) or not TOKEN_CFG_KEYS.match(key):
        raise _deny(403, f"config key {key!r} is not available to API tokens")
