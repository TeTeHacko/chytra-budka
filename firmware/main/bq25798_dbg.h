/* bq25798_dbg.h — #211 ADC investigation tools: cmd/bq_debug parsing, the
 * debug state, the trace ring and the fast-sampler record formats.
 *
 * Everything is RAM-only, until reboot, and OFF by default (bq_dbg_t {0}
 * with poll_ms 0 = the driver's normal 10 s): a board that never gets a
 * cmd/bq_debug runs exactly the shipped driver. One flat JSON object:
 *
 *   {"no_writes":true}      poll path writes nothing (counted, skipped);
 *                           EN_CHG-off on an OVP and explicit commands
 *                           still write
 *   {"poll_ms":30000}       poll the BQ at most this often (10000..600000;
 *                           the main loop ticks every 10 s)
 *   {"read_single":true}    ADC results as 9 × 2-byte reads, not one block
 *   {"restart_mode":1}      stall restart: 0 = ADC_EN 0 then start (as
 *                           shipped), 1 = ADC_RATE one-shot (the datasheet's
 *                           "graceful" stop at the end of a cycle), start at
 *                           the next poll
 *   {"i2c_khz":400}         re-open the BQ's I²C device at 50..400 kHz
 *   {"bus0_quiet":true}     mc_link, expander input polling, the sensor
 *                           tick and the OLED leave bus0 alone
 *   {"ctl":"9C"}            write REG2E raw once (then the driver goes on)
 *   {"dis1":"C0"}           REG30 for the run (hw 5243: C0 = VAC1 + VAC2 on,
 *                           D± off — three readings of the one VBUS node);
 *                           {"dis1":-1} = the driver's F0
 *   {"trace":"arm"|"off"|"dump"}   the I²C trace ring → diag/bq_trace
 *   {"sample":100,"ms":20,"start":"90"}   fast sampler → diag/bq_sample
 *                           (n ≤ 200, ms 10..1000, start = REG2E written at
 *                           t = 0, omitted = just watch)
 *   {"led":64,"led_ms":30000}  hold the IR/white LEDs at PWM duty 0..255 for
 *                           led_ms (100..30000, default 30000), then off — a
 *                           steady load on U2's +5V through the charger
 *                           (hw 5322); {"led":0} = off now. A capture in
 *                           between drives the same LEDs.
 *   {"clear":true}          everything back to the shipped behaviour (trace
 *                           off, LEDs out; a "dump" in the same command runs)
 *
 * Header-only, no ESP deps: tests/native/test_bq25798_dbg.c. */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "charger_adc_cmd.h"   /* cac_num_after, cac_true */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool     no_writes;
    bool     read_single;
    bool     bus0_quiet;
    uint8_t  restart_mode;   /* 0 = EN off + start, 1 = ADC_RATE one-shot */
    uint32_t poll_ms;        /* 0 = every main-loop tick (10 s) */
    uint16_t i2c_khz;        /* 0 = the driver's 100 kHz */
    int16_t  dis1;           /* REG30 override, -1 = the driver's F0 (state is
                                "off" when -1: see bq_dbg_off) */
} bq_dbg_t;

/* The shipped behaviour. */
static inline bq_dbg_t bq_dbg_off(void) {
    bq_dbg_t d;
    memset(&d, 0, sizeof(d));
    d.dis1 = -1;
    return d;
}

#define BQ_DBG_POLL_MIN_MS 10000u
#define BQ_DBG_POLL_MAX_MS 600000u
#define BQ_DBG_KHZ_MIN     50
#define BQ_DBG_KHZ_MAX     400   /* rev4.3 bus0: 4k7 pull-ups, TCA9534/SC16IS740 are 400 kHz parts (hw) */
#define BQ_DBG_SAMPLE_MAX  200
#define BQ_DBG_SAMPLE_MS_MIN 10   /* the FreeRTOS tick */
#define BQ_DBG_SAMPLE_MS_MAX 1000
#define BQ_DBG_LED_MS_MIN  100
#define BQ_DBG_LED_MS_MAX  30000   /* hw: ≈160 mA white LEDs on ex04, short holds only */

typedef enum { BQ_TRACE_NONE = 0, BQ_TRACE_ARM, BQ_TRACE_OFF, BQ_TRACE_DUMP } bq_trace_op_t;

