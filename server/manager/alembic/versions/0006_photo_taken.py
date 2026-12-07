"""photos.taken: the capture time the gallery filters on (#140)

Revision ID: 0006
Revises: 0005
Create Date: 2026-11-04

"YYYYMMDDHHMMSS" in the archive's local time: the day bucket plus the HHMMSS
the filename starts with (<mactail>/<day>/<HHMMSS>_<seq>_<trigger>.jpg).

Written to be re-runnable and fast: SQLite has no transactional DDL here, so
a run that is killed half way (a deploy's healthcheck) leaves the column
behind with the revision unchanged, and the retry must not fail on it; and
the backfill is ONE statement, not a row-by-row loop (60k rows took 20 s on a
local disk, far longer on ceph-fuse).
"""

import sqlalchemy as sa
from alembic import op

revision = "0006"
down_revision = "0005"
branch_labels = None
depends_on = None


def upgrade() -> None:
    insp = sa.inspect(op.get_bind())
    if "taken" not in {c["name"] for c in insp.get_columns("photos")}:
        op.add_column("photos", sa.Column("taken", sa.String(14), nullable=True))
    # name part starts right after "<mactail>/<day>/": instr('/') + 9 + 1
    find = "strpos" if op.get_bind().dialect.name == "postgresql" else "instr"
    op.execute(
        sa.text(
            "UPDATE photos SET taken = day || substr(rel_path, "
            f"{find}(rel_path, '/') + 10, 6) WHERE taken IS NULL AND length(day) = 8"
        )
    )
    if "ix_photos_taken" not in {i["name"] for i in insp.get_indexes("photos")}:
        op.create_index("ix_photos_taken", "photos", ["taken"])


def downgrade() -> None:
    op.drop_index("ix_photos_taken", table_name="photos")
    with op.batch_alter_table("photos") as b:
        b.drop_column("taken")
