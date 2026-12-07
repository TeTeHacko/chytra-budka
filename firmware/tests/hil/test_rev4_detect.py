"""
test_rev4_detect — board_detect turns a factory-reset rev4 board into rev4 by
itself (#208, REV4_PORT §8a).

Every HIL session factory-resets the board (board=auto), and board_wired then
pushes board=rev4 from the manifest, so the detection path never ran in HIL.
This test reads state/cfg/board right after provisioning, BEFORE anything is
wired: on a rev4 board with its chips powered, board_detect must already have
seen them on D6/D7, written the preset and rebooted. It must run before any
test that uses board_wired — run it first, on its own:

    CB_HIL_BOARD=cb-ex04 ./run.sh test_rev4_detect.py test_rev4.py

If detection didn't happen, the test fails; the board is then still online
on board=auto, and the session's restore puts the manifest/snapshot back
like after any run (pm, #208).
"""

from __future__ import annotations

import os

import conftest
import hil_board
import pytest


@pytest.mark.needs("bq25798")
def test_board_detect_picks_rev4_by_itself(provisioned_sta, mqtt_rec, bench_id):
    if os.environ.get("CB_HIL_NO_RESET") or not conftest._reset_state["done"]:
        pytest.skip("this session did not factory-reset the board — nothing to detect")
    want = hil_board.current().cfg.get("board")
    if want not in ("rev4", "rev4.4"):
        pytest.skip("not a rev4 board")
    tca = "0x21" if want == "rev4.4" else "0x20"  # rev4.4: A0 strapped high (#182)
    got = mqtt_rec.wait_for(f"{bench_id}/state/cfg/board", lambda p: True, timeout=30.0)
    assert got.decode().strip() == want, (
        f"after the factory reset the board says board={got.decode()!r}: board_detect did not "
        f"recognise the {want} chips on D6/D7 (BQ25798 0x6B + TCA9534 {tca})"
    )