typedef struct {
    bq_dbg_t      set;        /* the new state (only fields present in the cmd change) */
    bool          changed;    /* any state field was present */
    bool          clear;
    int           ctl;        /* -1 = none, else REG2E to write */
    bq_trace_op_t trace;
    int           sample_n;   /* 0 = no sample run */
    int           sample_ms;
    int           sample_start;   /* -1 = watch only */
    int           led;        /* -1 = none, 0 = off, 1..255 = hold at this duty */
    int           led_ms;
    bool          bad;        /* a value out of range: nothing applied */
} bq_dbg_cmd_t;

/* "key":true → 1, "key":false → 0, absent → -1. */
static inline int bqd_bool(const char *buf, const char *key) {
    const char *p = strstr(buf, key);
    if (!p) return -1;
    p += strlen(key);
    while (*p == ' ') p++;
    if (*p++ != ':') return -1;
    while (*p == ' ') p++;
    if (strncmp(p, "true", 4) == 0) return 1;
    if (strncmp(p, "false", 5) == 0) return 0;
    return -1;
}

/* "key":"word" → 1 when the value is exactly `word`. */
static inline bool bqd_str_is(const char *buf, const char *key, const char *word) {
    const char *p = strstr(buf, key);
    if (!p) return false;
    p = strchr(p + strlen(key), ':');
    if (!p) return false;
    p++;
    while (*p == ' ') p++;
    if (*p++ != '"') return false;
    size_t n = strlen(word);
    return strncmp(p, word, n) == 0 && p[n] == '"';
}

/* Parse onto the current state `cur`. Out-of-range values set .bad and
 * nothing is applied (the caller reports it). */
static inline bq_dbg_cmd_t bq_dbg_parse(const char *buf, const bq_dbg_t *cur) {
    bq_dbg_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.set = *cur;
    c.ctl = -1;
    c.sample_start = -1;
    c.led = -1;
    int b;
    if ((b = bqd_bool(buf, "\"no_writes\"")) >= 0) { c.set.no_writes = b; c.changed = true; }
    if ((b = bqd_bool(buf, "\"read_single\"")) >= 0) { c.set.read_single = b; c.changed = true; }
    if ((b = bqd_bool(buf, "\"bus0_quiet\"")) >= 0) { c.set.bus0_quiet = b; c.changed = true; }
    long v;
    if ((v = cac_num_after(buf, "\"restart_mode\"")) != -2) {
        if (v < 0 || v > 1) c.bad = true; else c.set.restart_mode = (uint8_t)v;
        c.changed = true;
    }
    if ((v = cac_num_after(buf, "\"poll_ms\"")) != -2) {
        if (v != 0 && (v < (long)BQ_DBG_POLL_MIN_MS || v > (long)BQ_DBG_POLL_MAX_MS)) c.bad = true;
        else c.set.poll_ms = (uint32_t)v;
        c.changed = true;
    }
    if ((v = cac_num_after(buf, "\"i2c_khz\"")) != -2) {
        if (v != 0 && (v < BQ_DBG_KHZ_MIN || v > BQ_DBG_KHZ_MAX)) c.bad = true;
        else c.set.i2c_khz = (uint16_t)v;
        c.changed = true;
    }
    if ((v = cac_num_after(buf, "\"dis1\"")) != -2) {
        if (v < -1 || v > 0xFF) c.bad = true; else c.set.dis1 = (int16_t)v;
        c.changed = true;
    }
    if ((v = cac_num_after(buf, "\"ctl\"")) != -2) {
        if (v < 0 || v > 0xFF) c.bad = true; else c.ctl = (int)v;
    }
    if (bqd_str_is(buf, "\"trace\"", "arm")) c.trace = BQ_TRACE_ARM;
    else if (bqd_str_is(buf, "\"trace\"", "off")) c.trace = BQ_TRACE_OFF;
    else if (bqd_str_is(buf, "\"trace\"", "dump")) c.trace = BQ_TRACE_DUMP;
    if ((v = cac_num_after(buf, "\"sample\"")) != -2) {
        long ms = cac_num_after(buf, "\"ms\"");
        if (ms == -2) ms = 20;
        long st = cac_num_after(buf, "\"start\"");
        if (v < 1 || v > BQ_DBG_SAMPLE_MAX || ms < BQ_DBG_SAMPLE_MS_MIN ||
            ms > BQ_DBG_SAMPLE_MS_MAX || (st != -2 && (st < 0 || st > 0xFF))) {
            c.bad = true;
        } else {
            c.sample_n = (int)v;
            c.sample_ms = (int)ms;
            c.sample_start = st == -2 ? -1 : (int)st;
        }
    }
    if ((v = cac_num_after(buf, "\"led\"")) != -2) {
        long ms = cac_num_after(buf, "\"led_ms\"");
        if (ms == -2) ms = BQ_DBG_LED_MS_MAX;
        if (v < 0 || v > 255 || ms < BQ_DBG_LED_MS_MIN || ms > BQ_DBG_LED_MS_MAX) {
            c.bad = true;
        } else {
            c.led = (int)v;
            c.led_ms = (int)ms;
        }
    }
    if (cac_true(buf, "\"clear\"")) {
        c.led = 0;   /* clear also puts the LEDs out */
        if (c.trace != BQ_TRACE_DUMP)
            c.trace = BQ_TRACE_OFF;   /* … and stops the trace (11-12: it kept recording) */
        c.set = bq_dbg_off();
        c.clear = c.changed = true;
    }
    if (c.bad) {
        c.set = *cur;
        c.changed = false;
        c.ctl = -1;
        c.trace = BQ_TRACE_NONE;
        c.sample_n = 0;
        c.led = -1;
    }
    return c;
}

