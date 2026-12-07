"""devices: Prusa Connect remote webcam opt-in (#136)

Revision ID: 0004
Revises: 0003
Create Date: 2026-11-04

Per board: enabled (default off) and the snapshot interval in seconds. The
camera token is added by 0005.
"""

import sqlalchemy as sa
from alembic import op

revision = "0004"
down_revision = "0003"
branch_labels = None
depends_on = None


def upgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.add_column(sa.Column("prusa_enabled", sa.Boolean(), nullable=False, server_default="0"))
        b.add_column(
            sa.Column("prusa_interval_s", sa.Integer(), nullable=False, server_default="30")
        )


def downgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.drop_column("prusa_interval_s")
        b.drop_column("prusa_enabled")
