# shellcheck shell=bash
# tools/ota_devices.sh — the fleet list and the --only selection for
# ota_upload.sh (sourced; tests: tests/hil_unit/test_ota_only.py).
#
# Known device IDs, in ROLLOUT ORDER — the canary gate aborts the rollout on
# the first board that doesn't come back healthy, so the order is the
# blast-radius order:
#   1. bench ex01 — normally ota_enabled=OFF (it is USB-flashed, and the
#      HIL gate already flashed this very build onto it), so it is skipped
#      gracefully; kept here so a bench with OTA switched on still gets it.
#   2. the boards on the desk — recoverable.
#   3. field ex02: OTA-only, so it must never be the canary.
#   4. ex03 LAST: the rack camera in the garage across town — the board
#      we most need up and the one nobody can reach to power-cycle.
# shellcheck disable=SC2034  # used by the sourcing script
OTA_DEVICES=(cb-ex01 cb-ex04 cb-ex05 cb-ex02 cb-ex03)

# ota_select "<comma list>" → the chosen boards, one per line, in rollout
# order (whatever order the list gave). Empty list = every board. Unknown,
# duplicate or empty entries → message on stderr, return 2.
ota_select() {
  local list="$1" item dev
  if [ -z "$list" ]; then
    printf '%s\n' "${OTA_DEVICES[@]}"
    return 0
  fi
  local -A want=()
  local IFS=','
  for item in $list; do
    if [ -z "$item" ]; then
      echo "ERROR: --only: empty entry in '${list}'" >&2
      return 2
    fi
    local known=false
    for dev in "${OTA_DEVICES[@]}"; do [ "$dev" = "$item" ] && known=true; done
    if [ "$known" != true ]; then
      echo "ERROR: --only: unknown board '${item}' (known: ${OTA_DEVICES[*]})" >&2
      return 2
    fi
    if [ -n "${want[$item]:-}" ]; then
      echo "ERROR: --only: '${item}' given twice" >&2
      return 2
    fi
    want[$item]=1
  done
  unset IFS
  for dev in "${OTA_DEVICES[@]}"; do
    [ -n "${want[$dev]:-}" ] && echo "$dev"
  done
  return 0
}

# ota_only_guard <reader> <chosen…> — boards poll the published manifest on
# their own (2 min after boot, then every CONFIG_CHYTRA_BUDKA_OTA_PERIOD_S)
# whenever ota_enabled=ON; cmd/ota only makes it immediate. So publishing for
# "--only A,B" would still reach every other board with ota_enabled=ON.
# Refuse unless every board NOT chosen reads ota_enabled=OFF (retained,
# through <reader> <board> → "ON"/"OFF"/""). Unknown counts as ON: fail
# closed. Returns 0 when safe, 3 (and lists the boards + the fix) otherwise.
ota_only_guard() {
  local reader="$1"
  shift
  local -A chosen=()
  local dev bad=()
  for dev in "$@"; do chosen[$dev]=1; done
  for dev in "${OTA_DEVICES[@]}"; do
    [ -n "${chosen[$dev]:-}" ] && continue
    local v
    v="$("$reader" "$dev" || true)"
    [ "$v" = "OFF" ] || bad+=("${dev}(ota_enabled=${v:-unknown})")
  done
  if [ ${#bad[@]} -gt 0 ]; then
    echo "ERROR: --only: these boards are not chosen but would pull the image on their" >&2
    echo "       own from the published manifest: ${bad[*]}" >&2
    echo "       Pause each first (and put it back after the real release):" >&2
    echo "         tools/mqtt.sh publish <board>/cmd/cfg/ota_enabled OFF" >&2
    return 3
  fi
  return 0
}
