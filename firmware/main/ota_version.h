// ota_version.h — order two firmware version strings for the OTA downgrade
// guard (#122). Pure C, no IDF: covered by tests/native/test_ota_version.c.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Compare two `git describe` versions as the build stamps them:
 *
 *   v<major>.<minor>.<patch>[-<prerelease>][-<ahead>-g<hash>][-dirty]
 *
 * e.g. "v0.19.3", "v0.20.0-rc1", "v0.19.3-2-g4bd8491-dirty". Order is semver
 * (a prerelease sorts before its release), then commits ahead of the tag; the
 * hash and "-dirty" do not order. Two builds of the same describe compare
 * equal.
 *
 * Returns false when either string does not parse — the caller fails CLOSED.
 * Otherwise sets *cmp to <0, 0 or >0 for a < b, a == b, a > b. */
bool ota_version_cmp(const char *a, const char *b, int *cmp);

#ifdef __cplusplus
}
#endif
