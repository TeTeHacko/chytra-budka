"""Who is calling (#141): the operator's cookie session or an API token.

Rules:
  * an Authorization header is the only credential considered when present:
    a bad, expired, revoked or unknown token is 401 even next to a valid
    cookie (it never falls back to the stronger credential);
  * tokens only work when CB_API_TOKENS=on (and not in auth mode "off"), from
    the allowed networks, and only for the operations authz.py lists;
  * refused bearer attempts are rate limited per client address and folded
    into one audit row per address and minute.
"""

from __future__ import annotations

import ipaddress
import time

from fastapi import HTTPException, Request

from . import audit, authz, tokens
from .auth import COOKIE, session_identity, session_subject
from .authz import Principal
from .db import session_factory
from .models import utcnow
from .ratelimit import FailLimiter
from .settings import get_settings

LIMITER = FailLimiter(max_fails=10, window_s=300)
_last_used: dict[str, float] = {}
LAST_USED_EVERY_S = 60


def client_ip(request) -> str | None:
    return request.client.host if request.client else None


def ip_allowed(ip: str | None, nets_csv: str) -> bool:
    if not ip:
        return False
    try:
        addr = ipaddress.ip_address(ip)
    except ValueError:
        return False
    for n in (x.strip() for x in nets_csv.split(",") if x.strip()):
        try:
            if addr in ipaddress.ip_network(n, strict=False):
                return True
        except ValueError:
            continue
    return False


def same_origin(headers, public_base_url: str) -> bool:
    """True when there is no Origin header (a script) or it is this site.

    With CB_PUBLIC_BASE_URL set, the Origin must equal it (scheme and host:port)
    and the Host header is not trusted: a rebound name sends Origin and Host
    both as the attacker's. Unset, only the Host is left to compare (no scheme
    check: behind the proxy the request scheme is not the public one)."""
    from urllib.parse import urlparse

    origin = headers.get("origin")
    if not origin:
        return True
    o = urlparse(origin)
    if public_base_url:
        b = urlparse(public_base_url)
        return (o.scheme, o.netloc) == (b.scheme, b.netloc) and bool(o.netloc)
    return bool(o.netloc) and o.netloc == headers.get("host", "")


def _unauthorized(detail: str = "invalid token") -> HTTPException:
    return HTTPException(401, detail, headers={"WWW-Authenticate": "Bearer"})


async def bearer_principal(authorization: str, ip: str | None) -> Principal:
    """The token principal for an Authorization header value. Raises
    HTTPException (401 / 403 / 429)."""
    st = get_settings()
    wait = LIMITER.retry_after(ip or "?")
    if wait:
        raise HTTPException(429, "too many failed attempts", headers={"Retry-After": str(wait)})
    # Everything that can be refused without touching the database is refused
    # first and answered exactly like an invalid token (401): from outside the
    # allowed networks, or with tokens switched off, a leaked token must not
    # be confirmable as live, and a stranger must not be able to write rows.
    if not ip_allowed(ip, st.api_allow_nets) or not st.tokens_enabled:
        LIMITER.fail(ip or "?")
        raise _unauthorized()
    scheme, _, value = authorization.partition(" ")
    row = None
    if scheme.lower() == "bearer":
        async with session_factory()() as s:
            row = await tokens.lookup(s, value.strip())
    if row is None:
        LIMITER.fail(ip or "?")
        await audit.note_failed_bearer(ip)
        raise _unauthorized()
    now = time.monotonic()
    if now - _last_used.get(row.id, -1e9) >= LAST_USED_EVERY_S:
        _last_used[row.id] = now
        async with session_factory()() as s:
            r = await s.get(type(row), row.id)
            if r is not None:
                r.last_used_at = utcnow()
                await s.commit()
    return Principal(
        kind="token",
        subject=f"token:{row.name}",
        token_id=row.id,
        scope=row.scope,
        devices=tokens.device_list(row),
    )


async def require_auth(request: Request) -> Principal:
    """FastAPI dependency for every authenticated /api route. Stores the
    principal (and the operation, for the audit) on request.state."""
    header = request.headers.get("authorization")
    # Only a Bearer header is a token attempt. Basic (a proxy, a probe, a
    # browser's cached credentials) is not ours: it is ignored, so it neither
    # feeds the failed-bearer limiter and audit row nor shadows the cookie.
    if header is not None and header.partition(" ")[0].lower() == "bearer":
        p = await bearer_principal(header, client_ip(request))
    else:
        sub = session_subject(request)
        if sub is None:
            raise HTTPException(status_code=401, detail="not authenticated")
        st = get_settings()
        ident = session_identity(st, request.cookies.get(COOKIE)) if st.auth_mode != "off" else None
        p = Principal(kind="session", subject=sub, ident=ident)
    request.state.principal = p
    route = request.scope.get("route")
    template = getattr(route, "path", request.url.path)
    request.state.op = authz.TOKEN_ROUTES.get((request.method, template)) or (
        f"{request.method} {template}"
    )
    try:
        authz.authorize_route(p, request.method, template, request.path_params)
    except HTTPException as e:
        if request.method == "GET":  # a refused write is recorded by the middleware
            await audit.record(
                actor_kind=p.kind,
                actor=p.subject,
                token_id=p.token_id,
                ip=client_ip(request),
                operation=request.state.op,
                device_id=authz.route_device(request.path_params),
                result=str(e.status_code),
            )
        raise
    return p


def actor(request: Request) -> str:
    """Who to name in a log line (replaces session_subject in the handlers)."""
    p = getattr(request.state, "principal", None)
    return p.subject if p else "?"


def principal_of(request: Request) -> Principal | None:
    return getattr(request.state, "principal", None)