/* LED hold cool-down (owner: don't burn ex04's white LEDs, ≈160 mA): a
 * new hold only after the LEDs were off at least as long as the last hold
 * was on — at most 50 % on, never more than BQ_DBG_LED_MS_MAX at a time.
 * Times in ms since boot; last_end_ms 0 = no hold yet. */
static inline bool bq_dbg_led_may_start(int64_t now_ms, int64_t last_end_ms, int last_ms) {
    return last_end_ms == 0 || now_ms >= last_end_ms + last_ms;
}

/* diag/bq_debug: the state + counters. */
static inline int bq_dbg_json(const bq_dbg_t *d, uint32_t skipped_wr, uint32_t irq_edges,
                              bool trace_armed, unsigned trace_n, const char *note, char *out,
                              size_t cap) {
    int n = snprintf(out, cap,
                     "{\"no_writes\":%s,\"read_single\":%s,\"bus0_quiet\":%s,\"restart_mode\":%u,"
                     "\"poll_ms\":%lu,\"i2c_khz\":%u,\"dis1\":%d,\"skipped_wr\":%lu,\"irq_edges\":%lu,"
                     "\"trace\":%s,\"trace_n\":%u,\"note\":\"%s\"}",
                     d->no_writes ? "true" : "false", d->read_single ? "true" : "false",
                     d->bus0_quiet ? "true" : "false", d->restart_mode, (unsigned long)d->poll_ms,
                     d->i2c_khz, d->dis1, (unsigned long)skipped_wr, (unsigned long)irq_edges,
                     trace_armed ? "true" : "false", trace_n, note ? note : "");
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

/* ── trace ring ──────────────────────────────────────────────────────── */

#define BQ_TRACE_N    128
#define BQ_TRACE_DATA 22   /* REG31..46: all 11 result words (hw 5243) */

/* op: 'r' read, 'w' write, 'k' write skipped (no_writes), 'c' the
 * configuration at arm (REG00 0F 10 14 17 18 2E 2F 30 48, hw 5243). */
typedef struct {
    uint32_t ms;
    char     op;
    uint8_t  reg;
    uint8_t  len;
    uint8_t  err;            /* 0 = ESP_OK */
    uint16_t edges;          /* D5 falling edges so far (low 16 bits) */
    uint8_t  d[BQ_TRACE_DATA];
} bq_trace_ent_t;

typedef struct {
    bq_trace_ent_t e[BQ_TRACE_N];
    uint32_t head;           /* entries ever written */
} bq_trace_t;

static inline void bq_trace_put(bq_trace_t *t, uint32_t ms, char op, uint8_t reg,
                                const uint8_t *d, size_t len, bool err, uint32_t edges) {
    bq_trace_ent_t *e = &t->e[t->head % BQ_TRACE_N];
    e->ms = ms;
    e->op = op;
    e->reg = reg;
    e->len = (uint8_t)(len > BQ_TRACE_DATA ? BQ_TRACE_DATA : len);
    e->err = err ? 1 : 0;
    e->edges = (uint16_t)edges;
    if (d && e->len) memcpy(e->d, d, e->len);
    t->head++;
}

static inline unsigned bq_trace_count(const bq_trace_t *t) {
    return t->head < BQ_TRACE_N ? (unsigned)t->head : BQ_TRACE_N;
}

/* Entries [from, from+max) in age order (0 = oldest kept) as a JSON array
 * of "ms op reg err edges data" strings. Returns bytes, -1 = no room. */
static inline int bq_trace_json(const bq_trace_t *t, unsigned from, unsigned max, char *out,
                                size_t cap) {
    unsigned cnt = bq_trace_count(t);
    uint32_t first = t->head - cnt;
    int n = snprintf(out, cap, "{\"from\":%u,\"total\":%u,\"e\":[", from, cnt);
    for (unsigned i = from; i < cnt && i < from + max && n > 0 && (size_t)n < cap; i++) {
        const bq_trace_ent_t *e = &t->e[(first + i) % BQ_TRACE_N];
        n += snprintf(out + n, cap - (size_t)n, "%s\"%lu %c%02X %u %u ", i > from ? "," : "",
                      (unsigned long)e->ms, e->op, e->reg, e->err, e->edges);
        for (unsigned k = 0; k < e->len && n > 0 && (size_t)n < cap; k++)
            n += snprintf(out + n, cap - (size_t)n, "%02X", e->d[k]);
        if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - (size_t)n, "\"");
    }
    if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - (size_t)n, "]}");
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

