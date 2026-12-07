"""Device list/detail, friendly names, commands, config editor endpoints."""

from __future__ import annotations

import asyncio
import base64
import json
import logging
import re
from datetime import UTC, datetime
from typing import Literal

from fastapi import APIRouter, Depends, HTTPException, Request
from pydantic import BaseModel
from sqlalchemy import delete, select
from sqlalchemy.ext.asyncio import AsyncSession

from .. import authz, prusa, webtoken
from ..db import get_session
from ..models import CoreDump, Device, EnrollRequest, Photo, utcnow
from ..mqtt.client import ALLOWED_COMMANDS, DANGER_COMMANDS, EchoTimeout
from ..principal import actor, principal_of
from ..settings import get_settings
from ..weblogin import LoginRefused, push_login

router = APIRouter(prefix="/api")
log = logging.getLogger("budka.api.devices")

BLE_ID_RE = re.compile(r"^[0-9a-f]{12}$")


def _registry(request: Request):
    return request.app.state.registry


def _mqtt(request: Request):
    return request.app.state.mqtt


def order_key(d) -> tuple[bool, int, str]:
    """The custom order (#197): placed boards by position, unplaced ones (new)
    after them by id."""
    return (d.sort_order is None, d.sort_order or 0, d.device_id)


class OrderBody(BaseModel):
    order: list[str]


@router.put("/fleet/order")
async def put_order(
    body: OrderBody, request: Request, session: AsyncSession = Depends(get_session)
):
    """Store the custom board order (#197). The list is the whole order as the
    client sees it: listed boards get positions 0..n-1, any board it leaves
    out is unplaced again (shown last); ids the manager doesn't know are
    ignored (a board removed since the client loaded the list)."""
    registry = _registry(request)
    if len(body.order) > 1000:
        raise HTTPException(422, "too many ids")
    ids = [i for i in dict.fromkeys(body.order) if i in registry.devices]
    pos = {i: n for n, i in enumerate(ids)}
    rows = {r.device_id: r for r in (await session.scalars(select(Device))).all()}
    for did, dev in registry.devices.items():
        dev.sort_order = pos.get(did)
        row = rows.get(did)
        if row is None and did in pos:
            row = Device(device_id=did, approved=False)
            session.add(row)
        if row is not None:
            row.sort_order = pos.get(did)
    await session.commit()
    return {"order": [d.device_id for d in sorted(registry.devices.values(), key=order_key)]}


@router.get("/devices")
async def list_devices(request: Request):
    registry = _registry(request)
    p = principal_of(request)
    return [
        d.summary()
        for d in sorted(registry.devices.values(), key=order_key)
        if p is None or p.sees(d.device_id)
    ]


async def _pending_for(request: Request, session: AsyncSession, device_id: str) -> dict | None:
    service = request.app.state.enroll_service
    if service is None:
        return None
    for r in await service.pending(session):
        if r.device_id == device_id:
            return _enroll_row(r)
    return None


def _enroll_row(r: EnrollRequest) -> dict:
    return {
        "device_id": r.device_id,
        "cn": r.cn,
        "reason": r.reason,
        "pubkey_fp": r.pubkey_fp,
        "created_at": r.created_at.isoformat(timespec="seconds") + "Z",
    }


@router.get("/enroll/pending")
async def enroll_pending(request: Request, session: AsyncSession = Depends(get_session)):
    service = request.app.state.enroll_service
    if service is None:
        return []
    return [_enroll_row(r) for r in await service.pending(session)]


