"""Pure-ASGI middleware (not BaseHTTPMiddleware: the MJPEG fan-out streams
and must not be buffered or cancelled differently).

* Protected responses are not publicly cacheable (#141): everything under /api
  except /api/version is private/no-store unless the handler set its own.
* One audit row per write by a known principal; the operation and device
  come from the matched route (request.state is shared through scope["state"]).
"""

from __future__ import annotations

from starlette.datastructures import MutableHeaders
from starlette.types import ASGIApp, Message, Receive, Scope, Send

from . import audit
from .authz import route_device


class ApiMiddleware:
    def __init__(self, app: ASGIApp) -> None:
        self.app = app

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        path = scope.get("path", "")
        if scope["type"] != "http" or not path.startswith("/api/") or path == "/api/version":
            await self.app(scope, receive, send)
            return
        status = 500

        async def send_wrapper(message: Message) -> None:
            nonlocal status
            if message["type"] == "http.response.start":
                status = message["status"]
                headers = MutableHeaders(scope=message)
                if "cache-control" not in headers:
                    headers["Cache-Control"] = "private, no-store"
            await send(message)

        try:
            await self.app(scope, receive, send_wrapper)
        finally:
            state = scope.get("state") or {}
            p = state.get("principal")
            if p is not None and scope["method"] != "GET":
                client = scope.get("client")
                await audit.record(
                    actor_kind=p.kind,
                    actor=p.subject,
                    token_id=p.token_id,
                    ip=client[0] if client else None,
                    operation=state.get("op") or f"{scope['method']} {path}",
                    device_id=route_device(scope.get("path_params", {})),
                    result=str(status),
                    detail=state.get("audit_detail"),
                )
