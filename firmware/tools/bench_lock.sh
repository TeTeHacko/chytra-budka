# shellcheck shell=bash
# firmware/tools/bench_lock.sh — one user of the bench board at a time.
#
# Several agent sessions share the desk. Two of them on the bench at once
# (one running HIL, the other USB-flashing or poking /debug/*) silently wreck
# each other's results. Everything that drives the bench sources this file and
# calls bench_lock first: tests/hil/run.sh, tools/flash_safe.sh and the HIL
# gate in tools/ota_upload.sh.
#
#   . "$SCRIPT_DIR/bench_lock.sh"
#   bench_lock "flash_safe" [cb-<id>]   # exits 75 if someone else holds it
#   bench_unlock                        # optional; runs on exit anyway
#
# One lock per physical board (#131): cb-<id> → $XDG_RUNTIME_DIR/cb-<id>.lock,
# except the bench cb-ex01 (and no board given), which keeps the name
# cb-bench.lock forever — the agent notes, the charters and every session's
# `cat …/cb-bench.lock.who` check rely on it. Two boards on the desk = two
# independent locks.
#
# The lock is an flock on fd 9; it dies with the process. A child of the
# holder (gate → flash_safe → run.sh) sees CB_BENCH_LOCK_HELD = the lock it
# holds and does not try again for that board. CB_BENCH_WAIT=1 waits instead
# of failing.
#
# <lock>.who says who holds it, for people who `cat` it before poking
# the board by hand. Only the process that took the lock removes it, from an
# EXIT trap — so a caller must NOT `exec` its payload (a trap does not survive
# exec; that left a stale .who claiming the bench after every HIL run, #94).
# Run the payload as a child and let the script exit normally.

CB_BENCH_BOARD_DEFAULT="cb-ex01"
_CB_LOCK_DIR="${XDG_RUNTIME_DIR:-/tmp}"
CB_BENCH_LOCK="${CB_BENCH_LOCK:-$_CB_LOCK_DIR/cb-bench.lock}"

# The lock file of a board id (cb-<6hex>); empty / the bench → cb-bench.lock.
bench_lock_path() {
  local id="${1:-}"
  if [ -z "$id" ] || [ "$id" = "$CB_BENCH_BOARD_DEFAULT" ]; then
    printf '%s\n' "$CB_BENCH_LOCK"
  else
    printf '%s/cb-%s.lock\n' "$_CB_LOCK_DIR" "${id#cb-}"
  fi
}

# Announce the hold on MQTT too: retained cb-<id>/state/lock = JSON while held,
# cleared (empty retained) on release, so the manager's pin editor and other
# tools off this host can see "HIL in progress" and refuse (#164). The .who
# file lives in $XDG_RUNTIME_DIR here, invisible to them. Best effort: no
# broker / no operator cert = the lock still works, just unannounced.
# CB_BENCH_LOCK_NO_MQTT=1 turns it off (offline work, the native tests).
_bench_lock_mqtt() {
  [ -z "${CB_BENCH_LOCK_NO_MQTT:-}" ] || return 0
  local id="$1" payload="$2" top mq
  top="$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" || return 0
  mq="$(dirname "$top")/tools/mqtt.sh"
  [ -x "$mq" ] || return 0
  timeout 5 "$mq" publish -r "$id/state/lock" "$payload" >/dev/null 2>&1 || true
}

bench_lock() {
  local who="${1:-bench}"
  local lock
  lock="$(bench_lock_path "${2:-}")"
  # Held by our parent for this same board. ("1" = a pre-#131 holder: the bench.)
  if [ -n "${CB_BENCH_LOCK_HELD:-}" ]; then
    if [ "$CB_BENCH_LOCK_HELD" = "$lock" ] || { [ "$CB_BENCH_LOCK_HELD" = 1 ] && [ "$lock" = "$CB_BENCH_LOCK" ]; }; then
      return 0
    fi
    echo "bench_lock: already holding $CB_BENCH_LOCK_HELD, refusing to take $lock too" >&2
    exit 75
  fi
  CB_BENCH_LOCK="$lock"
  exec 9>>"$CB_BENCH_LOCK"
  if [ -n "${CB_BENCH_WAIT:-}" ]; then
    flock 9
  elif ! flock -n 9; then
    echo "bench_lock: $(basename "$CB_BENCH_LOCK" .lock) is in use — $(cat "$CB_BENCH_LOCK.who" 2>/dev/null || echo 'holder unknown')" >&2
    echo "            wait for it to finish, or CB_BENCH_WAIT=1 to queue." >&2
    exit 75
  fi
  printf '%s, pid %s, since %s, in %s\n' "$who" "$$" "$(date +%H:%M)" "$PWD" >"$CB_BENCH_LOCK.who"
  _CB_BENCH_LOCK_ID="${2:-$CB_BENCH_BOARD_DEFAULT}"
  _CB_BENCH_LOCK_ID="cb-${_CB_BENCH_LOCK_ID#cb-}"
  # started/since = when it was taken (since kept for older readers),
  # heartbeat = refreshed every CB_BENCH_LOCK_HEARTBEAT_S (300) by a watcher
  # that stops when the holder dies, so a stale heartbeat = a dead holder.
  local started host w
  started="$(date -Iseconds)"
  host="$(hostname)"
  w="${who//\"/}"
  _bench_lock_payload() {
    printf '{"held":true,"who":"%s","started":"%s","since":"%s","heartbeat":"%s","host":"%s"}' \
      "$1" "$2" "$2" "$(date -Iseconds)" "$3"
  }
  _bench_lock_mqtt "$_CB_BENCH_LOCK_ID" "$(_bench_lock_payload "$w" "$started" "$host")"
  if [ -z "${CB_BENCH_LOCK_NO_MQTT:-}" ]; then
    local owner=$$
    # fd 9 closed in the watcher: it must never keep the flock alive.
    (
      exec 9>&-
      while sleep "${CB_BENCH_LOCK_HEARTBEAT_S:-300}" && kill -0 "$owner" 2>/dev/null; do
        _bench_lock_mqtt "$_CB_BENCH_LOCK_ID" "$(_bench_lock_payload "$w" "$started" "$host")"
      done
    ) >/dev/null 2>&1 &
    _CB_BENCH_LOCK_HB=$!
  fi
  export CB_BENCH_LOCK_HELD="$CB_BENCH_LOCK"
  # Not exported: a child that inherits CB_BENCH_LOCK_HELD is not the owner and
  # must never remove the holder's .who.
  _CB_BENCH_LOCK_OWNER=$$
  # Chain onto any EXIT trap the caller already has; INT/TERM exit through it.
  local prev
  prev="$(trap -p EXIT | sed -E "s/^trap -- '(.*)' EXIT$/\1/")"
  # shellcheck disable=SC2064  # expand $prev now, on purpose
  trap "bench_unlock${prev:+; $prev}" EXIT
  trap 'exit 130' INT
  trap 'exit 143' TERM
}

bench_unlock() {
  [ "${_CB_BENCH_LOCK_OWNER:-}" = "$$" ] || return 0
  rm -f "$CB_BENCH_LOCK.who"
  [ -z "${_CB_BENCH_LOCK_HB:-}" ] || kill "$_CB_BENCH_LOCK_HB" 2>/dev/null || true
  _bench_lock_mqtt "${_CB_BENCH_LOCK_ID:-$CB_BENCH_BOARD_DEFAULT}" ""
  exec 9>&-
  unset CB_BENCH_LOCK_HELD _CB_BENCH_LOCK_OWNER _CB_BENCH_LOCK_HB
}
