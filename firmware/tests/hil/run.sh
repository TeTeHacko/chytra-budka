#!/usr/bin/env bash
# Run the HIL suite with the provisioning credentials already in the
# environment.
#
# Why this exists: every HIL session factory-resets the bench (the autouse
# reset_board fixture), so the run MUST be able to re-provision it onto the
# station LAN afterwards. Those creds live in the operator's ~/.bashrc behind a
# keyring, which means they resolve to EMPTY in any non-interactive shell — a
# script, a CI step, an agent. The suite then skips provisioning, leaves the
# board sitting in its SoftAP, and every later test fails with "no route to
# host": a missing variable that reads like dead hardware. That has cost real
# debugging time more than once.
#
# So take them from NetworkManager, which has the network saved anyway. The PSK
# is only ever assigned to a variable, never printed.
#
#   ./run.sh                          # the OTA gate's selection
#   ./run.sh test_wifi_provision.py   # one module
#   CB_SWEEP=1 ./run.sh test_jpeg_sweep.py
#   ./run.sh --flash test_x.py        # erase + USB-flash this tree's build/
#                                     # first, under the same lock hold (#142)
#
# CB_PROVISION_SSID may be overridden to point at another saved network; the
# station network the boards belong on is "IoT-Network", NOT the host's own
# "HomeNet" (ota_upload.sh derives the active WLAN as a fallback, which is the
# wrong one).
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"

: "${CB_PROVISION_SSID:=IoT-Network}"
export CB_PROVISION_SSID

if [[ -z "${CB_PROVISION_PSK:-}" ]]; then
  if ! nmcli -g NAME connection show 2>/dev/null \
    | grep -qxF "$CB_PROVISION_SSID"; then
    echo "run.sh: no NetworkManager connection named '$CB_PROVISION_SSID'." >&2
    echo "        Save it (or set CB_PROVISION_SSID/CB_PROVISION_PSK yourself)" >&2
    echo "        — without it the bench cannot be re-provisioned after the" >&2
    echo "        session's factory reset." >&2
    exit 2
  fi
  CB_PROVISION_PSK="$(nmcli -s -g 802-11-wireless-security.psk \
    connection show "$CB_PROVISION_SSID" 2>/dev/null)"
  if [[ -z "$CB_PROVISION_PSK" ]]; then
    echo "run.sh: NetworkManager returned no PSK for '$CB_PROVISION_SSID'." >&2
    echo "        Reading a saved secret needs an authorised session — run" >&2
    echo "        this from your own desktop session, or export" >&2
    echo "        CB_PROVISION_PSK yourself." >&2
    exit 2
  fi
fi
export CB_PROVISION_PSK

# The broker client cert. server/secrets/ is gitignored, so it exists only in
# the main checkout — a run from a worktree used to find no cert, skip ALL 107
# tests and still exit 0 (#94). Look in the main checkout too, and refuse to
# start without one: a HIL run that can't reach the broker tests nothing.
# (CB_MQTT_USER/CB_MQTT_PASS for a plain local broker still work; only their
# presence is tested, the values are never expanded.)
repo_top="$(git rev-parse --show-toplevel)"
main_top="$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")"
if [[ -z "${CB_MQTT_CERT:-}" ]]; then
  for top in "$repo_top" "$main_top"; do
    if [[ -f "$top/server/secrets/hil-runner.pem" ]]; then
      export CB_MQTT_CERT="$top/server/secrets/hil-runner.pem"
      export CB_MQTT_KEY="${CB_MQTT_KEY:-$top/server/secrets/hil-runner.key}"
      export CB_MQTT_CAFILE="${CB_MQTT_CAFILE:-$top/server/secrets/ca_chain.pem}"
      break
    fi
  done
fi
if [[ -n "${CB_MQTT_USER:+set}" && -n "${CB_MQTT_PASS:+set}" ]]; then
  :
elif [[ -z "${CB_MQTT_CERT:-}" || ! -f "$CB_MQTT_CERT" || ! -f "${CB_MQTT_KEY:-}" || ! -f "${CB_MQTT_CAFILE:-}" ]]; then
  echo "run.sh: no MQTT client certificate (hil-runner.pem/.key + ca_chain.pem)." >&2
  echo "        Looked in server/secrets/ of this tree and of the main checkout," >&2
  echo "        or set CB_MQTT_CERT/CB_MQTT_KEY/CB_MQTT_CAFILE. Without it every" >&2
  echo "        test skips and the run proves nothing. Issue one with" >&2
  echo "        server/scripts/issue-client-cert.sh hil-runner." >&2
  exit 2
