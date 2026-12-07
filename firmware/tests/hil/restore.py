"""Put a HIL board back without a test run (#181): its manifest's [cfg]
wiring, then its [restore] (BLE allowlist, cfg, operator DSN), echo-checked.

For a board a run left half-set-up (e.g. stranded offline, then approved by
hand). Run it through ./restore.sh, which takes the board's lock:

    CB_HIL_BOARD=cb-ex05 ./restore.sh

Exit 0 = wired and restored; 1 = the problems are printed."""

from __future__ import annotations

import os
import sys

import conftest
import hil_board


def main() -> int:
    board = hil_board.current()
    creds = {
        "user": os.environ.get("CB_MQTT_USER", ""),
        "password": os.environ.get("CB_MQTT_PASS", ""),
    }
    if not conftest._wait_availability(board.id, creds, b"online", timeout=30.0):
        print(f"{board.id} is not MQTT-online", file=sys.stderr)
        return 1
    problems = conftest.wire_board(board, board.id, creds)
    problems += conftest.restore_board(board, board.id, creds)
    for p in problems:
        print(p, file=sys.stderr)
    if not problems:
        print(f"{board.id}: wired per {board.path.name} and restored")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
