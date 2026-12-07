/* ota_version_cmp (#122): semver + commits-ahead ordering, unparseable
 * strings refused so the OTA guard can fail closed. */
#include <assert.h>
#include <stdio.h>

#include "ota_version.h"

static int n_checks;

static void lt(const char *a, const char *b) {
    int c = 99, d = 99;
    if (!ota_version_cmp(a, b, &c) || c >= 0 || !ota_version_cmp(b, a, &d) || d <= 0) {
        fprintf(stderr, "FAIL: want %s < %s (got %d / %d)\n", a, b, c, d);
        assert(0);
    }
    n_checks++;
}

static void eq(const char *a, const char *b) {
    int c = 99;
    if (!ota_version_cmp(a, b, &c) || c != 0) {
        fprintf(stderr, "FAIL: want %s == %s (got %d)\n", a, b, c);
        assert(0);
    }
    n_checks++;
}

static void bad(const char *a) {
    int c = 99;
    if (ota_version_cmp(a, "v0.19.3", &c) || ota_version_cmp("v0.19.3", a, &c)) {
        fprintf(stderr, "FAIL: \"%s\" should not parse\n", a ? a : "(null)");
        assert(0);
    }
    n_checks++;
}

int main(void) {
    lt("v0.19.1", "v0.19.3");
    lt("v0.19.3", "v0.20.0");
    lt("v0.9.9", "v0.10.0");          /* numeric, not lexical */
    lt("v0.99.99", "v1.0.0");
    lt("v0.19.3", "v0.19.3-2-g4bd8491");
    lt("v0.19.3-2-g4bd8491", "v0.19.3-10-gabcdef0");
    lt("v0.19.3-10-gabcdef0", "v0.19.4");
    lt("v0.20.0-rc1", "v0.20.0");     /* prerelease before its release */
    lt("v0.20.0-rc9", "v0.20.0-rc10");
    lt("v0.20.0-rc1", "v0.20.0-rc1-3-g1234abc");
    lt("v0.20.0-rc1-3-g1234abc", "v0.20.0-rc2");
    lt("v0.20.0-beta", "v0.20.0-rc1");
    lt("v0.19.3", "v0.20.0-rc1");

    eq("v0.19.3", "v0.19.3");
    eq("v0.19.3", "v0.19.3-dirty");
    eq("v0.19.3-2-g4bd8491", "v0.19.3-2-g1111111-dirty"); /* hash does not order */

    bad(NULL);
    bad("");
    bad("0.19.3");
    bad("v0.19");
    bad("v0.19.x");
    bad("v0.19.3-");
    bad("v0.19.3--1");
    bad("4bd8491");
    bad("v0.19.3-2-g4bd8491-rc1");    /* prerelease after the describe part */
    bad("v0.19.3-dirty-2-g4bd8491");
    bad("v0.19.3-a b");

    printf("test_ota_version: %d checks OK\n", n_checks);
    return 0;
}
