# shellcheck shell=bash
# firmware/tests/hil/run_args.sh — run.sh's own options, sourced (run.sh, its
# hil_unit test).
#
# hil_run_args <args…> sets
#   HIL_ARG_FLASH  true|false  (--flash)
#   HIL_ARG_BOARD  cb-<id> or "" (-b cb-<id> | --board cb-<id> | --board=cb-<id>)
#   HIL_ARGS       the rest, in order, for pytest
# Options may come anywhere. Returns 2 with a message on a bad one.
#
# Why: run.sh had no -b. `run.sh --flash -b cb-ex05 …` passed -b on to
# pytest, so the board fell back to cb-ex01, which was erase-flashed with
# the wrong build before pytest refused the option (#209, 2026-11-11).
# shellcheck disable=SC2034  # HIL_ARG_* / HIL_ARGS are read by run.sh
hil_run_args() {
  HIL_ARG_FLASH=false
  HIL_ARG_BOARD=""
  HIL_ARGS=()
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --flash) HIL_ARG_FLASH=true ;;
      -b | --board)
        if [[ $# -lt 2 || -z "$2" || "$2" == -* ]]; then
          echo "run.sh: $1 needs a board id (cb-<6hex>)" >&2
          return 2
        fi
        HIL_ARG_BOARD="$2"
        shift
        ;;
      --board=*) HIL_ARG_BOARD="${1#--board=}" ;;
      *) HIL_ARGS+=("$1") ;;
    esac
    shift
  done
  if [[ -n "$HIL_ARG_BOARD" && ! "$HIL_ARG_BOARD" =~ ^cb-[0-9a-f]{6}$ ]]; then
    echo "run.sh: board '$HIL_ARG_BOARD' is not a cb-<6hex> id" >&2
    return 2
  fi
  return 0
}
