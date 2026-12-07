/* test_photo_hold — #201: a live stream may hold queued photos only briefly.
 *
 * v0.19.15 field boards kept every photo in photo_queue from the evening to
 * 03:40: a manager push stayed open and the #64 hold had no end. Checks the
 * cap rule (photo_hold.h) and that drain_task uses it instead of a bare
 * "stream open → break". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "photo_hold.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    b[n] = '\0';
    fclose(f);
    return b;
}

int main(void) {
    const int64_t M = PHOTO_STREAM_HOLD_MAX_US, t0 = 5000000;
    CHECK(!photo_stream_hold(false, t0 + 1, t0), "no stream: never hold");
    CHECK(photo_stream_hold(true, t0 + 1, t0), "fresh photo during a stream: hold");
    CHECK(photo_stream_hold(true, t0 + M - 1, t0), "just under the cap: hold");
    CHECK(!photo_stream_hold(true, t0 + M, t0), "at the cap: publish");
    CHECK(!photo_stream_hold(true, t0 + 8LL * 3600 * 1000000, t0), "the overnight case: publish");
    CHECK(!photo_stream_hold(true, t0, -1), "nothing queued: no hold");
    CHECK(M >= 3000000 && M <= 30000000, "cap %lld us outside 3..30 s", (long long)M);

    char *src = slurp(FW_MAIN_DIR "/photo_queue.c");
    CHECK(src, "read photo_queue.c");
    if (src) {
        const char *d = strstr(src, "static void drain_task(");
        CHECK(d && strstr(d, "photo_stream_hold("), "drain_task does not use photo_stream_hold()");
        CHECK(!strstr(src, "if (http_server_mjpg_is_active()) break;"),
              "an uncapped stream hold is back in photo_queue.c");
        free(src);
    }
    if (fails) {
        printf("test_photo_hold: %d FAILED\n", fails);
        return 1;
    }
    printf("test_photo_hold: OK\n");
    return 0;
}
