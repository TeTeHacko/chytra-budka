# shellcheck shell=bash
# firmware/tools/image_diff.sh — sourced (ota_upload.sh, its hil_unit test).
#
# image_diff <repo> <paths-file> <from> <to>
#   Files that differ between two commits in what goes into the image or the
#   HIL run: the paths CI archives (tools/image_paths.txt), minus what never
#   reaches the board or the HIL gate —
#     firmware/hw                hardware sources
#     firmware/**/*.md           docs
#     firmware/**/.gitignore
#     firmware/tests/hil_unit    host-only tests of the harness and tools:
#                                they run on the PC, not on the board or in
#                                the HIL gate (v0.19.17: a tools-only commit
#                                touching test_seg7.py after the tag made
#                                --from-ci refuse with "HEAD differs").
#   Prints one path per line; nothing = the image and the HIL run are the same.
image_diff() {
  local repo=$1 paths_file=$2 from=$3 to=$4
  local -a image_paths
  mapfile -t image_paths < <(sed '/^#/d;/^$/d' "$paths_file")
  git -C "$repo" diff --name-only "$from" "$to" -- \
    "${image_paths[@]}" ':(exclude)firmware/hw' ':(exclude,glob)firmware/**/*.md' \
    ':(exclude,glob)firmware/**/.gitignore' ':(exclude)firmware/tests/hil_unit'
}
