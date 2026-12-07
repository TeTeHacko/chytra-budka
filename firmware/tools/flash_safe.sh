#!/usr/bin/env bash
# tools/flash_safe.sh — MAC-allowlist guard for idf.py flash.
#
# Refuses to flash any device that isn't reached through a MAC-pinned
# udev symlink (/dev/esp32-<mac>) AND whose MAC isn't on the allowlist
# in tools/devices.txt.
#
# Why a wrapper at all
# --------------------
# Production eFuse burns are irreversible. A distracted operator
# running `idf.py -p /dev/ttyACM0 flash` against the wrong physical
# board can brick a field unit with a stale signing key (or, in the
# pre-production stage, push an unsigned dev build to a board that
# was supposed to stay OTA-only). This wrapper makes the safe path
# the default and the unsafe path explicit (use raw `idf.py flash`
# only when you genuinely want it).
#
# Why the symlink (not esptool read-mac)
# --------------------------------------
# `esptool.py read-mac` puts the chip into bootloader mode, which
# interrupts the running firmware. We don't want a pre-flight check
# to itself disrupt the device. Per host/README.md the udev
# rule pins /dev/esp32-<mac> to a specific MAC, so the symlink name
# IS the safety boundary — extract the MAC suffix and check the
# allowlist without touching the chip.
#
# Usage
# -----
#   tools/flash_safe.sh -p /dev/esp32-<mac> [flash | flash monitor | ...]
#   tools/flash_safe.sh -b cb-<id> [flash | ...]        (board id → its MAC in
#                                                     devices.txt → its symlink)
#   tools/flash_safe.sh -p /dev/esp32-<mac> --image <dir>   (erase + flash a
#                                                     prebuilt image, e.g. CI bench/)
#
# Example:
#   tools/flash_safe.sh -p /dev/esp32-aabbccddee01 flash

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ALLOWLIST="$SCRIPT_DIR/devices.txt"
# OTA-only boards. Refused even if someone puts them on the allowlist.
FIELD_MACS="aabbccddee02"

# Find the -p|--port value in the args and pass everything through to idf.py.
# --image DIR flashes a prebuilt image instead (a CI bundle's bench/: flash_args
# + the files it lists) with esptool: erase, then write-flash @flash_args.
PORT=""
BOARD=""
IMAGE=""
ARGS=()
while [ $# -gt 0 ]; do
  case "$1" in
    -b | --board)
      BOARD="${2:?-b needs a board id (cb-<6hex>)}"
      shift 2
      ;;
    -p | --port)
      PORT="${2:-}"
      ARGS+=("$1" "$2")
      shift 2
      ;;
    --image)
      IMAGE="${2:?--image needs a directory}"
      shift 2
      ;;
    *)
      ARGS+=("$1")
      shift
      ;;
  esac
done

# -b cb-<id>: the allowlist line whose MAC ends in <id> names the port.
if [ -n "$BOARD" ]; then
  [ -z "$PORT" ] || {
    echo "ERROR: give -p or -b, not both." >&2
    exit 1
  }
  tail6=$(echo "${BOARD#cb-}" | tr '[:upper:]' '[:lower:]')
  [[ "$tail6" =~ ^[0-9a-f]{6}$ ]] || {
    echo "ERROR: board id '$BOARD' is not cb-<6hex>." >&2
    exit 1
  }
  BMAC=$(grep -oiE "^[0-9a-f]{6}${tail6}([[:space:]]|$)" "$ALLOWLIST" 2>/dev/null | head -1 | tr -d '[:space:]' | tr '[:upper:]' '[:lower:]' || true)
  if [ -z "$BMAC" ]; then
    echo "REFUSING: no allowlist entry for $BOARD in $ALLOWLIST." >&2
    exit 1
  fi
  PORT="/dev/esp32-$BMAC"
  ARGS=(-p "$PORT" "${ARGS[@]}")
fi

if [ -z "$PORT" ]; then
  echo "ERROR: -p <port> (or -b <board-id>) is required. Use the /dev/esp32-<mac> symlink, not a raw ttyACMn." >&2
  exit 1
fi

# Symlink convention: /dev/esp32-<12-hex-mac>
BASE=$(basename "$PORT")
case "$BASE" in
  esp32-*)
    MAC=${BASE#esp32-}
    MAC=$(echo "$MAC" | tr '[:upper:]' '[:lower:]')
    ;;
  *)
    cat >&2 <<EOF
ERROR: $PORT is not a MAC-pinned udev symlink (expected /dev/esp32-<mac>).
       The symlink IS the safety boundary — raw /dev/ttyACMn can shuffle
       across replug/USB-hub re-enumerate and reach the wrong board.
       See host/README.md for the udev rule that creates these.
EOF
    exit 1
    ;;
esac

if [ ! -f "$ALLOWLIST" ]; then
  cat >&2 <<EOF
