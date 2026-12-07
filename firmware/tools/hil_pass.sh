# shellcheck shell=bash
# firmware/tools/hil_pass.sh — sourced (ota_upload.sh, its hil_unit test).
#
# A passed HIL gate, remembered so that re-running ota_upload.sh on the same
# bundle (a retry after a canary abort, a second --sign after a YubiKey/PIN
# failure) doesn't spend another ~35 min on the bench (#242).
#
# The key is everything the gate's verdict depends on:
#   - the bench image the gate flashed: flash_args + every file it lists
#     (bootloader, partition table, otadata, app) — hil_pass_image_sha;
#   - the board it ran on (cb-<6 hex>);
#   - the HIL suite: the git tree of firmware/tests/hil — hil_pass_suite.
# A record is written only after the suite exits 0. It expires after
# max_days (default 7): a bench whose wiring changed gets re-checked.

# hil_pass_image_sha <dir with flash_args>
#   sha256 over flash_args and the sha256 of each file it lists. Prints
#   nothing (and returns 1) if flash_args or a listed file is missing.
hil_pass_image_sha() {
  local dir=$1 f
  local -a bins
  [ -f "$dir/flash_args" ] || return 1
  mapfile -t bins < <(grep -oE '[^ ]+\.bin' "$dir/flash_args")
  [ "${#bins[@]}" -gt 0 ] || return 1
  for f in "${bins[@]}"; do [ -f "$dir/$f" ] || return 1; done
  {
    sha256sum <"$dir/flash_args"
    for f in "${bins[@]}"; do
      printf '%s ' "$f"
      sha256sum <"$dir/$f"
    done
  } | sha256sum | cut -d' ' -f1
}

# hil_pass_suite <repo>
#   Tree hash of firmware/tests/hil at HEAD. Prints nothing (returns 1) when
#   the suite has uncommitted changes: what ran would not be what the hash
#   names, so such a run is neither looked up nor recorded.
hil_pass_suite() {
  local repo=$1
  [ -z "$(git -C "$repo" status --porcelain -- firmware/tests/hil 2>/dev/null)" ] || return 1
  git -C "$repo" rev-parse "HEAD:firmware/tests/hil" 2>/dev/null
}

# hil_pass_key <image_sha> <board> <suite>  → the record's file name
hil_pass_key() {
  [ -n "$1" ] && [ -n "$2" ] && [ -n "$3" ] || return 1
  printf '%s-%s-%s\n' "$2" "${1:0:16}" "${3:0:12}"
}

# hil_pass_lookup <dir> <key> [max_days=7] [now_epoch]
#   Prints the record and returns 0 when a pass for <key> is younger than
#   max_days; returns 1 otherwise (no record, expired, unreadable).
hil_pass_lookup() {
  local dir=$1 key=$2 max_days=${3:-7} now=${4:-$(date +%s)} rec epoch
  rec="$dir/$key"
  [ -n "$key" ] && [ -f "$rec" ] || return 1
  epoch="$(sed -n 's/^epoch=//p' "$rec" | head -1)"
  [[ "$epoch" =~ ^[0-9]+$ ]] || return 1
  [ $((now - epoch)) -le $((max_days * 86400)) ] || return 1
  cat "$rec"
}

# hil_pass_record <dir> <key> <version> <summary> [now_epoch]
#   Writes the record (atomically). <summary> = pytest's last line, e.g.
#   "141 passed, 44 skipped in 2213.15s".
hil_pass_record() {
  local dir=$1 key=$2 version=$3 summary=$4 now=${5:-$(date +%s)}
  [ -n "$key" ] || return 1
  mkdir -p "$dir"
  printf 'epoch=%s\ndate=%s\nversion=%s\nresult=%s\n' \
    "$now" "$(date -d "@$now" '+%Y-%m-%d %H:%M')" "$version" "$summary" >"$dir/.$key.tmp"
  mv -f "$dir/.$key.tmp" "$dir/$key"
}

# hil_pass_check <dir> <key> <rehil:true|false> [max_days=7] [now_epoch]
#   The gate's decision: prints the record and returns 0 = skip the suite;
#   returns 1 = run it (no key, --rehil, no fresh record).
hil_pass_check() {
  local dir=$1 key=$2 rehil=$3
  [ -n "$key" ] && [ "$rehil" != true ] || return 1
  hil_pass_lookup "$dir" "$key" "${4:-7}" "${5:-$(date +%s)}"
}
