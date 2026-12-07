/* Boot journal ring + JSON (boot_journal_core.c). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "boot_journal_core.h"

static const char *rn(uint8_t r) {
    static const char *n[] = {"unknown", "poweron", "external", "esp_restart", "panic",
                              "int_wdt", "task_wdt", "other_wdt", "deepsleep_wake",
                              "brownout"};
    return r < 10 ? n[r] : "?";
}

static int fails;
#define CHECK(c)                                                   \
    do {                                                           \
        if (!(c)) {                                                \
            fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); \
            fails++;                                               \
        }                                                          \
    } while (0)

int main(void) {
    /* #180: power-on reset loop — #2's real journal of 2026-11-07 */
    {
        static bj_ring_t pr;
        bj_sanitize(&pr, 0);
        const struct { uint8_t rst; uint32_t up; uint8_t st; } B[] = {
            {1, 21, BJ_ST_WIFI | BJ_ST_IP | BJ_ST_MQTT}, {1, 1, BJ_ST_WIFI}, {9, 10, BJ_ST_WIFI | BJ_ST_IP},
            {1, 30, BJ_ST_WIFI | BJ_ST_IP | BJ_ST_MQTT}, {1, 22, BJ_ST_WIFI | BJ_ST_IP | BJ_ST_MQTT},
            {1, 60, BJ_ST_WIFI | BJ_ST_IP | BJ_ST_MQTT}, {1, 10, BJ_ST_WIFI | BJ_ST_IP}, {1, 1, BJ_ST_WIFI},
        };
        for (size_t k = 0; k < sizeof(B) / sizeof(B[0]); k++) {
            bj_rec_t *x = bj_push(&pr, B[k].rst);
            x->up_s = B[k].up;
            x->stages = B[k].st;
        }
        (void)bj_push(&pr, 1);                 /* this boot: power-on again */
        assert(bj_power_loop(&pr));
        /* the boot before reached UP (185 s, seq 21): no loop */
        bj_rec_t *x = bj_push(&pr, 1);
        x->up_s = 185;
        x->stages = BJ_ST_WIFI | BJ_ST_IP | BJ_ST_MQTT | BJ_ST_UP;
        (void)bj_push(&pr, 1);
        assert(!bj_power_loop(&pr));
        /* crashes are safe mode's job */
        static bj_ring_t cr;
        bj_sanitize(&cr, 0);
        for (int k = 0; k < 5; k++) { bj_rec_t *y = bj_push(&cr, 4); y->up_s = 2; }
        assert(!bj_power_loop(&cr));
        /* too few boots to tell */
        static bj_ring_t fr;
        bj_sanitize(&fr, 0);
        for (int k = 0; k < 3; k++) (void)bj_push(&fr, 1);
        assert(!bj_power_loop(&fr));
        /* review: a brownout inside the window still counts */
        static bj_ring_t br;
        bj_sanitize(&br, 0);
        { bj_rec_t *y = bj_push(&br, 1); y->up_s = 10; }
        { bj_rec_t *y = bj_push(&br, 9); y->up_s = 5; }
        { bj_rec_t *y = bj_push(&br, 1); y->up_s = 30; }
        (void)bj_push(&br, 9);
        assert(bj_power_loop(&br));
        /* review: the 89 / 90 s boundary */
        static bj_ring_t ur;
        bj_sanitize(&ur, 0);
        for (int k = 0; k < 3; k++) { bj_rec_t *y = bj_push(&ur, 1); y->up_s = 89; }
        (void)bj_push(&ur, 1);
        assert(bj_power_loop(&ur));
        ur.rec[(ur.head + BJ_N - 1) % BJ_N].up_s = 90;
        assert(!bj_power_loop(&ur));
        /* review: across the ring wrap (more than BJ_N boots pushed) */
        static bj_ring_t wr2;
        bj_sanitize(&wr2, 0);
        for (int k = 0; k < BJ_N + 5; k++) {
            bj_rec_t *y = bj_push(&wr2, k < BJ_N ? 3 : 1);   /* old soft restarts, then a loop */
            y->up_s = k < BJ_N ? 500 : 7;
        }
        assert(wr2.count == BJ_N && bj_power_loop(&wr2));
        /* this boot started otherwise (cmd/reboot after a loop): no loop */
        static bj_ring_t sr;
        bj_sanitize(&sr, 0);
        for (int k = 0; k < 4; k++) { bj_rec_t *y = bj_push(&sr, 1); y->up_s = 5; }
        (void)bj_push(&sr, 3);
        assert(!bj_power_loop(&sr));
    }

    /* #178: the boot that ran a factory reset carries "wiped":"<source>" */
    {
        static bj_ring_t wr;
        bj_sanitize(&wr, 0);
        bj_rec_t *a = bj_push(&wr, 1);
        a->stages = BJ_ST_WIFI | BJ_ST_MQTT;
        a->wiped = BJ_WIPE_KEY;
        (void)bj_push(&wr, 3);
        char js[1024];
        int jn = bj_to_json(&wr, rn, js, sizeof(js));
        assert(jn > 0);
        assert(strstr(js, "\"wiped\":\"key\"}"));
        assert(strstr(js, "\"end\":null}"));   /* the running boot: no wiped field */
        assert(!strcmp(bj_wipe_name(BJ_WIPE_CMD), "cmd") && !strcmp(bj_wipe_name(BJ_WIPE_WEB), "web"));
        assert(!strcmp(bj_wipe_name(BJ_WIPE_BOOT), "boot") && !strcmp(bj_wipe_name(9), "?"));
    }

    /* 945bac3: no wall clock before this boot's SNTP sync, even when time()
     * already reads a plausible (stale, carried over esp_restart) value. */
    assert(bj_epoch(false, 1794059676) == 0);
    assert(bj_epoch(true, 1794059676) == 1794059676u);
    assert(bj_epoch(true, 1000) == 0);   /* synced flag but no real clock */

    bj_ring_t r;
    char buf[4096];

    /* Garbage / wrong-size blob → empty ring. */
    memset(&r, 0xAB, sizeof(r));
    bj_sanitize(&r, sizeof(r));
    CHECK(r.count == 0 && r.version == BJ_VERSION && bj_newest(&r) == NULL);
    r.count = 3;
    bj_sanitize(&r, sizeof(r) - 1);
    CHECK(r.count == 0);
    CHECK(bj_to_json(&r, rn, buf, sizeof(buf)) > 0 && strcmp(buf, "{\"boots\":[]}") == 0);

    /* First boot: seq 1, running → end null. */
    bj_rec_t *n = bj_push(&r, 1);
    CHECK(n->seq == 1 && r.count == 1 && r.head == 0);
    n->stages = BJ_ST_WIFI | BJ_ST_IP;
    n->up_s = 30;
    bj_sanitize(&r, sizeof(r)); /* a valid ring survives */
    CHECK(r.count == 1);

    /* Power loss: no RTC → second boot, first ends "brownout". */
    n = bj_push(&r, 9);
    CHECK(n->seq == 2);
    bj_to_json(&r, rn, buf, sizeof(buf));
    CHECK(strstr(buf, "{\"seq\":1,\"start\":\"poweron\",\"up_s\":30,\"exact\":false,\"t\":0,"
                      "\"stages\":\"wifi,ip\",\"end\":\"brownout\"}") != NULL);
    CHECK(strstr(buf, "{\"seq\":2,\"start\":\"brownout\",\"up_s\":0,\"exact\":false,\"t\":0,"
                      "\"stages\":\"\",\"end\":null}") != NULL);

    /* Soft reset: the RTC copy of the same boot is folded in (exact, stages). */
    n->up_s = 60; /* last NVS heartbeat */
    bj_rtc_t rtc = {.seq = 2, .up_s = 437, .t = 1762500000, .stages = BJ_ST_MQTT};
    bj_merge_rtc(&r, &rtc);
    CHECK(n->up_s == 437 && (n->flags & BJ_F_EXACT) && n->t == 1762500000 &&
          n->stages == BJ_ST_MQTT);
    /* An RTC copy of another boot is ignored. */
    rtc.seq = 1;
    rtc.up_s = 9999;
    bj_merge_rtc(&r, &rtc);
    CHECK(n->up_s == 437);

    /* Wrap: 40 boots keep the newest BJ_N, oldest first, seq continuous. */
    for (int i = 0; i < 40; i++)
        bj_push(&r, (uint8_t)(i % 2 ? 4 : 3));
    CHECK(r.count == BJ_N && bj_newest(&r)->seq == 42);
    int len = bj_to_json(&r, rn, buf, sizeof(buf));
    CHECK(len > 0 && (size_t)len == strlen(buf));
    char first[32];
    snprintf(first, sizeof(first), "{\"seq\":%d,", 42 - BJ_N + 1);
    CHECK(strstr(buf, first) == buf + strlen("{\"boots\":["));
    CHECK(strstr(buf, "\"seq\":42,") != NULL && strstr(buf, "\"seq\":26,") == NULL);
    CHECK(strstr(buf, "null}]}") != NULL);

    /* Full ring fits the firmware's 3 KB buffer even at max field widths. */
    for (int i = 0; i < BJ_N; i++) {
        r.rec[i].up_s = 4294967295u;
        r.rec[i].t = 4294967295u;
        r.rec[i].seq = 4294967295u;
        r.rec[i].stages = 0x1F;
        r.rec[i].flags = BJ_F_EXACT;
        r.rec[i].reset = 8; /* longest name */
    }
    len = bj_to_json(&r, rn, buf, 3072);
    CHECK(len > 0 && len < 3072);
    CHECK(strstr(buf, "\"stages\":\"wifi,ip,mqtt,ap,up\"") != NULL);
    /* Too small → -1, never a truncated document. */
    CHECK(bj_to_json(&r, rn, buf, 100) == -1);

    if (fails) {
        fprintf(stderr, "test_boot_journal: %d FAILED\n", fails);
        return 1;
    }
    printf("test_boot_journal: OK (full ring %d B)\n", len);
    return 0;
}
