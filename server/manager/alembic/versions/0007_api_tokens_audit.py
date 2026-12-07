"""api_tokens + audit_log (#141)

Revision ID: 0007
Revises: 0006
Create Date: 2026-11-04

Idempotent (SQLite DDL is not transactional here: a run killed half way must
be re-runnable) and set-based (no row loops): only CREATE TABLE / INDEX, each
guarded by an inspector check.
"""

import sqlalchemy as sa
from alembic import op

revision = "0007"
down_revision = "0006"
branch_labels = None
depends_on = None


def upgrade() -> None:
    insp = sa.inspect(op.get_bind())
    if not insp.has_table("api_tokens"):
        op.create_table(
            "api_tokens",
            sa.Column("id", sa.String(12), primary_key=True),
            sa.Column("name", sa.String(64), nullable=False),
            sa.Column("owner_iss", sa.String(255), nullable=False),
            sa.Column("owner_sub", sa.String(255), nullable=False),
            sa.Column("owner_name", sa.String(255), nullable=False),
            sa.Column("secret_hash", sa.String(64), nullable=False, unique=True),
            sa.Column("scope", sa.String(16), nullable=False),
            sa.Column("devices", sa.Text(), nullable=True),
            sa.Column("created_at", sa.DateTime(), nullable=False),
            sa.Column("expires_at", sa.DateTime(), nullable=False),
            sa.Column("last_used_at", sa.DateTime(), nullable=True),
            sa.Column("revoked_at", sa.DateTime(), nullable=True),
        )
    if not insp.has_table("audit_log"):
        op.create_table(
            "audit_log",
            sa.Column("id", sa.Integer(), primary_key=True, autoincrement=True),
            sa.Column("ts", sa.DateTime(), nullable=False),
            sa.Column("actor_kind", sa.String(16), nullable=False),
            sa.Column("actor", sa.String(255), nullable=False),
            sa.Column("token_id", sa.String(12), nullable=True),
            sa.Column("ip", sa.String(64), nullable=True),
            sa.Column("surface", sa.String(8), nullable=False),
            sa.Column("operation", sa.String(96), nullable=False),
            sa.Column("device_id", sa.String(16), nullable=True),
            sa.Column("result", sa.String(32), nullable=False),
            sa.Column("detail", sa.Text(), nullable=True),
        )
    have = {i["name"] for i in sa.inspect(op.get_bind()).get_indexes("audit_log")}
    if "ix_audit_log_ts" not in have:
        op.create_index("ix_audit_log_ts", "audit_log", ["ts"])
    if "ix_audit_log_device_id" not in have:
        op.create_index("ix_audit_log_device_id", "audit_log", ["device_id"])


def downgrade() -> None:
    op.drop_table("audit_log")
    op.drop_table("api_tokens")
