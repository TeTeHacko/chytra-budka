#!/usr/bin/env bash
# Wire + restore a HIL board from its manifest, no tests (#181). Takes the
# board's lock. Usage: CB_HIL_BOARD=cb-ex05 ./restore.sh
set -euo pipefail
cd "$(dirname "$0")"
HIL_BOARD="${CB_HIL_BOARD:-cb-ex01}"
# shellcheck source=SCRIPTDIR/../../tools/bench_lock.sh
. ../../tools/bench_lock.sh
bench_lock "HIL restore.sh" "$HIL_BOARD"
main_top="$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")"
# The broker client cert, found the way run.sh finds it (paths only).
if [[ -z "${CB_MQTT_CERT:-}" ]]; then
  for top in "$(git rev-parse --show-toplevel)" "$main_top"; do
    if [[ -f "$top/server/secrets/hil-runner.pem" ]]; then
      export CB_MQTT_CERT="$top/server/secrets/hil-runner.pem"
      export CB_MQTT_KEY="${CB_MQTT_KEY:-$top/server/secrets/hil-runner.key}"
      export CB_MQTT_CAFILE="${CB_MQTT_CAFILE:-$top/server/secrets/ca_chain.pem}"
      break
    fi
  done
fi
VENV=".venv/bin/python"
[[ -x "$VENV" ]] || VENV="$main_top/firmware/tests/hil/.venv/bin/python"
CB_HIL_BOARD="$HIL_BOARD" "$VENV" restore.py
