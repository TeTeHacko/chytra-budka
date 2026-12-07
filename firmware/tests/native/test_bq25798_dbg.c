/* bq25798_dbg.h — #211 debug tools: parse, defaults, trace + sample format. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bq25798_dbg.h"

int main(void) {
    /* The shipped behaviour: a zeroed state is "everything off" */
    bq_dbg_t off = bq_dbg_off();
    assert(!off.no_writes && !off.read_single && !off.bus0_quiet && off.restart_mode == 0 &&
           off.poll_ms == 0 && off.i2c_khz == 0 && off.dis1 == -1);

    /* each field, only what's present changes */
    bq_dbg_cmd_t c = bq_dbg_parse("{\"no_writes\":true}", &off);
    assert(!c.bad && c.changed && c.set.no_writes && !c.set.bus0_quiet && c.ctl == -1 &&
           c.trace == BQ_TRACE_NONE && c.sample_n == 0);
    bq_dbg_t cur = c.set;
    c = bq_dbg_parse("{\"bus0_quiet\": true, \"poll_ms\":30000}", &cur);
    assert(c.set.no_writes && c.set.bus0_quiet && c.set.poll_ms == 30000);
    c = bq_dbg_parse("{\"no_writes\":false}", &c.set);
    assert(!c.set.no_writes && c.set.bus0_quiet);
    c = bq_dbg_parse("{\"restart_mode\":1,\"i2c_khz\":400,\"read_single\":true}", &off);
    assert(c.set.restart_mode == 1 && c.set.i2c_khz == 400 && c.set.read_single);
    /* hw: rev4.3 bus0 is a 400 kHz bus — 400 is the ceiling */
    assert(BQ_DBG_KHZ_MAX == 400 && bq_dbg_parse("{\"i2c_khz\":1000}", &off).bad);
    /* clear: back to all-off */
    c = bq_dbg_parse("{\"clear\":true}", &c.set);
    assert(c.clear && memcmp(&c.set, &off, sizeof(off)) == 0);
    /* out of range: nothing applied */
    cur.no_writes = true;
    const char *bad[] = {"{\"poll_ms\":500,\"no_writes\":false}", "{\"i2c_khz\":2000}", "{\"i2c_khz\":401}",
                         "{\"restart_mode\":2}", "{\"ctl\":\"1FF\"}", "{\"sample\":500}",
                         "{\"sample\":10,\"ms\":1}", "{\"sample\":10,\"start\":\"100\"}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        c = bq_dbg_parse(bad[i], &cur);
        assert(c.bad && !c.changed && c.set.no_writes && c.sample_n == 0 && c.ctl == -1);
    }
    c = bq_dbg_parse("{\"dis1\":\"C0\"}", &off);
    assert(!c.bad && c.set.dis1 == 0xC0);
    c = bq_dbg_parse("{\"dis1\":-1}", &c.set);
    assert(!c.bad && c.set.dis1 == -1);
    assert(bq_dbg_parse("{\"dis1\":\"1F0\"}", &off).bad);
    /* the LED hold: duty + ms (default and cap 30 s), off, clear = off */
    c = bq_dbg_parse("{\"led\":64}", &off);
    assert(!c.bad && c.led == 64 && c.led_ms == BQ_DBG_LED_MS_MAX && !c.changed);
    c = bq_dbg_parse("{\"led\":255,\"led_ms\":5000}", &off);
    assert(c.led == 255 && c.led_ms == 5000);
    assert(bq_dbg_parse("{\"led\":0}", &off).led == 0);
    assert(bq_dbg_parse("{\"no_writes\":true}", &off).led == -1);   /* absent = untouched */
    assert(bq_dbg_parse("{\"clear\":true}", &off).led == 0);
    /* clear stops the trace too (it kept recording on ex04, 11-12) */
    assert(bq_dbg_parse("{\"clear\":true}", &off).trace == BQ_TRACE_OFF);
    assert(bq_dbg_parse("{\"clear\":true,\"trace\":\"dump\"}", &off).trace == BQ_TRACE_DUMP);
    assert(bq_dbg_parse("{\"led\":256}", &off).bad && bq_dbg_parse("{\"led\":9,\"led_ms\":30001}", &off).bad);
    c = bq_dbg_parse("{\"led\":9,\"led_ms\":50}", &off);
    assert(c.bad && c.led == -1);
    /* cool-down: off at least as long as the last hold was on */
    assert(bq_dbg_led_may_start(5000, 0, 0));                 /* first hold */
    assert(!bq_dbg_led_may_start(40000, 30000, 30000));       /* 10 s after a 30 s hold */
    assert(!bq_dbg_led_may_start(59999, 30000, 30000));
    assert(bq_dbg_led_may_start(60000, 30000, 30000));
    /* one-shot actions don't touch the state */
    c = bq_dbg_parse("{\"ctl\":\"9C\"}", &off);
    assert(!c.bad && !c.changed && c.ctl == 0x9C);
    c = bq_dbg_parse("{\"trace\":\"arm\"}", &off);
    assert(c.trace == BQ_TRACE_ARM && !c.changed);
    assert(bq_dbg_parse("{\"trace\":\"dump\"}", &off).trace == BQ_TRACE_DUMP);
    assert(bq_dbg_parse("{\"trace\":\"off\"}", &off).trace == BQ_TRACE_OFF);
    assert(bq_dbg_parse("{\"trace\":\"armx\"}", &off).trace == BQ_TRACE_NONE);
    c = bq_dbg_parse("{\"sample\":100,\"ms\":20,\"start\":\"90\"}", &off);
    assert(c.sample_n == 100 && c.sample_ms == 20 && c.sample_start == 0x90);
    c = bq_dbg_parse("{\"sample\":50}", &off);
    assert(c.sample_n == 50 && c.sample_ms == 20 && c.sample_start == -1);

    /* diag/bq_debug */
    char out[1600];
    int n = bq_dbg_json(&off, 0, 7, false, 0, "", out, sizeof(out));
    assert(n > 0 && strstr(out, "\"no_writes\":false,\"read_single\":false,\"bus0_quiet\":false,"
                                "\"restart_mode\":0,\"poll_ms\":0,\"i2c_khz\":0,\"dis1\":-1,\"skipped_wr\":0,"
                                "\"irq_edges\":7,"));

    /* trace ring: wraps, keeps the newest, oldest first */
    static bq_trace_t t;
    for (uint32_t i = 0; i < BQ_TRACE_N + 5; i++) {
        uint8_t d[2] = {(uint8_t)i, 0x90};
        bq_trace_put(&t, 1000 + i, 'w', 0x2E, d, 2, false, i);
    }
    assert(bq_trace_count(&t) == BQ_TRACE_N);
    n = bq_trace_json(&t, 0, 2, out, sizeof(out));
    assert(n > 0 && strstr(out, "\"total\":128") && strstr(out, "\"1005 w2E 0 5 0590\""));
    uint8_t adc[40];
    memset(adc, 0xAB, sizeof(adc));
    bq_trace_put(&t, 9, 'r', 0x31, adc, 40, true, 70000);   /* data capped at 22, edges low 16 */
    n = bq_trace_json(&t, BQ_TRACE_N - 1, 4, out, sizeof(out));
    assert(n > 0 && strstr(out, "\"9 r31 1 4464 ABABABABABABABABABABABABABABABABABABABABABAB\"]"));
    /* a chunk of 16 entries fits the publish buffer */
    n = bq_trace_json(&t, 0, 16, out, sizeof(out));
    assert(n > 0 && n < 1200);

    /* sampler record */
    bq_sample_t s[20];
    memset(s, 0, sizeof(s));
    s[0].t_ms = 0; s[0].ctl = 0x90; s[0].adc[4] = 0x2E; s[0].adc[5] = 0xCE; s[0].st[0] = 0x0F;
    s[0].edges = 3;
    const uint8_t cfg[10] = {0x04, 0x82, 0x80, 0x1E, 0x7A, 0x54, 0x90, 0x00, 0xC0, 0x19};
    n = bq_sample_json(s, 0, 1, 1, 0x90, 20, cfg, 31.5f, 0.0f / 0.0f, out, sizeof(out));
    assert(n > 0 && strstr(out, "\"start\":144,\"cfg\":\"0482801E7A549000C019\","
                                "\"esp_c\":[31.5,-99.0],") &&
           strstr(out, "\"0 90 000000002ECE00000000000000000000000000000000 0F000000000000 3 0\""));
    /* 20 samples per chunk fit */
    n = bq_sample_json(s, 0, 20, 200, -1, 20, NULL, 30.0f, 30.0f, out, sizeof(out));
    assert(n > 0 && n < 1600);
    printf("test_bq25798_dbg: OK (20 samples %d B)\n", n);
    return 0;
}
