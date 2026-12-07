"""devices: the board's web-UI login, set by the manager

Revision ID: 0003
Revises: 0002
Create Date: 2026-10-13

The manager sets a random web password per board (cmd/auth) and keeps it to
mint login tokens for links to the board. Stored as-is: whoever reads this
DB already controls the boards through the broker credentials next to it.
"""

import sqlalchemy as sa
from alembic import op

revision = "0003"
down_revision = "0002"
branch_labels = None
depends_on = None


def upgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.add_column(sa.Column("web_user", sa.String(32), nullable=True))
        b.add_column(sa.Column("web_pass", sa.String(64), nullable=True))


def downgrade() -> None:
    with op.batch_alter_table("devices") as b:
        b.drop_column("web_pass")
        b.drop_column("web_user")
