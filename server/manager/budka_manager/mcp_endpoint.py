"""MCP endpoint (#141 phase 2): streamable HTTP at /mcp, stateless, JSON replies.

The same bearer tokens, scopes and device allow-list as the REST API; nothing
here is a second policy. The layers, outside in:

  1. McpGate (this file, ASGI): POST only, the Origin check the MCP transport
     spec asks for, the token (a Bearer header; a cookie is never accepted
     here), a bounded body, and the tool-level scope check (an unknown tool or
     one above the token's scope is a plain HTTP 403 before the SDK sees it).
  2. The tool handlers: the device allow-list, TOKEN_COMMANDS, TOKEN_CFG_KEYS
     and the payload limits, through authz.* - the same functions the REST
     routes call.
  3. MqttService.command / set_cfg re-check the principal in front of the
     publish (phase 1), so even a handler that forgot would be stopped.

Stateless on purpose: every request is authenticated afresh, so a revoked or
expired token stops working on its next call, with no session to outlive it.

The audit gets one row per tool call (surface "mcp"): the tool, the device, the
actor and the result; the command name or config key, never a value, a payload
or the token. Responses are bounded: list sizes, text length and photo bytes.
"""

from __future__ import annotations

import asyncio
import base64
import io
import json
import logging
import re
from typing import Any

import jsonschema
from fastapi import HTTPException
from mcp import types
from mcp.server.lowlevel import Server
from mcp.server.streamable_http_manager import StreamableHTTPSessionManager
from mcp.server.transport_security import TransportSecuritySettings
from PIL import Image
from sqlalchemy import select
from starlette.responses import JSONResponse
from starlette.types import Message, Receive, Scope, Send

from . import audit, authz
from .authz import TOOLS, Principal
from .db import session_factory
from .models import Photo
from .mqtt.client import EchoTimeout
from .principal import bearer_principal, client_ip, same_origin
from .settings import get_settings

log = logging.getLogger("budka.mcp")

DEVICE_ID_RE = re.compile(r"cb-[0-9a-f]{6}")
MAX_BODY = 64 * 1024  # a request is a tool name and a few arguments
MAX_TEXT = 32_000  # characters in one text result
MAX_DEVICES = 200
MAX_PER_PAGE = 50
MAX_PHOTO_BYTES = 1024 * 1024  # larger JPEGs are re-encoded smaller, not refused
PHOTO_STEPS = ((1600, 80), (1280, 70), (1024, 60), (800, 50))

SERVER_INSTRUCTIONS = (
    "Chytrá Budka: a few ESP32 camera boards. Read tools list boards, show one "
    "board's state and config, browse the photo archive and return a photo. "
    "Control tools take a photo, play a sound or change a camera/IR/VAD/OLED "
    "setting. What a token may do is decided by the manager, not by this list: "
    "a refused call says so."
)


def _schema(props: dict[str, Any], required: list[str] | None = None) -> dict[str, Any]:
    return {
        "type": "object",
        "properties": props,
        "required": required or [],
        "additionalProperties": False,
    }


_DEV = {"type": "string", "pattern": "^cb-[0-9a-f]{6}$", "description": "board id, e.g. cb-ex01"}
_RO = types.ToolAnnotations(readOnlyHint=True, openWorldHint=False)
_RW = types.ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)

