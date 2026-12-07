"""ORM models — phase 1 subset (devices, enrollment). Later phases add
photos, watches, detections, events, notifications, settings.

Portability rules: no dialect-specific types (JSON stored as TEXT), naive
UTC datetimes (SQLite has no tz), string enums as short varchars.
"""

from __future__ import annotations

from datetime import UTC, datetime

from sqlalchemy import DateTime, ForeignKey, Integer, String, Text, UniqueConstraint
from sqlalchemy.orm import DeclarativeBase, Mapped, mapped_column


def utcnow() -> datetime:
    return datetime.now(UTC).replace(tzinfo=None)


class Base(DeclarativeBase):
    pass


class Device(Base):
    __tablename__ = "devices"

    device_id: Mapped[str] = mapped_column(String(16), primary_key=True)  # cb-<6hex>
    name: Mapped[str | None] = mapped_column(String(64))
    notes: Mapped[str | None] = mapped_column(Text)
    approved: Mapped[bool] = mapped_column(default=False)
    # SHA-256 of the enrolled key's SubjectPublicKeyInfo — key-continuity anchor.
    pubkey_fp: Mapped[str | None] = mapped_column(String(64))
    first_seen: Mapped[datetime] = mapped_column(DateTime, default=utcnow)
    last_seen: Mapped[datetime] = mapped_column(DateTime, default=utcnow)
    # Archiver dedup anchors (retained-replay guard across restarts).
    last_photo_seq: Mapped[int | None] = mapped_column(Integer)
    last_photo_sha: Mapped[str | None] = mapped_column(String(64))
    # The board's web-UI login as the manager last set it (cmd/auth, echo-
    # confirmed). Used to mint the ?t= login tokens for links to the board.
    web_user: Mapped[str | None] = mapped_column(String(32))
    web_pass: Mapped[str | None] = mapped_column(String(64))
    # Prusa Connect remote webcam (#136): opt-in per board, default off.
    prusa_enabled: Mapped[bool] = mapped_column(default=False, server_default="0")
    prusa_interval_s: Mapped[int] = mapped_column(Integer, default=30, server_default="30")
    # the camera's 20-char token: write-only through the API, stored as-is like
    # web_pass (whoever reads this DB already controls the boards)
    prusa_token: Mapped[str | None] = mapped_column(String(20))
    # Position in the custom board order (#197): the same on every client.
    # NULL = never placed (a new board) → after the placed ones.
    sort_order: Mapped[int | None] = mapped_column(Integer)


class Photo(Base):
    __tablename__ = "photos"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[str] = mapped_column(String(16), index=True)
    seq: Mapped[int | None] = mapped_column(Integer)
    day: Mapped[str] = mapped_column(String(8), index=True)  # YYYYMMDD
    rel_path: Mapped[str] = mapped_column(String(255), unique=True)
    size: Mapped[int] = mapped_column(Integer)
    trigger: Mapped[str] = mapped_column(String(16))
    meta_json: Mapped[str] = mapped_column(Text, default="{}")
    created_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow, index=True)
    # the board's local capture time, "YYYYMMDDHHMMSS" (day + the filename's
    # HHMMSS): what the gallery's date-time range filters and sorts on, since
    # a frame can reach the archive long after it was taken
    taken: Mapped[str | None] = mapped_column(String(14), index=True)


class EnrollRequest(Base):
    __tablename__ = "enroll_requests"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[str] = mapped_column(String(16), ForeignKey("devices.device_id"), index=True)
    cn: Mapped[str] = mapped_column(String(255))
    pubkey_fp: Mapped[str] = mapped_column(String(64))
    csr_pem: Mapped[str] = mapped_column(Text)
    # pending | approved | denied | superseded
    status: Mapped[str] = mapped_column(String(16), default="pending", index=True)
    reason: Mapped[str | None] = mapped_column(String(64))  # new-device | rekey
    created_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow)
    decided_at: Mapped[datetime | None] = mapped_column(DateTime)
    decided_by: Mapped[str | None] = mapped_column(String(64))


