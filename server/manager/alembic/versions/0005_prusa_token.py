"""devices: the Prusa Connect camera token (#136)

Revision ID: 0005
Revises: 0004
Create Date: 2026-11-04

Entered in the manager UI, write-only through the API (GET says only whether
one is set). Stored as-is, like web_pass.
"""

import sqlalchemy as sa
from alembic import op

revision = "0005"
down_revision = "0004"
branch_labels = None
depends_on = None


def upgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.add_column(sa.Column("prusa_token", sa.String(20), nullable=True))


def downgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.drop_column("prusa_token")
