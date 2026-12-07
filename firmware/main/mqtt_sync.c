/* On-connect sync policy (#116) — see mqtt_sync.h. */
#include "mqtt_sync.h"
#include <string.h>

int ms_on_connect(ms_state_t *s) {
    s->marker_seen = false;
    s->busy = false;
    /* Nothing to verify before the first full sync: go right away. */
    return (s->synced && !s->dirty) ? MS_MARKER_WAIT_MS : 0;
}

ms_act_t ms_check(ms_state_t *s) {
    if (s->busy) return MS_SKIP;
    if (s->synced && !s->dirty && s->marker_seen) return MS_SKIP;
    s->busy = true;
    return MS_FULL;
}

void ms_on_marker(ms_state_t *s, const char *payload, size_t len, const char *nonce) {
    size_t n = strlen(nonce);
    if (n > 0 && len == n && memcmp(payload, nonce, n) == 0) s->marker_seen = true;
}

bool ms_on_ha_status(ms_state_t *s, const char *payload, size_t len, bool retained) {
    /* A retained "online" is replayed on every subscribe — not a restart. */
    if (retained || len != 6 || memcmp(payload, "online", 6) != 0) return false;
    s->dirty = true;
    return !s->busy;
}

void ms_on_full_done(ms_state_t *s, bool connected) {
    s->busy = false;
    if (connected) {
        s->synced = true;
        s->dirty = false;
    }
}

void ms_on_disconnect(ms_state_t *s) {
    /* A sync cut short leaves the broker with a partial set: redo it. */
    if (s->busy) s->synced = false;
    s->busy = false;
    s->marker_seen = false;
}