class EnrollLedger(Base):
    __tablename__ = "enroll_ledger"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[str] = mapped_column(String(16), index=True)
    cn: Mapped[str] = mapped_column(String(255))
    serial_hex: Mapped[str] = mapped_column(String(40))
    not_after: Mapped[datetime] = mapped_column(DateTime)
    issued_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow, index=True)


class ApiToken(Base):
    """A bearer token for scripts and MCP (#141). Only the SHA-256 of the
    secret is stored; the secret is shown once, at creation."""

    __tablename__ = "api_tokens"

    id: Mapped[str] = mapped_column(String(12), primary_key=True)  # public part
    name: Mapped[str] = mapped_column(String(64))
    owner_iss: Mapped[str] = mapped_column(String(255))
    owner_sub: Mapped[str] = mapped_column(String(255))
    owner_name: Mapped[str] = mapped_column(String(255))  # display only
    secret_hash: Mapped[str] = mapped_column(String(64), unique=True)
    scope: Mapped[str] = mapped_column(String(16))  # read | control
    devices: Mapped[str | None] = mapped_column(Text)  # JSON list; NULL = every device
    created_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow)
    expires_at: Mapped[datetime] = mapped_column(DateTime)
    last_used_at: Mapped[datetime | None] = mapped_column(DateTime)
    revoked_at: Mapped[datetime | None] = mapped_column(DateTime)


class AuditLog(Base):
    __tablename__ = "audit_log"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    ts: Mapped[datetime] = mapped_column(DateTime, default=utcnow, index=True)
    actor_kind: Mapped[str] = mapped_column(String(16))  # session | token
    actor: Mapped[str] = mapped_column(String(255))
    token_id: Mapped[str | None] = mapped_column(String(12))
    ip: Mapped[str | None] = mapped_column(String(64))
    surface: Mapped[str] = mapped_column(String(8))  # rest | mcp | ws
    operation: Mapped[str] = mapped_column(String(96))
    device_id: Mapped[str | None] = mapped_column(String(16), index=True)
    result: Mapped[str] = mapped_column(String(32))
    detail: Mapped[str | None] = mapped_column(Text)


class CoreDump(Base):
    """One crash dump a board holds, and where the collector got with it (#214).
    Identity = (device, sha, bytes, crc): the same dump is never handled twice.
    Only decoded facts live here — task, reason, frames. The raw dump (a dump
    holds WiFi PSK, web password, keys) is never stored."""

    __tablename__ = "coredumps"
    __table_args__ = (UniqueConstraint("device_id", "sha", "size", "crc"),)

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    device_id: Mapped[str] = mapped_column(String(16), index=True)
    sha: Mapped[str] = mapped_column(String(64))  # app ELF sha256 prefix that wrote it
    size: Mapped[int] = mapped_column(Integer, default=0)
    crc: Mapped[str] = mapped_column(String(16), default="")
    # requested | undecodable | not-reported | report-failed | erase-pending | erased
    status: Mapped[str] = mapped_column(String(24), default="requested")
    detail: Mapped[str] = mapped_column(Text, default="")  # why, in a line
    task: Mapped[str] = mapped_column(String(64), default="")
    reason: Mapped[str] = mapped_column(String(128), default="")
    frames: Mapped[str] = mapped_column(Text, default="[]")  # JSON [{fn,file,line,addr}], top first
    fingerprint: Mapped[str] = mapped_column(Text, default="[]")
    release: Mapped[str] = mapped_column(String(64), default="")
    event_id: Mapped[str] = mapped_column(String(40), default="")
    created_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow)
    updated_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow)


class Melody(Base):
    """The melody bank (#215): named "Hz:ms,…" tunes shared by every operator.
    Seeded with one public-domain piece only (migration 0010); no copyrighted
    melody ships as a default."""

    __tablename__ = "melodies"

    id: Mapped[int] = mapped_column(Integer, primary_key=True, autoincrement=True)
    name: Mapped[str] = mapped_column(String(40), unique=True)
    notes: Mapped[str] = mapped_column(String(400))
    created_at: Mapped[datetime] = mapped_column(DateTime, default=utcnow)
