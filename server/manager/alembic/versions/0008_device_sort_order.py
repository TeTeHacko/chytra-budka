"""devices.sort_order: the custom board order, kept server-side (#197)

Revision ID: 0008
Revises: 0007
Create Date: 2026-11-09

Re-runnable like 0006: a half-applied run must not fail on the retry.
"""

import sqlalchemy as sa
from alembic import op

revision = "0008"
down_revision = "0007"
branch_labels = None
depends_on = None


def upgrade() -> None:
    insp = sa.inspect(op.get_bind())
    if "sort_order" not in {c["name"] for c in insp.get_columns("devices")}:
        op.add_column("devices", sa.Column("sort_order", sa.Integer(), nullable=True))


def downgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.drop_column("sort_order")
