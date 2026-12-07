# shellcheck shell=bash
# enroll_trust.sh — is a board allowed to re-key without operator approval?
#
# An erase or factory reset gives the board a new TLS key, and the manager
# sends a re-key back to its TOFU approval queue unless the id is listed in
# CB_ENROLL_TRUSTED_DEVICES (server/docker-compose.prod.yml). A HIL run on an
# unlisted board strands it offline with no cert (#181). Sourced by run.sh;
# tested by tests/hil_unit/test_enroll_trust.py.
#
#   hil_enroll_trusted <board-id> <compose-file>
#     prints the trusted list; exit 0 = listed, 1 = not listed, 2 = no list found

hil_enroll_trusted() {
  local board="$1" compose="$2" list
  [[ -f "$compose" ]] || return 2
  list="$(sed -nE 's/.*CB_ENROLL_TRUSTED_DEVICES:[^:]*:-([^}]*)\}.*/\1/p' "$compose" | head -1 | tr -d ' "')"
  [[ -n "$list" ]] || return 2
  echo "$list"
  [[ ",$list," == *",$board,"* ]]
}

# The manager sets a web login on every board it sees without one, except the
# boards in CB_WEB_LOGIN_AUTO_SKIP. A HIL run factory-resets the board and
# expects the gate off (or the runner's CB_HTTP_USER/PASS): a board missing
# from the list gets a manager login seconds after the reset and every HTTP
# test reads 401 (cb-ex05, 2026-11-10). Same contract as hil_enroll_trusted.
hil_weblogin_skipped() {
  local board="$1" compose="$2" list
  [[ -f "$compose" ]] || return 2
  list="$(sed -nE 's/.*CB_WEB_LOGIN_AUTO_SKIP:[^:]*:-([^}]*)\}.*/\1/p' "$compose" | head -1 | tr -d ' "')"
  [[ -n "$list" ]] || return 2
  echo "$list"
  [[ ",$list," == *",$board,"* ]]
}