@router.post("/enroll/{device_id}/{decision}")
async def enroll_decide(
    device_id: str,
    decision: str,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Operator approves/denies the device's pending certificate request; the
    board picks the answer up on its next CSR retry."""
    service = request.app.state.enroll_service
    if service is None:
        raise HTTPException(503, "enrollment disabled")
    if decision not in ("approve", "deny"):
        raise HTTPException(422, f"unknown decision {decision!r}")
    who = actor(request)
    fn = service.approve if decision == "approve" else service.deny
    if not await fn(session, device_id, actor=f"ui:{who}"):
        raise HTTPException(409, "no pending request for this device")
    log.info("[%s] enrollment %s by %s", device_id, decision, who)
    return {"device_id": device_id, "decision": decision}


def _coredump_json(row: CoreDump | None) -> dict | None:
    """What the collector did with the board's newest crash dump (#214) —
    decoded facts only, never the dump."""
    if row is None:
        return None
    try:
        frames = json.loads(row.frames)[:4]
    except ValueError:
        frames = []
    return {
        "status": row.status,
        "detail": row.detail,
        "sha": row.sha,
        "size": row.size,
        "task": row.task,
        "reason": row.reason,
        "frames": frames,
        "release": row.release,
        "event_id": row.event_id,
        "updated_at": row.updated_at.isoformat() + "Z",
    }


@router.get("/devices/{device_id}")
async def device_detail(
    device_id: str, request: Request, session: AsyncSession = Depends(get_session)
):
    registry = _registry(request)
    dev = registry.devices.get(device_id)
    if dev is None:
        raise HTTPException(404, "unknown device")
    device_row = await session.get(Device, device_id)
    last_dump = await session.scalar(
        select(CoreDump).where(CoreDump.device_id == device_id).order_by(CoreDump.id.desc())
    )
    return {
        **dev.summary(),
        "coredump": _coredump_json(last_dump),
        "availability": dev.availability,
        "reset_reason": dev.reset_reason,
        "fw": dev.fw,
        "ds": dev.ds,
        "selftest": dev.selftest,
        "boot": dev.boot,
        "boots": dev.boots,
        "charger": dev.charger,
        "i2c": dev.i2c,
        "log_prev": dev.log_prev,
        "entities": {uid: e.public() for uid, e in dev.entities.items()},
        "scalars": {k: {"value": v[0], "ts": v[1]} for k, v in dev.scalars.items()},
        "config": _config_json(dev),
        "cfg_groups": dev.cfg_groups,
        "pins_meta": dev.pins_meta,
        "net": dev.net,
        "ble_saved": dev.ble_saved,
        "ble_result": dev.ble_result,
        "security": dev.security,
        "web_login_managed": bool(device_row and device_row.web_pass),
        "web_login_auto": get_settings().web_login_auto
        and device_id not in get_settings().web_login_skip_set,
        "auth_result": dev.auth_result,
        "pins": dev.pins,
        "lock": dev.lock,
        "lock_stale": bool(dev.lock) and not _lock_live(dev.lock),
        "danger": get_settings().danger_allowed(device_id),
        "enroll_pending": await _pending_for(request, session, device_id),
        "meters": {
            mac: {f: {"value": v, "ts": ts} for f, (v, ts) in fields.items()}
            for mac, fields in dev.meters.items()
        },
    }


@router.delete("/devices/{device_id}")
async def delete_device(
    device_id: str,
    request: Request,
    photos: bool = False,
    confirm: str | None = None,
    session: AsyncSession = Depends(get_session),
):
    """Forget a device: clear its retained MQTT topics, drop it from the DB and
    the registry; with ?photos=1 also its archived photos. A board that is
    still alive simply shows up again on its next publish."""
    if confirm != device_id:
        # drops its stored web login and Prusa token too: say which board (#143)
        raise HTTPException(422, "confirm must repeat the device id")
    if photos and not get_settings().danger_allowed(device_id):
        # the archive is data loss — same gate as deleting a single photo
        raise HTTPException(403, "deleting photos is not enabled for this device")
    registry = _registry(request)
    dev = registry.devices.get(device_id)
    known = dev is not None or await session.get(Device, device_id) is not None
    if not known:
        raise HTTPException(404, "unknown device")
    cleared = 0
    if dev is not None:
        try:
            cleared = await _mqtt(request).forget_device(device_id, dev.retained)
        except ConnectionError as e:
            raise HTTPException(503, str(e)) from e
    removed_files = 0
    if photos:
        root = get_settings().archive_root
        for rel in (
            await session.scalars(select(Photo.rel_path).where(Photo.device_id == device_id))
        ).all():
            try:
                (root / rel).unlink()
                removed_files += 1
            except OSError:
                pass
        await session.execute(delete(Photo).where(Photo.device_id == device_id))
    await session.execute(delete(EnrollRequest).where(EnrollRequest.device_id == device_id))
    await session.execute(delete(Device).where(Device.device_id == device_id))
    await session.commit()
    registry.remove(device_id)
    request.app.state.bus.publish("device", id=device_id, patch={"deleted": True})
    log.info(
        "[%s] deleted: %d retained topics cleared, %d photos removed",
        device_id,
        cleared,
        removed_files,
    )
    return {"deleted": device_id, "retained_cleared": cleared, "photos_removed": removed_files}


class LoginBody(BaseModel):
    user: str | None = None
    password: str | None = None
    random: bool = False  # generate a strong per-board password here
    reset: bool = False  # back to the firmware default


def _check_login(body: LoginBody) -> tuple[str | None, str | None]:
    """→ (user, password) to send, (None, None) for a reset. For random=True
    the password is generated per call, i.e. per board."""
    if body.reset:
        return None, None
    user = (body.user or "admin").strip()
    pw = webtoken.random_password() if body.random else (body.password or "")
    if not user or len(user) > 31:
        raise HTTPException(422, "user required (max 31 chars)")
    if len(pw) < 8 or len(pw) > 63 or pw == "cb":
        raise HTTPException(422, "password must be 8–63 chars")
    if any(c in user + pw for c in '"\\'):
        raise HTTPException(422, "quotes and backslashes are not allowed")
    return user, pw


async def _apply_login(
    request: Request, session: AsyncSession, device_id: str, body: LoginBody
) -> dict:
    """Send cmd/auth, wait for the board's answer, then remember the login
    (needed for link tokens). Nothing is stored unless the board took it."""
    user, pw = _check_login(body)
    try:
        answer = await push_login(_mqtt(request), session, device_id, user, pw)
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    except EchoTimeout:
        log.warning("[%s] web login: no state/auth answer within the echo timeout", device_id)
        raise HTTPException(504, "board did not answer (offline?) — nothing changed") from None
    except LoginRefused as e:
        log.warning("[%s] web login refused by the board: %s", device_id, e.answer)
        raise HTTPException(502, f"board refused: {e.answer}") from None
    log.info(
        "[%s] web login %s by %s",
        device_id,
        "reset" if user is None else ("randomized" if body.random else "set"),
        actor(request),
    )
    return {"device_id": device_id, "status": answer["status"]}


@router.post("/devices/{device_id}/web-login")
async def set_web_login(
    device_id: str,
    body: LoginBody,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Set, randomize or reset the board's own web-UI login (cmd/auth)."""
    if device_id not in _registry(request).devices:
        raise HTTPException(404, "unknown device")
    return await _apply_login(request, session, device_id, body)


@router.get("/devices/{device_id}/web-login")
async def get_web_login(device_id: str, session: AsyncSession = Depends(get_session)):
    """The login the manager set — for logging in on the LAN by hand."""
    device = await session.get(Device, device_id)
    if device is None or not device.web_pass:
        raise HTTPException(404, "the manager has not set this board's login")
    return {"user": device.web_user, "password": device.web_pass}


@router.post("/fleet/web-login")
async def set_fleet_web_login(
    body: LoginBody, request: Request, session: AsyncSession = Depends(get_session)
):
    """Every online board; with random=True each gets its own password. Boards
    in CB_WEB_LOGIN_AUTO_SKIP (the HIL bench, which takes its login from the
    runner's env) are left out, like the automatic login leaves them out."""
    devs = _registry(request).devices.values()
    own = get_settings().web_login_skip_set
    targets = sorted(d.device_id for d in devs if d.status == "online" and d.device_id not in own)
    skipped = sorted(d.device_id for d in devs if d.status != "online" or d.device_id in own)
    log.info("fleet web login: targets %s, skipped (not online) %s", targets, skipped)
    results: dict[str, str] = {}
    for dev_id in targets:
        try:
            results[dev_id] = (await _apply_login(request, session, dev_id, body))["status"]
        except HTTPException as e:
            if e.status_code == 422:
                raise
            results[dev_id] = f"error: {e.detail}"
    return {"results": results, "skipped": skipped}


class PrusaPut(BaseModel):
    # all defaulted: a validation error must never echo the request body (it
    # may carry the token)
    enabled: bool = False
    interval_s: int = prusa.DEFAULT_INTERVAL_S
    token: str | None = None  # write-only: stored, never returned or logged


@router.get("/devices/{device_id}/prusa")
async def get_prusa(device_id: str, request: Request):
    """Prusa Connect remote webcam state for a board (#136). The token is never
    returned — only whether one is set."""
    if device_id not in _registry(request).devices:
        raise HTTPException(404, "unknown device")
    svc = request.app.state.prusa
    return svc.info(device_id, *await svc.config(device_id))


@router.put("/devices/{device_id}/prusa")
async def put_prusa(
    device_id: str,
    body: PrusaPut,
    request: Request,
    session: AsyncSession = Depends(get_session),
):
    """Opt a board in/out and (write-only) set its camera token. Enabling needs
    a token, stored or sent with this request."""
    device = await session.get(Device, device_id)
    if device is None:
        if device_id not in _registry(request).devices:
            raise HTTPException(404, "unknown device")
        device = Device(device_id=device_id, approved=False)  # seen on MQTT, no row yet
        session.add(device)
    if body.token is not None:
        token = body.token.strip()
        if not prusa.valid_token(token):  # the message never repeats the value
            raise HTTPException(422, "the camera token is 20 letters and digits")
        device.prusa_token = token
    if body.enabled and not device.prusa_token:
        raise HTTPException(409, "no camera token for this board — paste it from Prusa Connect")
    device.prusa_enabled = body.enabled
    device.prusa_interval_s = prusa.clamp_interval(body.interval_s)
    await session.commit()
    svc = request.app.state.prusa
    svc.reset(device_id)
    log.info(
        "[%s] prusa connect enabled=%s interval=%ss",
        device_id,
        body.enabled,
        device.prusa_interval_s,
    )
    return svc.info(
        device_id, device.prusa_enabled, device.prusa_interval_s, bool(device.prusa_token)
    )


@router.delete("/devices/{device_id}/prusa/token")
async def delete_prusa_token(
    device_id: str, request: Request, session: AsyncSession = Depends(get_session)
):
    """Forget the token; that also turns the camera off."""
    device = await session.get(Device, device_id)
    if device is None:
        raise HTTPException(404, "unknown device")
    device.prusa_token = None
    device.prusa_enabled = False
    await session.commit()
    svc = request.app.state.prusa
    svc.reset(device_id)
    log.info("[%s] prusa connect token deleted, off", device_id)
    return svc.info(device_id, False, device.prusa_interval_s, False)


@router.get("/devices/{device_id}/local-link")
async def local_link(
    device_id: str,
    request: Request,
    path: str = "/",
    lang: str | None = None,
    session: AsyncSession = Depends(get_session),
):
    """A link to the board's own web UI. When the manager knows the board's
    login, it carries a short-lived token (?t=) that logs the browser in;
    ?lang=cs|en hands the operator's UI language over (#74)."""
    dev = _registry(request).devices.get(device_id)
    if dev is None or not dev.local_url:
        raise HTTPException(404, "board address unknown")
    if not path.startswith("/") or path.startswith("//"):
        raise HTTPException(422, "path must be absolute")
    # a #fragment goes last, after the query we add (#108: "/#live-mic")
    path, hash_, fragment = path.partition("#")
    url = dev.local_url + path
    device = await session.get(Device, device_id)
    tokenized = False
    if device is not None and device.web_pass and (dev.security or {}).get("auth") == "custom":
        sep = "&" if "?" in path else "?"
        url += f"{sep}t={webtoken.fresh(device_id, device.web_pass)}"
        tokenized = True
    if lang in ("cs", "en"):
        url += f"{'&' if '?' in url else '?'}lang={lang}"
    return {"url": url + hash_ + fragment, "token": tokenized}


class BleBody(BaseModel):
    id: str
    name: str | None = None


@router.post("/devices/{device_id}/ble/{action}", status_code=202)
async def ble_command(device_id: str, action: str, body: BleBody, request: Request):
    if action not in ("save", "forget"):
        raise HTTPException(422, f"unknown action {action!r}")
    if device_id not in _registry(request).devices:
        raise HTTPException(404, "unknown device")
    mac = body.id.lower().replace(":", "")
    if not BLE_ID_RE.match(mac):
        raise HTTPException(422, "id must be 12 hex digits (BLE MAC)")
    payload = {"id": mac}
    if action == "save":
        name = (body.name or "").strip()
        if not name or len(name) > 32:
            raise HTTPException(422, "name required (max 32 chars)")
        payload["name"] = name
    try:
        await _mqtt(request).ble(device_id, action, payload)
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    return {"sent": action}


class NamePatch(BaseModel):
    name: str | None = None
    notes: str | None = None


@router.patch("/devices/{device_id}")
async def patch_device(
    device_id: str, body: NamePatch, request: Request, session: AsyncSession = Depends(get_session)
):
    registry = _registry(request)
    if device_id not in registry.devices:
        raise HTTPException(404, "unknown device")
    device = await session.get(Device, device_id)
    if device is None:
        device = Device(device_id=device_id, approved=False)
        session.add(device)
    if body.name is not None:
        device.name = body.name or None
        registry.devices[device_id].name = device.name
    if body.notes is not None:
        device.notes = body.notes or None
    device.last_seen = utcnow()
    await session.commit()
    return {"device_id": device_id, "name": device.name, "notes": device.notes}


class CommandBody(BaseModel):
    payload: str | None = None
    confirm: str | None = None  # the device id, retyped — destructive ops only


def _require_danger(device_id: str, confirm: str | None) -> None:
    """Destructive ops: the device must be listed in CB_UI_DANGER_DEVICES (the
    server decides — hiding the buttons is only cosmetics) and the request
    must name the device again, so a stray click or a replayed request for
    another board does nothing."""
    if not get_settings().danger_allowed(device_id):
        raise HTTPException(403, "destructive ops are not enabled for this device")
    if confirm != device_id:
        raise HTTPException(422, "confirm must repeat the device id")


@router.post("/devices/{device_id}/command/{name}", status_code=202)
async def command(device_id: str, name: str, request: Request, body: CommandBody | None = None):
    # the token policy first: no danger-gate answers or log lines for a token
    # that has no business asking (#141)
    authz.authorize_command(
        principal_of(request), device_id, name, body.payload if body and body.payload else ""
    )
    if name not in ALLOWED_COMMANDS:
        raise HTTPException(422, f"unknown command {name!r}")
    if name == "power":
        authz.validate_power(body.payload if body else None)
    registry = _registry(request)
    if device_id not in registry.devices:
        raise HTTPException(404, "unknown device")
    if name in DANGER_COMMANDS:
        _require_danger(device_id, body.confirm if body else None)
        log.warning("[%s] %s by %s", device_id, name, actor(request))
    try:
        await _mqtt(request).command(
            device_id,
            name,
            (body.payload if body and body.payload else ""),
            principal=principal_of(request),
        )
        request.state.audit_detail = {"command": name}
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    return {"sent": name}


@router.post("/devices/{device_id}/log")
async def device_log(device_id: str, request: Request):
    """Ask the board for its last warn+ log lines (cmd/log_dump → diag/log)."""
    if device_id not in _registry(request).devices:
        raise HTTPException(404, "unknown device")
    try:
        text = await _mqtt(request).log_dump(device_id)
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    except EchoTimeout as e:
        raise HTTPException(504, "the board did not answer (offline, or firmware too old)") from e
    return {"text": text[:65536]}


@router.get("/devices/{device_id}/config")
async def get_config(device_id: str, request: Request):
    dev = _registry(request).devices.get(device_id)
    if dev is None:
        raise HTTPException(404, "unknown device")
    return _config_json(dev)


# Config keys that can cut a board off its hardware: the pin function map
# (moving bus0 or the camera pins on a field board breaks it silently) and the
# UART baud. Same gate as the destructive commands. Pin map v1 (pin_dN_fn)
# and v2 (PINMAP_V2 §8.7, #84): pin_<slot> with slots d0..d10 / x10..x47 and
# their _inv/_pwr, the I/O expanders xpK_*, sd_enabled (frees d8–d10); the
# rail switches that can cut the radio or a rail on a field board: oled_pwr,
# pwrN_mode and mc_pwr (#85, PINMAP_V2 §6.5; radio_power is gone with the
# rev4 port, §8.9); board = the rev4 board variant (#77).
DANGER_CFG_RE = authz.DANGER_CFG_RE  # one definition, shared with the token policy


def _config_json(dev) -> dict:
    return {
        k: {**vars(c), "danger": bool(DANGER_CFG_RE.match(k)), "meta": dev.cfg_meta.get(k)}
        for k, c in dev.config_items().items()
    }


class ConfigPut(BaseModel):
    value: str
    force: bool = False
    confirm: str | None = None  # device id, for DANGER_CFG_RE keys


@router.put("/devices/{device_id}/config/{key}")
async def put_config(device_id: str, key: str, body: ConfigPut, request: Request):
    dev = _registry(request).devices.get(device_id)
    if dev is None:
        raise HTTPException(404, "unknown device")
    authz.authorize_config(principal_of(request), device_id, key, force=body.force)
    item = dev.config_items().get(key)
    if item is None:
        raise HTTPException(404, f"unknown config key {key!r}")
    if DANGER_CFG_RE.match(key):
        _require_danger(device_id, body.confirm)
        log.warning("[%s] cfg %s=%s by %s", device_id, key, body.value, actor(request))
    if not body.force:
        err = item.validate(body.value)
        if err is not None:
            raise HTTPException(422, detail={"error": err, "override_with": "force"})
    try:
        result = await _mqtt(request).set_cfg(
            device_id, key, body.value, principal=principal_of(request)
        )
        request.state.audit_detail = {"key": key}
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    except EchoTimeout:
        raise HTTPException(
            504,
            detail={
                "error": "no_echo",
                "detail": "device silently rejected the value or is unreachable; value unchanged",
            },
        ) from None
    return result


class ConfigBatchItem(BaseModel):
    key: str
    value: str


class ConfigBatch(BaseModel):
    items: list[ConfigBatchItem]
    confirm: str | None = None  # device id, once for the whole batch (gated keys)


# The order the board's setter needs (fw, #125): each pin_<slot> is checked
# against the CURRENT cache of board / xp* / sd_enabled / _inv, so those go
# first; the board preset overwrites the pins, so it goes before everything.
_BATCH_PHASES: tuple[re.Pattern[str], ...] = (
    re.compile(r"^board$"),
    re.compile(r"^xp(\d+_(type|addr|irq)|_poll_ms)$"),
    re.compile(r"^sd_enabled$"),
    re.compile(r"^pin_[dx]\d+_inv$"),
    re.compile(r"^pin_([dx]\d+|d\d+_fn)$"),
    re.compile(r"^pin_[dx]\d+_pwr$"),
)


def _batch_phase(key: str) -> int:
    for i, rx in enumerate(_BATCH_PHASES):
        if rx.match(key):
            return i
    return len(_BATCH_PHASES)  # rails, oled_pwr, mc_pwr, ordinary keys


_XP_KEY = re.compile(r"^xp(\d+)_(type|addr)$")


def _batch_steps(
    items: list[ConfigBatchItem], current: dict[str, str | None]
) -> list[tuple[str, str]]:
    """The batch as the sets the board can accept, in order.

    The setter checks xpK_type against the cached xpK_addr and the address
    against the cached type and the other expanders (fw review, #125), so a
    type + address change or an address swap is refused in either order.
    Every configured expander whose type or address changes is therefore
    taken to none first, then all addresses go, then the (new or same) types.
    A board preset (`board`) still goes before all of it."""
    vals = {it.key: it.value for it in items}
    touched: set[int] = set()
    for key in vals:
        m = _XP_KEY.match(key)
        if m:
            touched.add(int(m[1]))
    off = [k for k in sorted(touched) if (current.get(f"xp{k}_type") or "none") != "none"]
    steps: list[tuple[str, str]] = []
    if "board" in vals:
        steps.append(("board", vals.pop("board")))
    steps += [(f"xp{k}_type", "none") for k in off]
    for k in sorted(touched):
        if f"xp{k}_addr" in vals:
            steps.append((f"xp{k}_addr", vals.pop(f"xp{k}_addr")))
    for k in sorted(touched):
        new = vals.pop(f"xp{k}_type", None)
        if new is None and k in off:
            new = current[f"xp{k}_type"]  # only the address changed: restore the type
        if new is not None and not (new == "none" and k in off):
            steps.append((f"xp{k}_type", new))
    rest = [ConfigBatchItem(key=k, value=v) for k, v in vals.items()]
    steps += [(it.key, it.value) for it in sorted(rest, key=lambda it: _batch_phase(it.key))]
    return steps


LOCK_STALE_S = 3 * 3600  # no heartbeat (older bench_lock.sh): by `since`, a full HIL gate is ~1 h
LOCK_BEAT_STALE_S = 15 * 60  # heartbeat every 300 s: three missed beats = a dead holder (#164)


def _lock_live(lock: dict | None) -> bool:
    """A bench lock that blocks writes: held and its heartbeat (or, from an
    older bench_lock.sh, its `since`) is recent. Unparseable counts as live."""
    if not lock:
        return False
    beat = lock.get("heartbeat")
    limit = LOCK_BEAT_STALE_S if beat else LOCK_STALE_S
    try:
        at = datetime.fromisoformat(str(beat or lock.get("since")).replace("Z", "+00:00"))
    except ValueError:
        return True
    if at.tzinfo is None:
        at = at.replace(tzinfo=UTC)
    return (datetime.now(UTC) - at).total_seconds() <= limit


LATE_ECHO_S = 12.0  # how long after the echo timeout a slow board may still confirm


async def _late_echo(dev, key: str, value: str) -> bool:
    """True when the board's retained state/cfg/<key> shows `value` within a
    grace period after the echo timeout."""
    want = value.strip().lower()
    deadline = asyncio.get_running_loop().time() + LATE_ECHO_S
    while True:
        item = dev.config_items().get(key)
        if item is not None and str(item.value).strip().lower() == want:
            return True
        if asyncio.get_running_loop().time() >= deadline:
            return False
        await asyncio.sleep(0.5)


@router.put("/devices/{device_id}/config")
async def put_config_batch(device_id: str, body: ConfigBatch, request: Request):
    """Several knobs in one go — the pin map editor's Apply (#125): one gate
    check, the board's order, stop at the first key the board refuses.

    A gated key the board hasn't announced yet is allowed: an x-slot's knobs
    only appear once its expander is configured (earlier in the same batch),
    and the board echoes every set anyway. Ordinary keys must be known and
    valid — all of them are checked before anything is sent."""
    dev = _registry(request).devices.get(device_id)
    if dev is None:
        raise HTTPException(404, "unknown device")
    if not body.items:
        raise HTTPException(422, "nothing to apply")
    keys = [it.key for it in body.items]
    if len(set(keys)) != len(keys):
        raise HTTPException(422, "a key is listed twice")
    known = dev.config_items()
    gated = False
    for it in body.items:
        item = known.get(it.key)
        if DANGER_CFG_RE.match(it.key):
            gated = True
        elif item is None:
            raise HTTPException(404, f"unknown config key {it.key!r}")
        if item is not None:
            err = item.validate(it.value)
            if err is not None:
                raise HTTPException(422, detail={"error": err, "key": it.key})
    if gated:
        _require_danger(device_id, body.confirm)
    if gated and _lock_live(dev.lock):
        # a HIL run, a flash or an OTA gate holds this board (fw's bench lock,
        # state/lock): a pin write now lands in the middle of their test
        raise HTTPException(
            409,
            f"the board is locked by {dev.lock.get('who', '?')} since {dev.lock.get('since', '?')}"
            " (bench lock): wait for it to finish",
        )
    steps = _batch_steps(body.items, {k: c.value for k, c in known.items()})
    log.warning(
        "[%s] cfg batch %s by %s",
        device_id,
        ", ".join(f"{k}={v}" for k, v in steps),
        actor(request),
    )
    applied: list[dict] = []
    for i, (key, value) in enumerate(steps):
        try:
            r = await _mqtt(request).set_cfg(device_id, key, value)
        except (ConnectionError, EchoTimeout) as e:
            if isinstance(e, EchoTimeout) and await _late_echo(dev, key, value):
                # a slow board (busy bus, HIL run) applied it after the 6 s:
                # the retained state/cfg echo is in now, so it did land (#164)
                applied.append({"key": key, "value": value, "clamped": False, "late": True})
                continue
            failed = {"key": key, "value": value}
            if isinstance(e, EchoTimeout):
                failed["error"] = "no_echo"
            else:
                failed |= {"error": "no_mqtt", "detail": str(e)}
            return {
                "applied": applied,
                "failed": failed,
                "not_sent": [f"{k}={v}" for k, v in steps[i + 1 :]],
            }
        applied.append({"key": key, **r})
    return {"applied": applied, "failed": None, "not_sent": []}


async def _board_request(
    request: Request, device_id: str, cmd: str, payload: dict, answer: str
) -> dict:
    """cmd/<cmd> + wait for state/<answer>. The payload may hold credentials,
    so it is never logged. Raw UTF-8: the board's flat JSON reader does not
    decode \\u escapes."""
    if device_id not in _registry(request).devices:
        raise HTTPException(404, "unknown device")
    body = json.dumps(payload, ensure_ascii=False)
    try:
        return await _mqtt(request).request(device_id, cmd, body, answer)
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    except EchoTimeout:
        raise HTTPException(504, "board did not answer (offline or older firmware)") from None


class CertBody(BaseModel):
    action: Literal["show", "renew"]
    confirm: str | None = None


@router.post("/devices/{device_id}/cert")
async def cert_command(device_id: str, body: CertBody, request: Request):
    """cmd/cert: "show" republishes state/net (cert days, EKU); "renew" forces
    a re-enrollment — the board reboots on success, and a non-trusted board
    waits for the operator's approval in between."""
    if body.action == "renew":
        _require_danger(device_id, body.confirm)
        log.warning("[%s] cert renew by %s", device_id, actor(request))
        return await _board_request(request, device_id, "cert", {"renew": True}, "enroll")
    return await _board_request(request, device_id, "cert", {"show": True}, "net")


# net_store.c BROKER_FIELDS / LIVE_FIELDS
BROKER_FIELDS = {"mqtt_uri", "mqtt_auth", "mqtt_user", "mqtt_pass"}
LIVE_FIELDS = {"ota_url", "relay_url", "stream_url", "relay_tok", "enroll_url", "glitchtip_dsn"}


class EndpointBody(BaseModel):
    action: Literal["show", "clear", "set"]
    set: dict[str, str] | None = None
    confirm: str | None = None


@router.post("/devices/{device_id}/endpoint")
async def endpoint_command(device_id: str, body: EndpointBody, request: Request):
    """cmd/endpoint (net_store): "show"; "clear" = back to the compiled
    defaults + reboot; "set" = live fields applied now, broker fields staged
    as a candidate the board verifies after a reboot (and drops if it cannot
    connect). The firmware refuses mixing the two classes — so do we."""
    if body.action == "show":
        return await _board_request(request, device_id, "endpoint", {"show": True}, "endpoint")
    _require_danger(device_id, body.confirm)
    payload: dict[str, object]
    if body.action == "clear":
        payload = {"clear": True}
    else:
        fields = {k: v.strip() for k, v in (body.set or {}).items() if v.strip()}
        unknown = sorted(set(fields) - BROKER_FIELDS - LIVE_FIELDS)
        if unknown:
            raise HTTPException(422, f"unknown fields {unknown}")
        if not fields:
            raise HTTPException(422, "nothing to set")
        if set(fields) & BROKER_FIELDS and set(fields) & LIVE_FIELDS:
            raise HTTPException(422, "broker and live fields cannot be set in one go")
        if any(c in v for v in fields.values() for c in '"\\'):
            raise HTTPException(422, "quotes and backslashes are not allowed")
        payload = {"set": fields}
        if len(json.dumps(payload, ensure_ascii=False).encode()) >= 600:
            raise HTTPException(422, "payload too long for the board (max ~600 B)")
    log.warning(
        "[%s] endpoint %s %s by %s",
        device_id,
        body.action,
        sorted((body.set or {}).keys()) if body.action == "set" else "",
        actor(request),
    )
    return await _board_request(request, device_id, "endpoint", payload, "endpoint")


class WifiBody(BaseModel):
    action: Literal["join", "revert", "ap_only", "ap_creds"]
    ssid: str | None = None
    password: str | None = None
    ap_only: bool | None = None
    confirm: str | None = None


@router.post("/devices/{device_id}/wifi")
async def wifi_command(device_id: str, body: WifiBody, request: Request):
    """cmd/wifi: "join" stages a candidate network (the board reboots, tries
    it, falls back to the old one if it cannot connect); "revert" drops a
    pending candidate; "ap_only" toggles the sticky AP-only mode; "ap_creds"
    sets the SoftAP name/password (both empty = derived default)."""
    _require_danger(device_id, body.confirm)
    ssid, pw = (body.ssid or "").strip(), body.password or ""
    if len(ssid) > 32 or len(pw) > 63:
        raise HTTPException(422, "ssid max 32, password max 63 chars")
    if any(c in ssid + pw for c in '"\\'):
        raise HTTPException(422, "quotes and backslashes are not allowed")
    payload: dict[str, object]
    if body.action == "join":
        if not ssid:
            raise HTTPException(422, "ssid required")
        if pw and len(pw) < 8:
            raise HTTPException(422, "WPA password: 8–63 chars (empty = open network)")
        payload = {"ssid": ssid, "password": pw}
    elif body.action == "revert":
        payload = {"reset": True}
    elif body.action == "ap_only":
        if body.ap_only is None:
            raise HTTPException(422, "ap_only true/false required")
        payload = {"ap_only": body.ap_only}
    else:
        if pw and len(pw) < 8:
            raise HTTPException(422, "AP password: 8–63 chars (empty = default)")
        payload = {"ap_ssid": ssid, "ap_pass": pw}
    log.warning("[%s] wifi %s by %s", device_id, body.action, actor(request))
    return await _board_request(request, device_id, "wifi", payload, "wifi")


OLED_LOGO_BYTES = 1024  # 128x64 SSD1306 page-format bitmap (oled.h)


class OledLogoBody(BaseModel):
    action: Literal["test", "clear", "set"]
    data_b64: str | None = None
    confirm: str | None = None


@router.post("/devices/{device_id}/oled-logo", status_code=202)
async def oled_logo(device_id: str, body: OledLogoBody, request: Request):
    """cmd/oled_logo: "test" previews the boot screen; "clear" drops the
    custom logo; "set" stores a raw 1024-byte bitmap. No answer topic."""
    if device_id not in _registry(request).devices:
        raise HTTPException(404, "unknown device")
    payload: bytes
    if body.action == "test":
        payload = b"test"
    else:
        _require_danger(device_id, body.confirm)
        if body.action == "clear":
            payload = b"clear"
        else:
            try:
                payload = base64.b64decode(body.data_b64 or "", validate=True)
            except ValueError:
                raise HTTPException(422, "data_b64 is not base64") from None
            if len(payload) != OLED_LOGO_BYTES:
                raise HTTPException(
                    422, f"logo must be {OLED_LOGO_BYTES} bytes, got {len(payload)}"
                )
        log.warning("[%s] oled logo %s by %s", device_id, body.action, actor(request))
    try:
        await _mqtt(request).publish_raw(device_id, "oled_logo", payload)
    except ConnectionError as e:
        raise HTTPException(503, str(e)) from e
    return {"sent": body.action}
