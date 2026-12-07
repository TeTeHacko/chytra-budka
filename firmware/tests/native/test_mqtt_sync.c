/* mqtt_sync (#116): the bulky retained discovery/meta set is sent once per
 * boot and again only when the broker or HA lost it, or a send was cut. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mqtt_sync.h"

static int n_checks;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); assert(0); } n_checks++; } while (0)

static const char *NONCE = "0a1b2c3d";

static void full_sync(ms_state_t *s) {
    CHECK(ms_check(s) == MS_FULL);
    CHECK(s->busy);
    ms_on_full_done(s, true);
}

int main(void) {
    ms_state_t s = {0};

    /* first connect of the boot: no wait, full sync */
    CHECK(ms_on_connect(&s) == 0);
    full_sync(&s);
    CHECK(s.synced && !s.dirty && !s.busy);

    /* reconnect, broker still has our marker: skip */
    ms_on_disconnect(&s);
    CHECK(ms_on_connect(&s) == MS_MARKER_WAIT_MS);
    ms_on_marker(&s, NONCE, strlen(NONCE), NONCE);
    CHECK(ms_check(&s) == MS_SKIP);
    CHECK(!s.busy);

    /* reconnect, marker missing (broker restart dropped retained): full */
    ms_on_disconnect(&s);
    CHECK(ms_on_connect(&s) == MS_MARKER_WAIT_MS);
    full_sync(&s);

    /* a marker from an older boot (other nonce) does not count */
    ms_on_disconnect(&s);
    ms_on_connect(&s);
    ms_on_marker(&s, "ffffffff", 8, NONCE);
    CHECK(!s.marker_seen);
    full_sync(&s);
    /* nor a prefix of ours, nor an empty payload */
    ms_on_disconnect(&s);
    ms_on_connect(&s);
    ms_on_marker(&s, NONCE, 4, NONCE);
    ms_on_marker(&s, "", 0, NONCE);
    CHECK(!s.marker_seen);
    full_sync(&s);

    /* drop in the middle of a full sync: the next connect resends at once */
    ms_on_disconnect(&s);
    ms_on_connect(&s);
    CHECK(ms_check(&s) == MS_FULL);
    ms_on_disconnect(&s);
    CHECK(!s.synced && !s.busy);
    CHECK(ms_on_connect(&s) == 0);
    full_sync(&s);

    /* sync finished but the session was already gone: not synced */
    ms_on_disconnect(&s);
    ms_on_connect(&s);
    ms_on_marker(&s, NONCE, strlen(NONCE), NONCE);
    s.dirty = true;                    /* e.g. discovery dropped while offline */
    CHECK(ms_check(&s) == MS_FULL);
    ms_on_full_done(&s, false);
    CHECK(s.dirty && !s.busy);
    ms_on_disconnect(&s);
    CHECK(ms_on_connect(&s) == 0);     /* dirty → no marker wait */
    ms_on_marker(&s, NONCE, strlen(NONCE), NONCE);
    full_sync(&s);                     /* dirty beats a present marker */
    CHECK(!s.dirty);

    /* HA birth: live "online" → full sync now; retained replay / offline ignored */
    CHECK(!ms_on_ha_status(&s, "online", 6, true));
    CHECK(!s.dirty);
    CHECK(!ms_on_ha_status(&s, "offline", 7, false));
    CHECK(!ms_on_ha_status(&s, "onlinex", 7, false));
    CHECK(!s.dirty);
    CHECK(ms_on_ha_status(&s, "online", 6, false));
    CHECK(s.dirty);
    full_sync(&s);
    /* birth during a running sync: no second one now, but dirty stays */
    ms_on_disconnect(&s);
    ms_on_connect(&s);                 /* marker not back yet → full */
    CHECK(ms_check(&s) == MS_FULL);
    CHECK(!ms_on_ha_status(&s, "online", 6, false));
    CHECK(s.dirty);
    /* ...and a second check while busy does not start another */
    CHECK(ms_check(&s) == MS_SKIP);

    printf("test_mqtt_sync: %d checks passed\n", n_checks);
    return 0;
}
