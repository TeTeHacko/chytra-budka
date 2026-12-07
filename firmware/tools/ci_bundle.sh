#!/usr/bin/env bash
# tools/ci_bundle.sh — build the release bundle (field + bench) into OUT_DIR.
#
# Usage: CB_VERSION=v0.17.0 tools/ci_bundle.sh <out_dir>
#
# Runs in CI (.gitea/workflows/firmware-release.yml, inside espressif/idf)
# on a tag, and the same way on a workstation. The bundle is what
# `ota_upload.sh --from-ci <tag>` downloads: it flashes bench/ for the HIL
# gate, signs field/chytra-budka.bin with the YubiKey and ships it. CI
# never sees the signing key; the image carries no secrets (#31).
#
#   field/   chytra-budka.bin (unsigned), .elf, .map, project_description.json,
#            .cb_build_profile — the OTA image + what coredumps need
#   bench/   flash_args + the files it lists — flashed by the HIL gate
#   bundle.json   version, commit, IDF version
#   SHA256SUMS    over everything above
#
# CB_VERSION pins the embedded app version: the CI build tree is a `git
# archive` without .git, so IDF can't `git describe` and reads version.txt
# instead (removed again on exit). Without CB_VERSION, a local checkout
# describes itself as usual.

set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FW_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
OUT="${1:?usage: CB_VERSION=vX.Y.Z ci_bundle.sh <out_dir>}"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
cd "$FW_DIR"

if [ -n "${CB_VERSION:-}" ]; then
  [ ! -e version.txt ] || {
    echo "ERROR: firmware/version.txt already exists" >&2
    exit 1
  }
  echo "$CB_VERSION" >version.txt
  trap 'rm -f "$FW_DIR/version.txt"' EXIT
fi
[ -f tools/le_isrg_roots.pem ] || tools/fetch_le_roots.sh >/dev/null

tools/build.sh field
tools/build.sh bench

version() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["project_version"])' "$1/project_description.json"; }
VERSION="$(version build-field)"
[ "$(version build)" = "$VERSION" ] || {
  echo "ERROR: field and bench builds disagree on the version" >&2
  exit 1
}

rm -rf "${OUT:?}/field" "${OUT:?}/bench"
mkdir -p "$OUT/field" "$OUT/bench"
for f in chytra-budka.bin chytra-budka.elf chytra-budka.map project_description.json .cb_build_profile; do
  cp build-field/"$f" "$OUT/field/"
done
# flash_args names the bench images by path relative to the build dir; keep
# that layout so `esptool write-flash @flash_args` works from bench/.
cp build/flash_args build/project_description.json "$OUT/bench/"
while IFS= read -r f; do
  mkdir -p "$OUT/bench/$(dirname "$f")"
  cp "build/$f" "$OUT/bench/$f"
done < <(grep -oE '[^ ]+\.bin' build/flash_args)

COMMIT="$(git -C "$FW_DIR" rev-parse HEAD 2>/dev/null || echo "${CB_COMMIT:-unknown}")"
python3 - "$OUT/bundle.json" "$VERSION" "$COMMIT" "${IDF_VERSION:-$(idf.py --version 2>/dev/null)}" <<'EOF'
import json, sys
out, version, commit, idf = sys.argv[1:]
json.dump({"app": "chytra-budka", "version": version, "commit": commit, "idf": idf}, open(out, "w"), indent=2)
EOF
(cd "$OUT" && find field bench bundle.json -type f | sort | xargs sha256sum >SHA256SUMS)
echo "✓ bundle ${VERSION} → ${OUT}"
