"""API tokens and the audit trail (#141). Session-only: a token can neither
mint, list nor revoke tokens, nor read the audit."""

from __future__ import annotations

import json
import logging

from fastapi import APIRouter, Depends, HTTPException, Request
from fastapi.responses import JSONResponse
from pydantic import BaseModel, Field
from sqlalchemy import select
from sqlalchemy.ext.asyncio import AsyncSession

from .. import authz, tokens
from ..db import get_session
from ..models import ApiToken, AuditLog, utcnow
from ..principal import client_ip, principal_of, same_origin
from ..settings import get_settings

router = APIRouter(prefix="/api")
log = logging.getLogger("budka.tokens")


def _csrf(request: Request) -> None:
    """Issuing and revoking are privileged: a cross-site request must not be
    able to do it with the operator's cookie. Needs the header only our SPA
    (or a deliberate script) sets, and an Origin that is this site."""
    if request.headers.get("x-cb-csrf") != "1":
        raise HTTPException(403, "missing X-CB-CSRF header")
    if not request.headers.get("origin"):
        raise HTTPException(403, "missing Origin header")
    if not same_origin(request.headers, get_settings().public_base_url):
        raise HTTPException(403, "cross-origin request refused")


def _need_tokens() -> None:
    st = get_settings()
    if st.auth_mode == "off":
        raise HTTPException(403, "API tokens need an operator login (CB_AUTH_MODE is off)")
    if not st.tokens_enabled:
        raise HTTPException(403, "API tokens are switched off (CB_API_TOKENS)")


def _row(t: ApiToken) -> dict:
    now = utcnow()
    status = "revoked" if t.revoked_at else "expired" if t.expires_at <= now else "active"
    return {
        "id": t.id,
        "name": t.name,
        "owner": t.owner_name,
        "owner_sub": t.owner_sub,
        "scope": t.scope,
        "devices": None if t.devices is None else json.loads(t.devices),
        "created_at": t.created_at.isoformat(timespec="seconds") + "Z",
        "expires_at": t.expires_at.isoformat(timespec="seconds") + "Z",
        "last_used_at": t.last_used_at.isoformat(timespec="seconds") + "Z"
        if t.last_used_at
        else None,
        "status": status,
    }


class TokenCreate(BaseModel):
    name: str = Field(min_length=1, max_length=64)
    scope: str = "read"
    devices: list[str] | None = None  # None = every device
    days: int | None = None


@router.get("/tokens")
async def list_tokens(request: Request, session: AsyncSession = Depends(get_session)):
    rows = (await session.scalars(select(ApiToken).order_by(ApiToken.created_at.desc()))).all()
    st = get_settings()
    p = principal_of(request)
    ident = tuple(p.ident) if p is not None and p.ident else None
    return {
        "enabled": st.tokens_enabled,
        "max_days": st.api_token_max_days,
        "default_days": st.api_token_default_days,
        "tokens": [
            {**_row(t), "mine": ident is not None and (t.owner_iss, t.owner_sub) == ident}
            for t in rows
        ],
    }


@router.post("/tokens", status_code=201)
async def create_token(
    body: TokenCreate, request: Request, session: AsyncSession = Depends(get_session)
):
    _csrf(request)
    _need_tokens()
    st = get_settings()
    p = principal_of(request)
    if p is None or p.ident is None:
        raise HTTPException(403, "log in again: this session has no recorded identity")
    if body.scope not in authz.LEVELS:
        raise HTTPException(422, "scope must be read or control")
    days = body.days if body.days is not None else st.api_token_default_days
    if not 1 <= days <= st.api_token_max_days:
        raise HTTPException(422, f"days must be 1..{st.api_token_max_days}")
    devices = None
    if body.devices is not None:
        reg = request.app.state.registry
        unknown = [d for d in body.devices if d not in reg.devices]
        if not body.devices or unknown:
            raise HTTPException(422, "devices must be a non-empty list of known device ids")
        devices = json.dumps(sorted(set(body.devices)))
    tid, full = tokens.new_token()
    row = ApiToken(
        id=tid,
        name=body.name.strip(),
        owner_iss=p.ident[0],
        owner_sub=p.ident[1],
        owner_name=p.subject,
        secret_hash=tokens.hash_token(full),
        scope=body.scope,
        devices=devices,
        expires_at=tokens.expiry(days),
    )
    session.add(row)
    await session.commit()
    request.state.audit_detail = {"token": tid, "scope": body.scope, "days": days}
    log.warning("token %s (%s) created by %s", tid, row.name, p.subject)
    # the secret is in this response and nowhere else
    return JSONResponse(
        {**_row(row), "token": full}, status_code=201, headers={"Cache-Control": "no-store"}
    )


class RevokeAll(BaseModel):
    owner_sub: str | None = None  # None = the caller's own tokens
    owner_iss: str | None = None


@router.post("/tokens/revoke-all")
async def revoke_all(
    body: RevokeAll, request: Request, session: AsyncSession = Depends(get_session)
):
    """Revoke every live token of one user (a person who left, a laptop that
    is gone). Without owner_sub: the caller's own."""
    _csrf(request)
    p = principal_of(request)
    assert p is not None
    if body.owner_sub is None:
        if p.ident is None:
            raise HTTPException(403, "log in again: this session has no recorded identity")
        iss, sub = p.ident
    else:
        sub = body.owner_sub
        iss = body.owner_iss
    q = select(ApiToken).where(ApiToken.owner_sub == sub, ApiToken.revoked_at.is_(None))
    if iss is not None:
        q = q.where(ApiToken.owner_iss == iss)
    rows = (await session.scalars(q)).all()
    now = utcnow()
    for r in rows:
        r.revoked_at = now
    await session.commit()
    request.state.audit_detail = {"revoked": [r.id for r in rows]}
    log.warning("%d token(s) of %s revoked by %s", len(rows), sub, p.subject)
    return {"revoked": len(rows)}


@router.delete("/tokens/{token_id}")
async def revoke_token(
    token_id: str, request: Request, session: AsyncSession = Depends(get_session)
):
    _csrf(request)
    row = await session.get(ApiToken, token_id)
    if row is None:
        raise HTTPException(404, "unknown token")
    if row.revoked_at is None:
        row.revoked_at = utcnow()
        await session.commit()
        request.state.audit_detail = {"token": token_id}
        log.warning(
            "token %s (%s) revoked by %s", token_id, row.name, principal_of(request).subject
        )
    return _row(row)


@router.get("/audit")
async def audit_list(
    device: str | None = None,
    actor: str | None = None,
    limit: int = 200,
    session: AsyncSession = Depends(get_session),
):
    q = select(AuditLog).order_by(AuditLog.id.desc()).limit(min(max(limit, 1), 500))
    if device:
        q = q.where(AuditLog.device_id == device)
    if actor:
        q = q.where(AuditLog.actor == actor)
    rows = (await session.scalars(q)).all()
    return [
        {
            "id": r.id,
            "ts": r.ts.isoformat(timespec="seconds") + "Z",
            "actor_kind": r.actor_kind,
            "actor": r.actor,
            "token_id": r.token_id,
            "ip": r.ip,
            "surface": r.surface,
            "operation": r.operation,
            "device_id": r.device_id,
            "result": r.result,
            "detail": json.loads(r.detail) if r.detail else None,
        }
        for r in rows
    ]


@router.get("/whoami")
async def whoami(request: Request):
    p = principal_of(request)
    assert p is not None
    return {
        "kind": p.kind,
        "subject": p.subject,
        "scope": p.scope,
        "devices": None if p.devices is None else sorted(p.devices),
        "ip": client_ip(request),
    }