/* ── fast sampler record ─────────────────────────────────────────────── */

#define BQ_SAMPLE_ADC 22   /* REG31..46 */

/* One sample: t (ms since the start), REG2E, REG31..46, the STAT bytes
 * REG1B..21 (no FLAG registers: those clear on read and belong to the
 * driver, hw 5239), the D5 edge count, and whether any read failed. */
typedef struct {
    uint16_t t_ms;
    uint8_t  ctl;
    uint8_t  adc[BQ_SAMPLE_ADC];
    uint8_t  st[7];
    uint16_t edges;
    uint8_t  err;
} bq_sample_t;

/* cfg: REG00 0F 10 14 17 18 2E 2F 30 48 before the run (10 bytes, may be
 * NULL); t0/t1: the ESP32-S3's own die temperature before / after (NAN =
 * none) — an independent reading next to TDIE and TS (hw 5243). */
static inline int bq_sample_json(const bq_sample_t *s, unsigned from, unsigned cnt, unsigned total,
                                 int start, int ms, const uint8_t *cfg, float t0, float t1,
                                 char *out, size_t cap) {
    char c[24] = "";
    for (int k = 0; cfg && k < 10; k++)
        snprintf(c + 2 * k, 3, "%02X", cfg[k]);
    int n = snprintf(out, cap,
                     "{\"from\":%u,\"total\":%u,\"ms\":%d,\"start\":%d,\"cfg\":\"%s\","
                     "\"esp_c\":[%.1f,%.1f],\"s\":[",
                     from, total, ms, start, c, (double)(t0 == t0 ? t0 : -99.0f),
                     (double)(t1 == t1 ? t1 : -99.0f));
    for (unsigned i = 0; i < cnt && n > 0 && (size_t)n < cap; i++) {
        const bq_sample_t *x = &s[i];
        n += snprintf(out + n, cap - (size_t)n, "%s\"%u %02X ", i ? "," : "", x->t_ms, x->ctl);
        for (int k = 0; k < BQ_SAMPLE_ADC && n > 0 && (size_t)n < cap; k++)
            n += snprintf(out + n, cap - (size_t)n, "%02X", x->adc[k]);
        if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - (size_t)n, " ");
        for (int k = 0; k < 7 && n > 0 && (size_t)n < cap; k++)
            n += snprintf(out + n, cap - (size_t)n, "%02X", x->st[k]);
        if (n > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " %u %u\"", x->edges, x->err);
    }
    if (n > 0 && (size_t)n < cap) n += snprintf(out + n, cap - (size_t)n, "]}");
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

#ifdef __cplusplus
}
#endif
