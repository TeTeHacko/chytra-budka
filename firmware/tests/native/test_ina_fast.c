/* ina_fast_core.h — window accumulation + diag/ina_fast JSON (#235). */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ina_fast_core.h"

/* Pulls the number after "key": out of a flat JSON object. */
static double num(const char *js, const char *key) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(js, pat);
    assert(p);
    return strtod(p + strlen(pat), NULL);
}

static const char *str_after(const char *js, const char *key) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(js, pat);
    assert(p);
    return p + strlen(pat);
}

int main(void) {
    char buf[INAF_JSON_MAX];
    inaf_win_t w;

    /* Sub-0.1 mA: 7.0125 mA on 10 mOhm = 28.05 LSB → 95 % of samples at 28,
     * 5 % at 29 (dither). The old %.4f A gave 0.0070; iavg_ma must show 7.0125
     * rounded to 3 decimals. */
    inaf_reset(&w);
    for (int i = 0; i < 1000; i++) inaf_add(&w, i % 20 == 0 ? 29 : 28, 4000);
    int len = inaf_format(buf, sizeof(buf), &w, 1000, 10, 42);
    assert(len > 0 && len < (int)sizeof(buf));
    puts(buf);
    assert(strncmp(str_after(buf, "iavg_ma"), "7.013,", 6) == 0 ||
           strncmp(str_after(buf, "iavg_ma"), "7.012,", 6) == 0);
    assert(num(buf, "isum_raw") == 28050);
    assert(num(buf, "vsum_raw") == 4000000);
    assert(num(buf, "n") == 1000);
    assert(num(buf, "shunt_mohm") == 10);
    assert(num(buf, "left_s") == 42);   /* #236: every window says when it ends */
    assert(buf[len - 1] == '}');
    assert(strncmp(str_after(buf, "imin"), "0.0070,", 7) == 0);
    assert(fabs(num(buf, "imax") - 0.00725) < 0.00006);
    assert(strncmp(str_after(buf, "vavg"), "5.0000,", 7) == 0);
    /* iavg kept for compatibility, still in A */
    assert(strncmp(str_after(buf, "iavg"), "0.0070,", 7) == 0);

    /* Pooling is exact: isum_raw * 2.5 / (n * mohm) reproduces iavg_ma. */
    assert(fabs(inaf_raw_to_ma(num(buf, "isum_raw"), 10) / num(buf, "n") - 7.0125) < 1e-12);

    /* Negative current (reverse flow): signed sum, negative min/max/avg. */
    inaf_reset(&w);
    inaf_add(&w, (uint16_t)-4, 3000);
    inaf_add(&w, (uint16_t)-2, 3000);
    len = inaf_format(buf, sizeof(buf), &w, 5, 10, 0);
    assert(len > 0 && len < (int)sizeof(buf));
    puts(buf);
    assert(num(buf, "isum_raw") == -6);
    assert(strncmp(str_after(buf, "iavg_ma"), "-0.750,", 7) == 0);
    assert(strncmp(str_after(buf, "imin"), "-0.0010,", 8) == 0);
    assert(strncmp(str_after(buf, "imax"), "-0.0005,", 8) == 0);

    /* Shunt value is honoured, and a bogus one falls back to 10 mOhm. */
    inaf_reset(&w);
    inaf_add(&w, 100, 0);
    inaf_format(buf, sizeof(buf), &w, 0, 100, 1);
    assert(num(buf, "iavg_ma") == 2.5 && num(buf, "shunt_mohm") == 100);
    inaf_format(buf, sizeof(buf), &w, 0, 0, 1);
    assert(num(buf, "iavg_ma") == 25.0 && num(buf, "shunt_mohm") == 10);

    /* n == 0 (every read failed): no averages, no division by zero. */
    inaf_reset(&w);
    w.err = 7;
    len = inaf_format(buf, sizeof(buf), &w, 1234, 10, 3);
    puts(buf);
    assert(strcmp(buf, "{\"t\":1234,\"n\":0,\"err\":7,\"shunt_mohm\":10,\"left_s\":3,\"mode\":\"fast\",\"dt_ms\":0,\"cfg_fix\":0}") == 0);

    /* Worst case of every field fits INAF_JSON_MAX without truncation. */
    inaf_reset(&w);
    w.n = INT32_MAX;
    w.err = INT32_MIN;
    w.isum_raw = INT64_MIN;
    w.vsum_raw = UINT64_MAX;
    w.imin_raw = INT16_MIN;
    w.imax_raw = INT16_MIN;
    w.vmin_raw = w.vmax_raw = UINT16_MAX;
    w.dt_ms = INT32_MIN;
    w.cfg_fix = INT32_MIN;
    w.mode = INAF_MODE_FAST;   /* "fast" is the longer name */
    len = inaf_format(buf, sizeof(buf), &w, INT32_MIN, 1, INT32_MIN);
    puts(buf);
    printf("worst case: %d of %d bytes\n", len, INAF_JSON_MAX);
    assert(len > 0 && len < INAF_JSON_MAX);
    assert(buf[len - 1] == '}');
    /* ... and with n == 1 the averages are as wide as the sums. */
    w.n = 1;
    w.isum_raw = INT64_MIN;
    len = inaf_format(buf, sizeof(buf), &w, INT32_MIN, 1, INT32_MIN);
    puts(buf);
    printf("worst case n=1: %d of %d bytes\n", len, INAF_JSON_MAX);
    assert(len > 0 && len < INAF_JSON_MAX);
    assert(buf[len - 1] == '}');

    /* A realistic 10 s window can't overflow the sums (int64 / uint64). */
    inaf_reset(&w);
    for (int i = 0; i < 20000; i++) inaf_add(&w, 0x8000, 0xFFFF);
    assert(w.isum_raw == -32768LL * 20000 && w.vsum_raw == 65535ULL * 20000);
    assert(w.imin_raw == INT16_MIN && w.vmax_raw == 0xFFFF);

    /* ---- #236: cmd/ina_fast parsing ---- */
    int sec, win, mode;
    assert(inaf_parse("120,50", &sec, &win, &mode) == INAF_CMD_START && sec == 120 && win == 50);
    assert(inaf_parse("300", &sec, &win, &mode) == INAF_CMD_START && sec == 300 && win == 100);
    assert(inaf_parse("", &sec, &win, &mode) == INAF_CMD_START && sec == 60 && win == 100);
    assert(inaf_parse("abc", &sec, &win, &mode) == INAF_CMD_START && sec == 60 && win == 100);
    /* "0" was clamped to a 1 s capture before #236; now it stops */
    assert(inaf_parse("0", &sec, &win, &mode) == INAF_CMD_STOP);
    assert(inaf_parse("0,100", &sec, &win, &mode) == INAF_CMD_STOP);
    assert(inaf_parse("-5", &sec, &win, &mode) == INAF_CMD_STOP);
    assert(inaf_parse("stop", &sec, &win, &mode) == INAF_CMD_STOP);
    assert(inaf_parse("  STOP\n", &sec, &win, &mode) == INAF_CMD_STOP);
    assert(inaf_parse("st", &sec, &win, &mode) == INAF_CMD_START);   /* no read past the end */
    /* clamps */
    assert(inaf_parse("99999,1", &sec, &win, &mode) == INAF_CMD_START && sec == 3600 && win == 20);
    assert(inaf_parse("1,999999", &sec, &win, &mode) == INAF_CMD_START && sec == 1 && win == 10000);
    assert(inaf_parse(" 30 ", &sec, &win, &mode) == INAF_CMD_START && sec == 30);

    /* ---- #236: left_s ---- */
    assert(inaf_left_s(0, 600000000) == 600);
    assert(inaf_left_s(1, 600000000) == 600);           /* rounds up */
    assert(inaf_left_s(599000001, 600000000) == 1);
    assert(inaf_left_s(600000000, 600000000) == 0);
    assert(inaf_left_s(700000000, 600000000) == 0);     /* never negative */

    /* ---- #236: replace / stop / finish ---- */
    const int64_t S = 1000000;
    inaf_ctl_t c = {0};
    assert(!inaf_ctl_stop(&c, 0));                      /* stop with nothing running */
    assert(inaf_ctl_start(&c, 10 * S, 600, 100, INAF_MODE_FAST));       /* first start spawns the task */
    assert(c.running && c.deadline_us == 610 * S && c.window_ms == 100);
    uint32_t g = c.gen;
    /* the 4. 12. case: a start while running is no longer dropped -- it
     * replaces the deadline and window, no second task */
    assert(!inaf_ctl_start(&c, 20 * S, 30, 50, INAF_MODE_FAST));
    assert(c.running && c.deadline_us == 50 * S && c.window_ms == 50 && c.gen != g);
    assert(inaf_left_s(20 * S, c.deadline_us) == 30);
    /* replace can also extend */
    assert(!inaf_ctl_start(&c, 40 * S, 3600, 100, INAF_MODE_FAST));
    assert(c.deadline_us == 3640 * S);
    /* the task doesn't finish before the deadline */
    assert(!inaf_ctl_finish(&c, 100 * S) && c.running);
    /* stop ends it at once */
    g = c.gen;
    assert(inaf_ctl_stop(&c, 100 * S) && c.gen != g);
    assert(inaf_left_s(100 * S, c.deadline_us) == 0);
    assert(inaf_ctl_finish(&c, 100 * S) && !c.running);
    /* race: the deadline passed, the task restores the config, a start lands
     * before it takes the lock -> finish says "capture again" */
    assert(inaf_ctl_start(&c, 200 * S, 10, 100, INAF_MODE_FAST));
    assert(!inaf_ctl_start(&c, 211 * S, 60, 100, INAF_MODE_FAST));     /* after the old deadline */
    assert(!inaf_ctl_finish(&c, 211 * S) && c.running);
    assert(inaf_ctl_finish(&c, 271 * S) && !c.running);
    /* ... and a start after the task finished spawns a new one */
    assert(inaf_ctl_start(&c, 300 * S, 5, 100, INAF_MODE_FAST));

    /* ---- #237: int mode, dt_ms, cfg_fix ---- */
    assert(inaf_parse("600,1000,int", &sec, &win, &mode) == INAF_CMD_START);
    assert(sec == 600 && win == 1000 && mode == INAF_MODE_INT);
    assert(inaf_parse("600,1000,INT", &sec, &win, &mode) == INAF_CMD_START && mode == INAF_MODE_INT);
    assert(inaf_parse("600,1000,int\n", &sec, &win, &mode) == INAF_CMD_START && mode == INAF_MODE_INT);
    assert(inaf_parse("600,1000,fast", &sec, &win, &mode) == INAF_CMD_START && mode == INAF_MODE_FAST);
    assert(inaf_parse("600,1000,integral", &sec, &win, &mode) == INAF_CMD_START &&
           mode == INAF_MODE_FAST);                      /* unknown word -> fast */
    assert(inaf_parse("600,1000", &sec, &win, &mode) == INAF_CMD_START && mode == INAF_MODE_FAST);
    assert(inaf_parse("0,1000,int", &sec, &win, &mode) == INAF_CMD_STOP);
    /* the CONFIG words: bit 14 set, MODE 7 (continuous shunt + bus) */
    assert(inaf_mode_cfg(INAF_MODE_FAST) == 0x4007);
    assert(inaf_mode_cfg(INAF_MODE_INT) == 0x423F);
    assert(((INAF_CFG_INT >> 9) & 7) == 1);   /* AVG 4 */
    assert(((INAF_CFG_INT >> 6) & 7) == 0);   /* VBUSCT 140 us */
    assert(((INAF_CFG_INT >> 3) & 7) == 7);   /* VSHCT 8.244 ms */
    assert((INAF_CFG_INT & 7) == 7 && (INAF_CFG_INT & 0x4000));
    /* the replace carries the mode */
    inaf_ctl_t c2 = {0};
    assert(inaf_ctl_start(&c2, 0, 60, 100, INAF_MODE_FAST) && c2.mode == INAF_MODE_FAST);
    assert(!inaf_ctl_start(&c2, S, 60, 1000, INAF_MODE_INT) && c2.mode == INAF_MODE_INT);
    /* JSON: mode, dt_ms, cfg_fix in a normal window */
    inaf_reset(&w);
    assert(w.mode == INAF_MODE_FAST && w.dt_ms == 0 && w.cfg_fix == 0);
    for (int i = 0; i < 30; i++) inaf_add(&w, 28, 2616);
    w.mode = INAF_MODE_INT;
    w.dt_ms = 1003;
    w.cfg_fix = 1;
    len = inaf_format(buf, sizeof(buf), &w, 5000, 10, 595);
    puts(buf);
    assert(len > 0 && len < (int)sizeof(buf) && buf[len - 1] == '}');
    assert(strncmp(str_after(buf, "mode"), "\"int\",", 6) == 0);
    assert(num(buf, "dt_ms") == 1003 && num(buf, "cfg_fix") == 1 && num(buf, "left_s") == 595);
    assert(num(buf, "n") == 30 && num(buf, "iavg_ma") == 7.0);

    puts("test_ina_fast: OK");
    return 0;
}