fi

# The venv is gitignored too: this tree's, else the main checkout's.
VENV="$PWD/.venv/bin/python"
[[ -x "$VENV" ]] || VENV="$main_top/firmware/tests/hil/.venv/bin/python"
[[ -x "$VENV" ]] || VENV="python3"

# --flash: flash this tree's firmware/build onto the board under test inside
# the same lock hold, so no queued flash or HIL of another session can slip in
# between "flash my build" and "test it" (#142). Same mechanism as the
# ota_upload gate: flash_safe.sh inherits CB_BENCH_LOCK_HELD.
# -b cb-<id> / --board cb-<id>: the board under test, as flash_safe.sh takes
# it (same as CB_HIL_BOARD). Options may come anywhere; the rest goes to
# pytest. run_args.sh says why (an unknown -b once flashed the wrong board).
# shellcheck source=SCRIPTDIR/run_args.sh
. ./run_args.sh
hil_run_args "$@" || exit 2
# shellcheck disable=SC2154  # set by hil_run_args (run_args.sh)
FLASH=$HIL_ARG_FLASH
# shellcheck disable=SC2154
set -- "${HIL_ARGS[@]}"

# No arguments → exactly what firmware/tools/ota_upload.sh gates on.
if [[ $# -eq 0 ]]; then
  set -- -m "not manual"
fi

# One user of the bench at a time — a flash or /debug/* poke mid-run makes the
# results meaningless.
# shellcheck source=SCRIPTDIR/../../tools/bench_lock.sh
. ../../tools/bench_lock.sh
# The board under test = the manifest's (#131): its own lock, so two boards on
# the desk can be tested at once. The bench keeps cb-bench.lock.
HIL_BOARD="${HIL_ARG_BOARD:-${CB_HIL_BOARD:-cb-ex01}}"
if [[ -n "${CB_HIL_MANIFEST:-}" ]]; then
  m_board="$(sed -nE 's/^board[[:space:]]*=[[:space:]]*"([^"]+)".*/\1/p' "$CB_HIL_MANIFEST" | head -1)"
  if [[ -n "$HIL_ARG_BOARD" && "$m_board" != "$HIL_ARG_BOARD" ]]; then
    echo "run.sh: -b $HIL_ARG_BOARD but CB_HIL_MANIFEST is for '$m_board'" >&2
    exit 2
  fi
  HIL_BOARD="$m_board"
fi
# pytest picks its board from CB_HIL_BOARD (conftest), not from -b: without
# this export `-b cb-ex05` locked ex05 but tested the default cb-ex01,
# outside that board's lock (2026-11-11).
export CB_HIL_BOARD="$HIL_BOARD"
# pytest's own arguments are checked BEFORE the lock and any flash: a usage
# error (exit 4) used to surface only after the erase-flash.
if [[ -z "${CB_HIL_NO_PREFLIGHT:-}" ]]; then
  rc=0
  "$VENV" -m pytest --collect-only -q -p no:cacheprovider "$@" >/dev/null 2>&1 || rc=$?
  if [[ $rc -eq 4 || $rc -eq 2 ]]; then
    echo "run.sh: pytest refuses these arguments ($*) — nothing locked or flashed:" >&2
    "$VENV" -m pytest --collect-only -q -p no:cacheprovider "$@" 2>&1 | tail -3 >&2
    exit 2
  fi
fi
who="HIL run.sh $*"
[[ $FLASH == true ]] && who="HIL run.sh --flash $*"
bench_lock "$who" "$HIL_BOARD"

# An erase or factory reset re-keys the board; refuse one the manager would
# hold for operator approval (enroll_trust.sh, #181).
# shellcheck source=SCRIPTDIR/enroll_trust.sh
. ./enroll_trust.sh
if [[ -z "${CB_HIL_NO_RESET:-}" ]]; then
  COMPOSE="$(git rev-parse --show-toplevel)/server/docker-compose.prod.yml"
  rc=0
  TRUSTED="$(hil_enroll_trusted "$HIL_BOARD" "$COMPOSE")" || rc=$?
  if [[ $rc -ne 0 ]]; then
    echo "run.sh: REFUSING — $HIL_BOARD is not in CB_ENROLL_TRUSTED_DEVICES (${TRUSTED:-none found}, $COMPOSE)." >&2
    echo "        The run wipes its TLS key; its re-enroll would wait for an operator and" >&2
    echo "        leave it offline. Add it there (and deploy), or set CB_HIL_NO_RESET=1." >&2
    exit 2
  fi
  rc=0
  SKIPPED="$(hil_weblogin_skipped "$HIL_BOARD" "$COMPOSE")" || rc=$?
  if [[ $rc -ne 0 ]]; then
    echo "run.sh: REFUSING — $HIL_BOARD is not in CB_WEB_LOGIN_AUTO_SKIP (${SKIPPED:-none found}, $COMPOSE)." >&2
    echo "        The manager would set a web login right after the run's factory reset and" >&2
    echo "        every HTTP test would read 401. Add it there (and deploy), or CB_HIL_NO_RESET=1." >&2
    exit 2
  fi
fi

# A UC96 meter the board under test reads (manifest [keepalive], #181): the
# meter turns its BT off when no central holds it, and the run keeps this
# board's BLE off for ~25–30 min. Another bench board holds it meanwhile and
# hands it back after the restore (tools/uc96_keepalive.sh).
MANIFEST="${CB_HIL_MANIFEST:-boards/$HIL_BOARD.toml}"
KA_METER="" KA_KEEPER="" KA_NAME=""
if [[ -f "$MANIFEST" && -z "${CB_HIL_NO_KEEPALIVE:-}" && -z "${CB_HIL_NO_RESET:-}" ]]; then
  KA_METER="$(sed -n '/^\[keepalive\]/,/^\[/s/^meter[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$MANIFEST" | head -1)"
  KA_KEEPER="$(sed -n '/^\[keepalive\]/,/^\[/s/^keeper[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$MANIFEST" | head -1)"
  KA_NAME="$(sed -n '/^\[keepalive\]/,/^\[/s/^name[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$MANIFEST" | head -1)"
fi
KA="$(git rev-parse --show-toplevel)/tools/uc96_keepalive.sh"
if [[ -n "$KA_METER" ]]; then
  echo "→ HIL: $KA_KEEPER holds UC96 $KA_METER during the run"
  if ! "$KA" hold "$KA_KEEPER" "$KA_METER" "${KA_NAME:-UC96_BLE}"; then
    echo "run.sh: REFUSING — no keep-alive for UC96 $KA_METER; the run would leave the meter" >&2
    echo "        dark (an owner power cycle). Free $KA_KEEPER, or CB_HIL_NO_KEEPALIVE=1." >&2
    exit 2
  fi
fi

if [[ $FLASH == true ]]; then
  # erase-flash as the ota_upload gate does: a plain flash keeps the board's
  # STA config, it is still rebooting when reset_board looks (3 s), counts as
  # "already reset" and then comes up in STA, not the AP the suite joins.
  # The manifest's build.sh profile picks the build dir (#181: a rev4 carrier
  # takes bench-rev4, whose compile-default pins are safe on rev4's bus0).
  PROFILE="bench"
  if [[ -f "$MANIFEST" ]]; then
    PROFILE="$(sed -nE 's/^profile[[:space:]]*=[[:space:]]*"([^"]+)".*/\1/p' "$MANIFEST" | head -1)"
  fi
  case "${PROFILE:-bench}" in
    bench) BUILD_SUB="build" ;;
    bench-rev4) BUILD_SUB="build-rev4" ;;
    *)
      echo "run.sh --flash: manifest profile '$PROFILE' has no HIL build (bench, bench-rev4)" >&2
      exit 2
      ;;
  esac
  echo "→ HIL: flashing firmware/$BUILD_SUB ($PROFILE) onto $HIL_BOARD"
  ../../tools/flash_safe.sh -b "$HIL_BOARD" -B "$BUILD_SUB" erase-flash flash
fi

echo "→ HIL: provisioning SSID '$CB_PROVISION_SSID' (PSK from NetworkManager)"
# Not exec: bench_lock's EXIT trap removes the .who note when we finish (#94).
# conftest fails the session when no test passed, so an all-skipped run is red.
rc=0
"$VENV" -m pytest "$@" || rc=$?
if [[ -n "$KA_METER" ]]; then
  # after the session's restore turned this board's BLE back on
  "$KA" release "$KA_KEEPER" "$KA_METER" "$HIL_BOARD" || {
    echo "run.sh: the UC96 hand-back to $HIL_BOARD failed — the run is not done" >&2
    [[ $rc -ne 0 ]] || rc=3
  }
fi
exit "$rc"