TOOL_DEFS: dict[str, types.Tool] = {
    t.name: t
    for t in (
        types.Tool(
            name="list_devices",
            description="List the boards: id, name, online status, firmware, battery, latest photo.",
            inputSchema=_schema({}),
            annotations=_RO,
        ),
        types.Tool(
            name="get_device",
            description="One board in detail: status, firmware, self-test, readings and the "
            "current value of every configuration key.",
            inputSchema=_schema({"device_id": _DEV}, ["device_id"]),
            annotations=_RO,
        ),
        types.Tool(
            name="get_gallery",
            description="Browse archived photos, newest first. Filters: device, trigger (pir, "
            "http, vad, timelapse ...) and a local date-time range. Returns ids for get_photo.",
            inputSchema=_schema(
                {
                    "device_id": _DEV,
                    "trigger": {"type": "string", "maxLength": 16},
                    "since": {"type": "string", "description": "YYYY-MM-DD[THH:MM[:SS]]"},
                    "until": {"type": "string", "description": "YYYY-MM-DD[THH:MM[:SS]]"},
                    "page": {"type": "integer", "minimum": 1},
                    "per_page": {"type": "integer", "minimum": 1, "maximum": MAX_PER_PAGE},
                }
            ),
            annotations=_RO,
        ),
        types.Tool(
            name="get_photo",
            description="Return one photo as an image: by id (from get_gallery), or the latest "
            "of a board. Large photos are downscaled to about 1 MB.",
            inputSchema=_schema(
                {"id": {"type": "integer", "minimum": 1}, "device_id": _DEV},
            ),
            annotations=_RO,
        ),
        types.Tool(
            name="take_photo",
            description="Ask a board to take a photo now. It arrives in the gallery a few "
            "seconds later (get_gallery, get_photo).",
            inputSchema=_schema({"device_id": _DEV}, ["device_id"]),
            annotations=_RW,
        ),
        types.Tool(
            name="send_command",
            description="Send a command to a board: photo, snapshot, beep (payload 'freq,ms'), "
            "melody or sfx (payload 'f:ms,f:ms,...', at most 40 notes, 30 s).",
            inputSchema=_schema(
                {
                    "device_id": _DEV,
                    "command": {"type": "string", "enum": sorted(authz.TOKEN_COMMANDS)},
                    "payload": {"type": "string", "maxLength": authz.MAX_PAYLOAD},
                },
                ["device_id", "command"],
            ),
            annotations=_RW,
        ),
        types.Tool(
            name="set_config",
            description="Change one configuration setting (camera, stream, IR, voice detection, "
            "OLED, status LED, time-lapse, power profile, UI language). Pins, power rails, "
            "OTA, BLE, storage and deep sleep cannot be changed this way. Waits for the "
            "board to confirm.",
            inputSchema=_schema(
                {
                    "device_id": _DEV,
                    "key": {"type": "string", "pattern": "^[a-z0-9_]{1,40}$"},
                    "value": {"type": "string", "maxLength": 128},
                },
                ["device_id", "key", "value"],
            ),
            annotations=types.ToolAnnotations(
                readOnlyHint=False, destructiveHint=False, idempotentHint=True, openWorldHint=False
            ),
        ),
    )
}
assert set(TOOL_DEFS) == set(TOOLS), "every tool needs an entry in authz.TOOLS"


class ToolError(Exception):
    def __init__(self, status: int, detail: str) -> None:
        super().__init__(detail)
        self.status = status
        self.detail = detail


def _text(obj: Any) -> str:
    out = json.dumps(obj, separators=(",", ":"), default=str)
    if len(out) > MAX_TEXT:
        raise ToolError(413, "the result is too large; narrow the request (fewer items)")
    return out


def _ctx() -> tuple[Principal, str | None, Any]:
    """(principal, client ip, app) of the request being served, put there by
    the gate in the ASGI scope the SDK hands back as request.state."""
    req = server.request_context.request
    st = req.state  # type: ignore[union-attr]
    return st.principal, st.ip, st.app


def _device(app, p: Principal, tool: str, device_id: str):
    """The tool scope + allow-list check, then the board (404 for unknown)."""
    authz.authorize_tool(p, tool, device_id)
    dev = app.state.registry.devices.get(device_id)
    if dev is None:
        raise ToolError(404, "unknown device")
    return dev


# --- the tools -----------------------------------------------------------


async def _list_devices(app, p: Principal, a: dict) -> list:
    authz.authorize_tool(p, "list_devices")
    devs = sorted(app.state.registry.devices.values(), key=lambda d: d.device_id)
    rows = [d.summary() for d in devs if p.sees(d.device_id)][:MAX_DEVICES]
    return [types.TextContent(type="text", text=_text({"devices": rows}))]


async def _get_device(app, p: Principal, a: dict) -> list:
    dev = _device(app, p, "get_device", a["device_id"])
    cfg = {k: c.value for k, c in dev.config_items().items()}
    body = {
        **dev.summary(),
        "availability": dev.availability,
        "reset_reason": dev.reset_reason,
        "fw": dev.fw,
        "selftest": dev.selftest,
        "scalars": {k: v[0] for k, v in dev.scalars.items()},
        "config": cfg,
    }
    return [types.TextContent(type="text", text=_text(body))]


