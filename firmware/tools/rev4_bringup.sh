#!/usr/bin/env bash
# tools/rev4_bringup.sh — read-back checks for one rev4/garden board at bring-up.
#
#   rev4_bringup.sh <cb-xxxxxx> [--host <name|ip>] [--pump N]
#
# Prints what the board reports against what REV4_PORT.md §8 expects: board
# knob, firmware, selftest keys, the I²C scan (/i2c), expander state
# (state/pins), rails (state/power), charger (state/charger), live input
# levels (cmd/inputs → diag/inputs, a read request only). Read-only,
# except --pump N (garden): one 3 s dose of pump N, watched on state/pumpN.
#
# One board, named explicitly. It refuses the fleet's ids: the field board and
# the camera boards are never a bring-up target.
#
# Everything here goes over MQTT/HTTPS. Opening the XIAO's USB serial port
# RESETS the chip (USB-CDC, even with DTR/RTS held low), so take a boot log
# over serial only when a fresh boot is what you want (#163).
set -euo pipefail

FLEET=(cb-ex02 cb-ex03 cb-ex04 cb-ex05 cb-ex01)

DEV="${1:-}"
[[ "$DEV" =~ ^cb-[0-9a-f]{6}$ ]] || {
  echo "usage: $0 <cb-xxxxxx> [--host <name|ip>] [--pump N]" >&2
  exit 2
}
shift
HOST="${DEV}.lan"
PUMP=""
while [ $# -gt 0 ]; do
  case "$1" in
    --host)
      HOST="$2"
      shift 2
      ;;
    --pump)
      PUMP="$2"
      shift 2
      ;;
    *)
      echo "unknown arg $1" >&2
      exit 2
      ;;
  esac
done
# CB_BRINGUP_ALLOW=<id> lets a smoke test read the bench (read-only steps).
for f in "${FLEET[@]}"; do
  [ "$DEV" = "$f" ] && { [ "${CB_BRINGUP_ALLOW:-}" != "$DEV" ] || [ -n "$PUMP" ]; } && {
    echo "refusing: $DEV is a fleet/bench board, not a bring-up board" >&2
    exit 2
  }
done
[ -z "$PUMP" ] || [[ "$PUMP" =~ ^[1-3]$ ]] || {
  echo "--pump takes 1..3" >&2
  exit 2
}

# tools/mqtt.sh needs the operator cert, which only the main checkout has.
MAIN_TOP="$(dirname "$(git -C "$(dirname "${BASH_SOURCE[0]}")" rev-parse --path-format=absolute --git-common-dir)")"
MQ="$MAIN_TOP/tools/mqtt.sh"
rd() { timeout 8 "$MQ" read-one "$DEV/$1" 2>/dev/null | tail -1 || true; }

FAIL=0
ok() { printf '  ok    %s\n' "$*"; }
bad() {
  printf '  FAIL  %s\n' "$*"
  FAIL=1
}
hdr() { printf '\n== %s\n' "$*"; }

hdr "1. online + firmware"
av="$(rd state/availability)"
if [ "$av" = "online" ]; then ok "availability online"; else bad "availability: '${av:-none}' — board not on the broker (WiFi/enrol?)"; fi
fw="$(rd state/fw_version)"
echo "        fw: ${fw:-none}"
board="$(rd state/cfg/board)"
case "$board" in
  rev4 | garden) ok "board=$board" ;;
  *) bad "board='${board:-none}' — auto-detect didn't take; check the boot log, then cmd/cfg/board rev4|garden" ;;
esac

hdr "2. selftest (diag/selftest)"
st="$(rd diag/selftest)"
if [ -n "$st" ]; then
  python3 - "$st" <<'PY'
import json, sys
d = json.loads(sys.argv[1])
for k in ("board", "sht40_in", "spl07", "charger", "sd", "camera", "wifi", "mqtt"):
    print(f"        {k:9} {d.get(k, '(absent)')}")
print(f"        summary   {d.get('summary')}")
PY
else
  bad "no diag/selftest yet (published once after boot)"
fi

hdr "3. I2C scan (https://$HOST/i2c)"
scan="$(curl -sk -m 15 "https://$HOST/i2c" || true)"
if [ -z "$scan" ]; then
  bad "/i2c not reachable on $HOST (use --host <ip>; web login set → open it in a browser)"
else
  found="$(printf '%s\n' "$scan" | sed -n 's/^bus0.*found: //p' | head -1)"
  echo "        bus0 found: ${found:-?}"
  want="0x20 0x46 0x48 0x76 0x6b"
  [ "$board" = "garden" ] && want="0x20 0x46 0x76"
  for a in $want; do
    if printf '%s' "$found" | grep -qw "$a"; then ok "$a present"; else bad "$a missing"; fi
  done
fi

hdr "4. expander (state/pins xp)"
pins="$(rd state/pins)"
if [ -n "$pins" ]; then
  if python3 - "$pins" <<'PY'
import json, sys
d = json.loads(sys.argv[1])
xp = d.get("xp", [])
if not xp:
    print("        (no expander in the map)")
for e in xp:
    print(f"        xp{e['k']} {e['type']} 0x{e['addr']:02x}: {e['st']}")
for s in d.get("slots", []):
    if s["s"].startswith("x") or not s.get("ok", True):
        print(f"        {s['s']:4} {s['fn']:12} ok={s['ok']} pwr={s['pwr']}")
sys.exit(0 if xp and all(e["st"] == "ok" for e in xp) else 1)
PY
  then
    ok "expander ok"
  else
    bad "expander not ok (absent = no ACK at 0x20; type-mismatch = check xpK_type)"
  fi
else
  bad "no state/pins"
fi

hdr "5. rails (state/power)"
pw="$(rd state/power)"
echo "        ${pw:-none}"

hdr "6. charger (state/charger)"
ch="$(rd state/charger)"
[ -n "$ch" ] && echo "        $ch" || echo "        (none — no BQ25798 on this board, or not powered from J1)"

hdr "7. inputs now (cmd/inputs → diag/inputs; 0 = low, -1 = unavailable)"
log="$(mktemp)"
timeout 8 "$MQ" log "$DEV/diag/inputs" >"$log" 2>/dev/null &
lp=$!
sleep 2
"$MQ" publish "$DEV/cmd/inputs" 1 >/dev/null 2>&1
wait "$lp" || true
inp="$(sed -n 's/.*Payload([ 0-9]*): //p' "$log" | tail -1)"
rm -f "$log"
echo "        ${inp:-none (firmware older than #163?)}"

if [ -n "$PUMP" ]; then
  hdr "8. pump $PUMP: one 3 s dose"
  log="$(mktemp)"
  timeout 15 "$MQ" log "$DEV/state/pump$PUMP" >"$log" 2>/dev/null &
  lp=$!
  sleep 2
  "$MQ" publish "$DEV/cmd/pump" "{\"n\":$PUMP,\"s\":3}" >/dev/null 2>&1
  wait "$lp" || true
  seq="$(sed -n 's/.*Payload([ 0-9]*): //p' "$log" | tr '\n' ' ')"
  rm -f "$log"
  echo "        state/pump$PUMP: $seq"
  case "$seq" in
    *ON*OFF*) ok "ON then OFF — now check the pump LED / gate by hand" ;;
    *) bad "no ON→OFF — level guard (state/water), lockout, or pumps not ready (boot log)" ;;
  esac
fi

echo
[ "$FAIL" = 0 ] && echo "all checks ok" || echo "some checks FAILED — see REV4_PORT.md §8 for what to do"
exit "$FAIL"