ERROR: allowlist $ALLOWLIST not found.

       It is operator-local (a list of your real boards) and therefore
       gitignored, so a fresh clone never has one. Create it from the
       template and put your bench board's MAC in it:

           cp $SCRIPT_DIR/devices.txt.example $ALLOWLIST

       Format: one lowercase 12-hex MAC per line — the same digits the
       /dev/esp32-<mac> udev symlink is named after (see host/README.md).
EOF
  exit 1
fi

if ! [[ "$MAC" =~ ^[0-9a-f]{12}$ ]]; then
  echo "ERROR: $PORT: '$MAC' is not a 12-hex MAC." >&2
  exit 1
fi
for f in $FIELD_MACS; do
  if [ "$MAC" = "$f" ]; then
    echo "REFUSING: $MAC is the field board (cb-${f:6}) — OTA-only, never USB-flashed." >&2
    exit 1
  fi
done

# Allowlist match: ${MAC} as a whole field at start of line (comments OK after whitespace).
if ! grep -qiE "^${MAC}([[:space:]]|$)" "$ALLOWLIST"; then
  cat >&2 <<EOF
REFUSING: MAC $MAC is not in $ALLOWLIST.
       Add it explicitly only if this is the right target.
       Field / OTA-only boards must stay off the allowlist so a
       distracted USB flash can't downgrade or unsign them.
EOF
  exit 1
fi

# One user of the bench at a time (a HIL run must not be flashed under).
# shellcheck source=SCRIPTDIR/bench_lock.sh
. "$SCRIPT_DIR/bench_lock.sh"
bench_lock "flash_safe ${ARGS[*]}" "cb-${MAC:6}"

if [ -n "$IMAGE" ]; then
  [ -f "$IMAGE/flash_args" ] || {
    echo "ERROR: $IMAGE/flash_args not found — not a flashable image dir." >&2
    exit 1
  }
  echo "flash_safe: $MAC on allowlist; erase + flash prebuilt image $IMAGE"
  cd "$IMAGE"
  python -m esptool --chip esp32s3 -p "$PORT" -b 460800 erase-flash
  # Not exec: bench_lock's EXIT trap has to run afterwards (#94).
  python -m esptool --chip esp32s3 -p "$PORT" -b 460800 \
    --before default-reset --after hard-reset write-flash @flash_args
  exit $?
fi

# ── Source ESP-IDF if needed (same as build.sh) ───────────────────────────
if ! command -v idf.py >/dev/null 2>&1; then
  IDF_EXPORT="${IDF_EXPORT:-${HOME}/.espressif/v6.1/esp-idf/export.sh}"
  if [ ! -f "$IDF_EXPORT" ]; then
    echo "ERROR: idf.py not on PATH and IDF export not found at ${IDF_EXPORT}." >&2
    echo "       Source ESP-IDF v6.1 first, or set IDF_EXPORT=/path/to/export.sh" >&2
    exit 3
  fi
  echo "→ sourcing ESP-IDF: ${IDF_EXPORT}"
  # shellcheck disable=SC1090
  . "$IDF_EXPORT" >/dev/null
fi

# idf.py resolves the project (and its build/ config) from the CWD. Don't
# trust the caller's directory: run from the repo/worktree root and idf.py
# finds no CMakeLists.txt, "builds" nothing, prints a one-line notice and
# exits 0 — leaving the board on whatever stale image it had. That silent
# no-op flash burned ~an hour once (a board kept running an old build while
# every "flash" reported success). Always run from the firmware project root
# next to this script, and fail loudly if it isn't one.
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)" # tools/ -> firmware/
cd "$PROJECT_DIR" || {
  echo "ERROR: cannot cd to $PROJECT_DIR" >&2
  exit 1
}
if [ ! -f CMakeLists.txt ]; then
  echo "ERROR: no CMakeLists.txt in $PROJECT_DIR — not an ESP-IDF project dir." >&2
  exit 1
fi
# idf.py -B <dir> (run.sh passes the manifest profile's build dir, #181).
BUILD_SUB="build"
for ((i = 0; i < ${#ARGS[@]}; i++)); do
  [ "${ARGS[$i]}" = "-B" ] && BUILD_SUB="${ARGS[$((i + 1))]:-}"
done
if [ ! -d "$BUILD_SUB" ]; then
  cat >&2 <<EOF
ERROR: no $BUILD_SUB/ in $PROJECT_DIR.
       Run firmware/tools/build.sh <profile> first. A bare idf.py flash here
       would reconfigure this tree with a PROFILE-LESS config (no bench
       /debug/* endpoints, no field signing posture) and flash that — see
       firmware/README.md "Build".
EOF
  exit 1
fi

echo "flash_safe: $MAC on allowlist; flashing from $PROJECT_DIR with idf.py ${ARGS[*]}"
# Not exec: bench_lock's EXIT trap has to run afterwards (#94).
idf.py "${ARGS[@]}"