async def _get_gallery(app, p: Principal, a: dict) -> list:
    from .api.photos_api import gallery_query

    authz.authorize_tool(p, "get_gallery", a.get("device_id"))
    async with session_factory()() as s:
        try:
            g = await gallery_query(
                s,
                p,
                a.get("device_id"),
                a.get("trigger"),
                a.get("since"),
                a.get("until"),
                a.get("page", 1),
                min(a.get("per_page", 20), MAX_PER_PAGE),
            )
        except HTTPException as e:
            raise ToolError(e.status_code, str(e.detail)) from e
    keep = ("id", "device_id", "taken_at", "trigger", "size")
    out = {
        "total": g["total"],
        "page": g["page"],
        "pages": g["pages"],
        "triggers": g["triggers"],
        "photos": [{k: r[k] for k in keep} for r in g["photos"]],
    }
    return [types.TextContent(type="text", text=_text(out))]


def _shrink(data: bytes) -> bytes:
    """Re-encode a JPEG over the cap, stepping down until it fits."""
    img = Image.open(io.BytesIO(data))
    img.load()
    last = data
    for side, quality in PHOTO_STEPS:
        im = img.copy()
        im.thumbnail((side, side))
        buf = io.BytesIO()
        im.convert("RGB").save(buf, "JPEG", quality=quality)
        last = buf.getvalue()
        if len(last) <= MAX_PHOTO_BYTES:
            return last
    raise ToolError(413, "the photo cannot be made small enough")


def _read_photo(path) -> bytes:
    if not path.is_file():
        raise ToolError(404, "file missing")
    with path.open("rb") as f:
        data = f.read(64 * 1024 * 1024 + 1)  # an archive JPEG is a few hundred KB
    if len(data) > 64 * 1024 * 1024:
        raise ToolError(413, "the photo is too large")
    return data if len(data) <= MAX_PHOTO_BYTES else _shrink(data)


async def _get_photo(app, p: Principal, a: dict) -> list:
    authz.authorize_tool(p, "get_photo")
    # a board outside the allow-list is "no such photo", same as an unknown one
    if "device_id" in a:
        try:
            authz.authorize_tool(p, "get_photo", a["device_id"])
        except HTTPException:
            raise ToolError(404, "no such photo") from None
    async with session_factory()() as s:
        if "id" in a:
            row = await s.get(Photo, a["id"])
        elif "device_id" in a:
            row = await s.scalar(
                select(Photo)
                .where(Photo.device_id == a["device_id"])
                .order_by(Photo.id.desc())
                .limit(1)
            )
        else:
            raise ToolError(422, "give an id or a device_id")
    # the row's own board decides, so an id of a board outside the allow-list is
    # "not found", like an unknown id
    if row is None:
        raise ToolError(404, "no such photo")
    authz.authorize_tool(p, "get_photo", row.device_id)
    data = await asyncio.to_thread(_read_photo, get_settings().archive_root / row.rel_path)
    meta = {"id": row.id, "device_id": row.device_id, "trigger": row.trigger, "day": row.day}
    return [
        types.ImageContent(
            type="image", data=base64.b64encode(data).decode(), mimeType="image/jpeg"
        ),
        types.TextContent(type="text", text=_text(meta)),
    ]


async def _send(app, p: Principal, device_id: str, name: str, payload: str, tool: str) -> None:
    _device(app, p, tool, device_id)
    try:
        # policy again (command list, payload limits) before the publish; the
        # service checks once more
        authz.authorize_command(p, device_id, name, payload)
        await app.state.mqtt.command(device_id, name, payload, principal=p)
    except HTTPException as e:
        raise ToolError(e.status_code, str(e.detail)) from e
    except ConnectionError as e:
        raise ToolError(503, str(e)) from e


async def _take_photo(app, p: Principal, a: dict) -> list:
    await _send(app, p, a["device_id"], "photo", "", "take_photo")
    return [types.TextContent(type="text", text=_text({"sent": "photo"}))]


