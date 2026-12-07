"""The coredump push never erases the dump (#214).

Only cmd/coredump {"erase":true} — sent by the manager after it has decoded
and reported the dump — may clear it. A failed, partial or refused upload
must leave it on the board. Checked at the source: coredump_push.cpp calls
no erase, and does no flash access on its PSRAM-stack task (#117)."""

from __future__ import annotations

import re
from pathlib import Path

SRC = (Path(__file__).resolve().parents[2] / "main" / "coredump_push.cpp").read_text()


def test_push_never_erases():
    for call in ("esp_core_dump_image_erase", "diag_erase_coredump", "esp_partition_erase"):
        assert call not in SRC, call


def test_no_flash_access_on_the_push_task():
    body = SRC[SRC.index("void push_task(void *arg)") :]
    body = body[: body.index("\n}\n")]
    assert not re.search(r"esp_flash_read|esp_partition_read|esp_core_dump_image_get|nvs_", body)
