/* selftest_core.h — "did diag/selftest change?" without the volatile fields
 * (#179). The selftest now runs every 60 s; it is published when this hash
 * changes (a module came or went), and at least every 5 min as before (cbprom
 * scrapes heap / queue counters from it). Header-only:
 * tests/native/test_selftest_core.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Keys whose values move on their own (heap, queues, SD usage, counters). */
static inline bool st_volatile_key(const char *k, size_t n) {
    static const char *const V[] = {
        "int_free", "dma_free", "dma_largest", "photo_queue_depth", "photo_queue_dropped",
        "photo_queue_drained", "cam_request_drops", "photo_publish_errors", "sd_free_pct",
        "sd_used_mb", "sd_total_mb", "sd_pruned_files", "sd_pruned_mb", "sd_root_files",
    };
    for (size_t i = 0; i < sizeof(V) / sizeof(V[0]); i++)
        if (strlen(V[i]) == n && memcmp(V[i], k, n) == 0) return true;
    return false;
}

/* FNV-1a over a flat JSON object, skipping the volatile "key":value pairs.
 * Strings are walked properly ("ble":"scanning,no-uc96" has a comma). */
static inline uint32_t st_stable_hash(const char *js) {
    uint32_t h = 2166136261u;
    const char *p = js;
    while (*p) {
        if (*p == '"' && (p == js || p[-1] == '{' || p[-1] == ',')) {
            const char *k = p + 1, *e = strchr(k, '"');
            if (e && e[1] == ':' && st_volatile_key(k, (size_t)(e - k))) {
                /* skip the value: up to the next ',' or '}' outside a string */
                const char *q = e + 2;
                bool in_str = false;
                while (*q && (in_str || (*q != ',' && *q != '}'))) {
                    if (*q == '"' && q[-1] != '\\') in_str = !in_str;
                    q++;
                }
                if (*q == ',') q++;
                p = q;
                continue;
            }
        }
        h = (h ^ (uint8_t)*p++) * 16777619u;
    }
    return h;
}

/* ── Expected set + verdict (#192) ────────────────────────────────────────
 * A check is OK, FAIL (expected on this board but not there) or NA (absent
 * by design — the board doesn't carry it, or a knob turned it off). NA is
 * published as JSON null and left out of the "%d/N" count, so a rev4 board
 * is no longer "degraded" for missing the classic SHT41, and a board without
 * a reed contact isn't "1 of 15 missing". A real failure of an expected part
 * still degrades. */
typedef enum { ST_NA = 0, ST_OK, ST_FAIL } st_state_t;

typedef struct {
    bool onboard_climate;   /* rev4 / garden: sht40_in on the PCB is expected */
    bool sd_enabled;        /* sd_enabled knob */
    bool pir_expected;      /* pir_enabled and at least one PIR channel mapped */
    bool reed_expected;     /* reed_enabled and at least one reed channel mapped */
} st_ctx_t;

/* Is `key` a part this board is supposed to have? Unknown keys are optional. */
static inline bool st_expected(const char *key, const st_ctx_t *c) {
    static const char *const ALWAYS[] = {"camera", "mic", "audio_task", "cam_worker", "wifi", "mqtt"};
    for (size_t i = 0; i < sizeof(ALWAYS) / sizeof(ALWAYS[0]); i++)
        if (strcmp(key, ALWAYS[i]) == 0) return true;
    /* The classic SHT41 is hand-wired and optional: the garage camera
     * (cb-ex03) has none and read "degraded" for it after v0.19.15. A
     * fitted one shows true; the bench's is held to its HIL manifest. */
    if (strcmp(key, "sht40_in") == 0) return c->onboard_climate;
    if (strcmp(key, "sd") == 0) return c->sd_enabled;
    if (strcmp(key, "pir") == 0) return c->pir_expected;
    if (strcmp(key, "reed") == 0) return c->reed_expected;
    return false;  /* sht41, battery, sht41_ext, bmp388, ina226, uart_servo, spl07, charger */
}

static inline st_state_t st_state(bool ok, bool expected) {
    return ok ? ST_OK : expected ? ST_FAIL : ST_NA;
}

/* Count the non-NA states; true = nothing FAILed (the "ok" verdict). */
static inline bool st_verdict(const st_state_t *s, int n, int *n_ok, int *n_counted) {
    int ok = 0, counted = 0;
    bool all = true;
    for (int i = 0; i < n; i++) {
        if (s[i] == ST_NA) continue;
        counted++;
        if (s[i] == ST_OK) ok++;
        else all = false;
    }
    if (n_ok) *n_ok = ok;
    if (n_counted) *n_counted = counted;
    return all;
}

static inline const char *st_json(st_state_t s) {
    return s == ST_OK ? "true" : s == ST_FAIL ? "false" : "null";
}