async def _send_command(app, p: Principal, a: dict) -> list:
    await _send(app, p, a["device_id"], a["command"], a.get("payload", ""), "send_command")
    return [types.TextContent(type="text", text=_text({"sent": a["command"]}))]


async def _set_config(app, p: Principal, a: dict) -> list:
    device_id, key, value = a["device_id"], a["key"], a["value"]
    dev = _device(app, p, "set_config", device_id)
    try:
        authz.authorize_config(p, device_id, key, force=False)
    except HTTPException as e:
        raise ToolError(e.status_code, str(e.detail)) from e
    item = dev.config_items().get(key)
    if item is None:
        raise ToolError(404, f"unknown config key {key!r}")
    err = item.validate(value)
    if err is not None:
        raise ToolError(422, err)
    try:
        result = await app.state.mqtt.set_cfg(device_id, key, value, principal=p)
    except HTTPException as e:
        raise ToolError(e.status_code, str(e.detail)) from e
    except ConnectionError as e:
        raise ToolError(503, str(e)) from e
    except EchoTimeout:
        raise ToolError(
            504, "no confirmation: the board rejected the value silently or is unreachable"
        ) from None
    return [types.TextContent(type="text", text=_text({"set": key, "result": result}))]


_HANDLERS = {
    "list_devices": _list_devices,
    "get_device": _get_device,
    "get_gallery": _get_gallery,
    "get_photo": _get_photo,
    "take_photo": _take_photo,
    "send_command": _send_command,
    "set_config": _set_config,
}


def _audit_detail(name: str, a: dict) -> dict | None:
    """The name of the command / key, never a payload or a value."""
    if name == "send_command":
        return {"tool": name, "command": a.get("command")}
    if name == "set_config":
        return {"tool": name, "key": a.get("key")}
    return {"tool": name}


# --- the server ----------------------------------------------------------

server: Server = Server("chytra-budka", version="1", instructions=SERVER_INSTRUCTIONS)


@server.list_tools()
async def _list_tools() -> list[types.Tool]:
    p, _, _ = _ctx()
    return [TOOL_DEFS[n] for n in authz.visible_tools(p)]


@server.call_tool(validate_input=False)
async def _call_tool(name: str, arguments: dict[str, Any]) -> types.CallToolResult:
    p, ip, app = _ctx()
    arguments = arguments or {}
    raw = arguments.get("device_id")
    # recorded only when it looks like a board id: the arguments are not validated yet
    device = raw if isinstance(raw, str) and DEVICE_ID_RE.fullmatch(raw) else None
    status = "ok"
    try:
        # the gate already refused an unknown or too-large tool with 403; the
        # same check here covers a caller that reached the handler another way
        authz.authorize_tool(p, name)
        try:
            jsonschema.validate(arguments, TOOL_DEFS[name].inputSchema)
        except jsonschema.ValidationError as e:
            raise ToolError(422, f"invalid arguments: {e.message}") from e
        content = await _HANDLERS[name](app, p, arguments)
        return types.CallToolResult(content=content, isError=False)
    except (ToolError, HTTPException) as e:
        code = e.status if isinstance(e, ToolError) else e.status_code
        detail = e.detail if isinstance(e, ToolError) else str(e.detail)
        status = str(code)
        return types.CallToolResult(
            content=[types.TextContent(type="text", text=f"error {code}: {detail}")],
            isError=True,
        )
    except Exception:
        log.exception("tool %s failed", name)
        status = "500"
        return types.CallToolResult(
            content=[types.TextContent(type="text", text="error 500: internal error")],
            isError=True,
        )
    finally:
        await audit.record(
            actor_kind=p.kind,
            actor=p.subject,
            token_id=p.token_id,
            ip=ip,
            surface="mcp",
            operation=f"mcp.{name}"[:96],
            device_id=device,
            result=status,
            detail=_audit_detail(name, arguments),
        )


# --- the gate --------------------------------------------------------------


def _json_response(status: int, message: str, headers: dict[str, str] | None = None):
    return JSONResponse(
        {"jsonrpc": "2.0", "id": None, "error": {"code": -32000, "message": message}},
        status_code=status,
        headers={"Cache-Control": "private, no-store", **(headers or {})},
    )


