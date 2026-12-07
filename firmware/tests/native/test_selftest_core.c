/* selftest_core.h — publish diag/selftest when a module changes, not when
 * the heap moves (#179). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "selftest_core.h"

/* #192: the field's rev4 snapshot (2026-11-08) and the rev3 bench. */
typedef struct { const char *key; bool ok; } row_t;

static void verdict(const row_t *r, int n, const st_ctx_t *c, bool *all, int *ok, int *cnt,
                    st_state_t *out) {
    for (int i = 0; i < n; i++) out[i] = st_state(r[i].ok, st_expected(r[i].key, c));
    *all = st_verdict(out, n, ok, cnt);
}

static void test_expected_set(void) {
    /* cb-ex02, rev4, v0.19.12: was "degraded (10/15)" */
    const row_t rev4[] = {
        {"battery", false}, {"sht41", false}, {"sht41_ext", false}, {"bmp388", false},
        {"ina226", false},  {"sd", true},     {"camera", true},     {"pir", true},
        {"reed", false},    {"mic", true},    {"audio_task", true}, {"cam_worker", true},
        {"wifi", true},     {"mqtt", true},   {"uart_servo", false},
        {"sht40_in", true}, {"spl07", true},  {"charger", true},
    };
    const int n4 = (int)(sizeof(rev4) / sizeof(rev4[0]));
    st_state_t s[32];
    bool all;
    int ok, cnt;
    const st_ctx_t c4 = {.onboard_climate = true, .sd_enabled = true, .pir_expected = true};
    verdict(rev4, n4, &c4, &all, &ok, &cnt, s);
    assert(all && ok == 11 && cnt == 11);          /* "ok (11/11)" */
    assert(s[1] == ST_NA && strcmp(st_json(s[1]), "null") == 0);   /* sht41: n/a on rev4 */
    assert(s[0] == ST_NA && s[14] == ST_NA);       /* battery, uart_servo */

    /* the same board with its on-board climate sensor dead: degraded */
    row_t bad[32];
    memcpy(bad, rev4, sizeof(rev4));
    bad[15].ok = false;
    verdict(bad, n4, &c4, &all, &ok, &cnt, s);
    assert(!all && ok == 10 && cnt == 11 && s[15] == ST_FAIL);

    /* rev3 bench: everything it has counts; a dead camera still degrades */
    const row_t rev3[] = {
        {"battery", true}, {"sht41", true},  {"sht41_ext", false}, {"bmp388", true},
        {"ina226", false}, {"sd", true},     {"camera", true},     {"pir", true},
        {"reed", false},   {"mic", true},    {"audio_task", true}, {"cam_worker", true},
        {"wifi", true},    {"mqtt", true},   {"uart_servo", false},
    };
    const int n3 = (int)(sizeof(rev3) / sizeof(rev3[0]));
    const st_ctx_t c3 = {.onboard_climate = false, .sd_enabled = true, .pir_expected = true};
    verdict(rev3, n3, &c3, &all, &ok, &cnt, s);
    assert(all && ok == 11 && cnt == 11);          /* optional present parts count */
    memcpy(bad, rev3, sizeof(rev3));
    bad[6].ok = false;
    verdict(bad, n3, &c3, &all, &ok, &cnt, s);
    assert(!all && s[6] == ST_FAIL);

    /* cb-ex03 after v0.19.15: classic camera-only, no SHT41, no SD card,
     * no PIR — "degraded (6/9)". The SHT41 is optional on a classic board;
     * sd/pir were knobs left ON (config, fixed per board). */
    const row_t garage[] = {
        {"battery", false}, {"sht41", false}, {"sht41_ext", false}, {"bmp388", false},
        {"ina226", false},  {"sd", false},    {"camera", true},     {"pir", false},
        {"reed", false},    {"mic", true},    {"audio_task", true}, {"cam_worker", true},
        {"wifi", true},     {"mqtt", true},   {"uart_servo", false},
    };
    const int ng = (int)(sizeof(garage) / sizeof(garage[0]));
    const st_ctx_t cg_knobs_on = {.sd_enabled = true, .pir_expected = true};
    verdict(garage, ng, &cg_knobs_on, &all, &ok, &cnt, s);
    assert(!all && ok == 6 && cnt == 8 && s[1] == ST_NA);  /* sd + pir still count */
    const st_ctx_t cg_knobs_off = {0};
    verdict(garage, ng, &cg_knobs_off, &all, &ok, &cnt, s);
    assert(all && ok == 6 && cnt == 6);

    /* knobs: SD off, no PIR mapped, a mapped reed that isn't armed */
    const st_ctx_t ck = {.sd_enabled = false, .pir_expected = false, .reed_expected = true};
    assert(st_state(false, st_expected("sd", &ck)) == ST_NA);
    assert(st_state(false, st_expected("pir", &ck)) == ST_NA);
    assert(st_state(false, st_expected("reed", &ck)) == ST_FAIL);
    /* the always-expected core can never be n/a */
    const st_ctx_t none = {0};
    assert(st_state(false, st_expected("camera", &none)) == ST_FAIL);
    assert(st_state(false, st_expected("mqtt", &none)) == ST_FAIL);
    assert(st_state(false, st_expected("unknown_thing", &none)) == ST_NA);
    /* empty table: ok (0/0) */
    assert(st_verdict(s, 0, &ok, &cnt) && ok == 0 && cnt == 0);
}

int main(void) {
    const char *a = "{\"summary\":\"degraded (6/15)\",\"camera\":true,\"charger\":false,"
                    "\"ble\":\"scanning,no-uc96\",\"int_free\":59207,\"dma_free\":51475,"
                    "\"dma_largest\":31744,\"photo_queue_depth\":0,\"mic_stalled\":false}";
    /* only volatile fields differ: same hash */
    const char *b = "{\"summary\":\"degraded (6/15)\",\"camera\":true,\"charger\":false,"
                    "\"ble\":\"scanning,no-uc96\",\"int_free\":58000,\"dma_free\":50000,"
                    "\"dma_largest\":30000,\"photo_queue_depth\":3,\"mic_stalled\":false}";
    assert(st_stable_hash(a) == st_stable_hash(b));
    /* a module came back (the #2 charger case): different hash */
    const char *c = "{\"summary\":\"degraded (6/15)\",\"camera\":true,\"charger\":true,"
                    "\"ble\":\"scanning,no-uc96\",\"int_free\":59207,\"dma_free\":51475,"
                    "\"dma_largest\":31744,\"photo_queue_depth\":0,\"mic_stalled\":false}";
    assert(st_stable_hash(a) != st_stable_hash(c));
    /* a comma inside a string value doesn't derail the skipping */
    const char *d = "{\"ble\":\"scanning,no-uc96\",\"int_free\":1,\"camera\":true}";
    const char *e = "{\"ble\":\"scanning,no-uc96\",\"int_free\":2,\"camera\":true}";
    const char *f = "{\"ble\":\"scanning,no-uc96\",\"int_free\":2,\"camera\":false}";
    assert(st_stable_hash(d) == st_stable_hash(e));
    assert(st_stable_hash(e) != st_stable_hash(f));
    /* volatile key last, before the closing brace */
    assert(st_stable_hash("{\"camera\":true,\"sd_used_mb\":10}") ==
           st_stable_hash("{\"camera\":true,\"sd_used_mb\":99}"));
    /* key names are matched whole */
    assert(st_volatile_key("int_free", 8) && !st_volatile_key("int_fre", 7));
    test_expected_set();
    printf("test_selftest_core: OK\n");
    return 0;
}
