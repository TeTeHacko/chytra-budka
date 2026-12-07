"""melodies: the melody bank, seeded with one public-domain piece (#215)

Revision ID: 0010
Revises: 0009
Create Date: 2026-11-11

Re-runnable like 0006/0008/0009. The seed is Tárrega's Gran Vals (1902, public
domain), written out as Hz:ms; nothing copyrighted is shipped.
"""

from datetime import UTC, datetime

import sqlalchemy as sa
from alembic import op

revision = "0010"
down_revision = "0009"
branch_labels = None
depends_on = None

GRAN_VALS = (
    "1319:214,1175:214,740:429,831:429,1109:214,988:214,587:429,659:429,"
    "988:214,880:214,554:429,659:429,880:857"
)


def upgrade() -> None:
    insp = sa.inspect(op.get_bind())
    if "melodies" not in insp.get_table_names():
        op.create_table(
            "melodies",
            sa.Column("id", sa.Integer(), primary_key=True, autoincrement=True),
            sa.Column("name", sa.String(40), nullable=False, unique=True),
            sa.Column("notes", sa.String(400), nullable=False),
            sa.Column("created_at", sa.DateTime(), nullable=False),
        )
    t = sa.table(
        "melodies",
        sa.column("name", sa.String),
        sa.column("notes", sa.String),
        sa.column("created_at", sa.DateTime),
    )
    have = op.get_bind().execute(sa.select(sa.func.count()).select_from(t)).scalar()
    if not have:
        op.bulk_insert(
            t,
            [
                {
                    "name": "Gran Vals — Tárrega",
                    "notes": GRAN_VALS,
                    "created_at": datetime.now(UTC).replace(tzinfo=None),
                }
            ],
        )


def downgrade() -> None:
    op.drop_table("melodies")