class McpGate:
    """The ASGI app mounted at /mcp."""

    def __init__(self, app) -> None:
        self.app = app  # the FastAPI app: registry and mqtt live in its state
        self.manager = StreamableHTTPSessionManager(
            app=server,
            json_response=True,
            stateless=True,
            # our own Origin and token checks below; the SDK's host list cannot
            # follow this deployment's names
            security_settings=TransportSecuritySettings(enable_dns_rebinding_protection=False),
            max_request_body_size=MAX_BODY,
        )

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http":
            return
        resp = await self._gate(scope, receive)
        if isinstance(resp, tuple):
            scope, receive = resp

            async def no_store(message: Message) -> None:
                if message["type"] == "http.response.start":
                    hdrs = [
                        (k, v)
                        for k, v in message.get("headers", [])
                        if k.lower() != b"cache-control"
                    ]
                    hdrs.append((b"cache-control", b"private, no-store"))
                    message = {**message, "headers": hdrs}
                await send(message)

            await self.manager.handle_request(scope, receive, no_store)
        else:
            await resp(scope, receive, send)

    async def _gate(self, scope: Scope, receive: Receive):
        from starlette.requests import Request

        req = Request(scope, receive)
        if req.method != "POST":
            return _json_response(405, "POST only", {"Allow": "POST"})
        if not same_origin(req.headers, get_settings().public_base_url):
            return _json_response(403, "cross-origin request refused")
        header = req.headers.get("authorization")
        if header is None or header.partition(" ")[0].lower() != "bearer":
            return _json_response(401, "bearer token required", {"WWW-Authenticate": "Bearer"})
        ip = client_ip(req)
        try:
            p = await bearer_principal(header, ip)
        except HTTPException as e:
            return _json_response(e.status_code, str(e.detail), dict(e.headers or {}))
        declared = req.headers.get("content-length")
        if declared and declared.isdigit() and int(declared) > MAX_BODY:
            return _json_response(413, "request too large")
        body = b""
        async for chunk in req.stream():
            body += chunk
            if len(body) > MAX_BODY:
                return _json_response(413, "request too large")
        try:
            msg = json.loads(body)
        except ValueError:
            return _json_response(400, "not JSON")
        if not isinstance(msg, dict):  # batches are not part of the current transport
            return _json_response(400, "send one JSON-RPC message per request")
        if msg.get("method") == "tools/call":
            params = msg.get("params")
            tool = params.get("name") if isinstance(params, dict) else None
            args = params.get("arguments") if isinstance(params, dict) else None
            raw_dev = args.get("device_id") if isinstance(args, dict) else None
            try:
                authz.authorize_tool(p, tool if isinstance(tool, str) else "")
            except HTTPException as e:
                await audit.record(
                    actor_kind=p.kind,
                    actor=p.subject,
                    token_id=p.token_id,
                    ip=ip,
                    surface="mcp",
                    operation=f"mcp.{tool}"[:96] if isinstance(tool, str) else "mcp.?",
                    device_id=raw_dev
                    if isinstance(raw_dev, str) and DEVICE_ID_RE.fullmatch(raw_dev)
                    else None,
                    result="403",
                    detail={"tool": tool[:96] if isinstance(tool, str) else None},
                )
                return JSONResponse(
                    {
                        "jsonrpc": "2.0",
                        "id": msg.get("id"),
                        "error": {"code": -32001, "message": str(e.detail)},
                    },
                    status_code=403,
                    headers={"Cache-Control": "private, no-store"},
                )
        state = scope.setdefault("state", {})
        state.update(principal=p, ip=ip, app=self.app)
        sent = False

        async def replay() -> Message:
            nonlocal sent
            if not sent:
                sent = True
                return {"type": "http.request", "body": body, "more_body": False}
            return await receive()  # the disconnect

        return scope, replay


def mount(app) -> McpGate:
    """Before the SPA's catch-all mount. /mcp and /mcp/ both answer (a client
    that is redirected from one to the other would lose its POST)."""
    from starlette.routing import Mount, Route

    gate = McpGate(app)
    app.router.routes.append(Route("/mcp", gate, name="mcp"))
    app.router.routes.append(Mount("/mcp", gate, name="mcp-sub"))
    return gate
