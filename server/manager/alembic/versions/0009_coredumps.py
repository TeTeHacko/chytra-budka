"""coredumps: what the collector did with each board's crash dump (#214)

Revision ID: 0009
Revises: 0008
Create Date: 2026-11-11

Re-runnable like 0006/0008: a half-applied run must not fail on the retry.
"""

import sqlalchemy as sa
from alembic import op

revision = "0009"
down_revision = "0008"
branch_labels = None
depends_on = None


def upgrade() -> None:
    insp = sa.inspect(op.get_bind())
    if "coredumps" in insp.get_table_names():
        return
    op.create_table(
        "coredumps",
        sa.Column("id", sa.Integer(), primary_key=True, autoincrement=True),
        sa.Column("device_id", sa.String(16), nullable=False),
        sa.Column("sha", sa.String(64), nullable=False),
        sa.Column("size", sa.Integer(), nullable=False, server_default="0"),
        sa.Column("crc", sa.String(16), nullable=False, server_default=""),
        sa.Column("status", sa.String(24), nullable=False, server_default="requested"),
        sa.Column("detail", sa.Text(), nullable=False, server_default=""),
        sa.Column("task", sa.String(64), nullable=False, server_default=""),
        sa.Column("reason", sa.String(128), nullable=False, server_default=""),
        sa.Column("frames", sa.Text(), nullable=False, server_default="[]"),
        sa.Column("fingerprint", sa.Text(), nullable=False, server_default="[]"),
        sa.Column("release", sa.String(64), nullable=False, server_default=""),
        sa.Column("event_id", sa.String(40), nullable=False, server_default=""),
        sa.Column("created_at", sa.DateTime(), nullable=False),
        sa.Column("updated_at", sa.DateTime(), nullable=False),
        sa.UniqueConstraint("device_id", "sha", "size", "crc"),
    )
    op.create_index("ix_coredumps_device_id", "coredumps", ["device_id"])


def downgrade() -> None:
    op.drop_table("coredumps")
