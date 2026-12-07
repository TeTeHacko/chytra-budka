/* ina_fast_core.h — pure window accumulator + JSON formatter for ina_fast.c
 * (#235). Header-only so the native test compiles it without IDF.
 *
 * The window accumulates the INA226's raw registers as integers (signed shunt
 * LSBs, 2.5 µV each; bus LSBs, 1.25 mV each) and converts once per window, in
 * double, with the integer shunt value. The payload carries the raw sums and
 * shunt_mohm so windows can be pooled exactly offline:
 *     I_mA = sum(isum_raw) * 2.5 / (sum(n) * shunt_mohm)
 *     V    = sum(vsum_raw) * 1.25e-3 / sum(n)
 * iavg_ma is printed with 3 decimals (1 µA): the mean of ~800 dithered
 * samples resolves tens of µA, the old %.4f A iavg only 0.1 mA (kept for
 * compatibility).
 *
 * #236: the command parser (start / stop), the capture control block that
 * gives a start while running "replace" semantics, and left_s (seconds until
 * the running capture ends, in every window) live here too. ina_fast.c holds
 * the control block under a spinlock; these functions are the logic only.
 *
 * #237: a second mode, "int" (continuous integration): the INA226 integrates
 * the shunt for 8.244 ms x AVG 4 (bus 140 us), ~30 results/s, ~98 % of the
 * time, and the task reads one averaged result per CVRF (conversion ready)
 * instead of polling free-running 140 us conversions (which integrate ~11 %
 * of the time and alias against periodic loads). The chip keeps integrating
 * while the task publishes, so int mode is gapless across windows. Every
 * window now also carries "mode", "dt_ms" (the window's real length) and
 * "cfg_fix" (times the INA226 config was found changed -- e.g. by an
 * ina226_probe() re-probe -- and written back).
 */
#ifndef INA_FAST_CORE_H
#define INA_FAST_CORE_H

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Large enough for the worst case of every field (native test checks it). */
#define INAF_JSON_MAX 384

/* Capture modes and their INA226 CONFIG words (bit 14 always 1; AVG [11:9],
 * VBUSCT [8:6], VSHCT [5:3], MODE [2:0] = 7 continuous shunt + bus). */
typedef enum { INAF_MODE_FAST = 0, INAF_MODE_INT = 1 } inaf_mode_t;
#define INAF_CFG_FAST    0x4007   /* AVG 1, 140 us + 140 us: ~3.6 kHz, polled (#57 spikes) */
#define INAF_CFG_INT     0x423F   /* AVG 4, bus 140 us, shunt 8.244 ms: 33.5 ms/result */
#define INAF_CFG_DEFAULT 0x4527   /* ina226.c's: AVG 16, 1.1 ms + 1.1 ms */
#define INAF_MASK_CVRF   0x0008   /* REG_MASK_EN (0x06) bit 3, cleared by reading it */

static inline uint16_t inaf_mode_cfg(int mode) {
    return mode == INAF_MODE_INT ? INAF_CFG_INT : INAF_CFG_FAST;
}
static inline const char *inaf_mode_name(int mode) {
    return mode == INAF_MODE_INT ? "int" : "fast";
}

typedef struct {
    int32_t n, err;
    int64_t isum_raw;   /* sum of signed shunt LSBs */
    uint64_t vsum_raw;  /* sum of bus LSBs */
    int16_t imin_raw, imax_raw;
    uint16_t vmin_raw, vmax_raw;
    /* filled by the caller before inaf_format (#237) */
    int32_t dt_ms;      /* the window's real length */
    int32_t cfg_fix;    /* config found changed + rewritten in this window */
    int mode;           /* inaf_mode_t */
} inaf_win_t;

static inline void inaf_reset(inaf_win_t *w) {
    w->n = w->err = 0;
    w->isum_raw = 0;
    w->vsum_raw = 0;
    w->imin_raw = INT16_MAX;
    w->imax_raw = INT16_MIN;
    w->vmin_raw = UINT16_MAX;
    w->vmax_raw = 0;
    w->dt_ms = 0;
    w->cfg_fix = 0;
    w->mode = INAF_MODE_FAST;
}

static inline void inaf_add(inaf_win_t *w, uint16_t shunt_reg, uint16_t bus_reg) {
    const int16_t sh = (int16_t)shunt_reg;
    if (sh < w->imin_raw) w->imin_raw = sh;
    if (sh > w->imax_raw) w->imax_raw = sh;
    if (bus_reg < w->vmin_raw) w->vmin_raw = bus_reg;
    if (bus_reg > w->vmax_raw) w->vmax_raw = bus_reg;
    w->isum_raw += sh;
    w->vsum_raw += bus_reg;
    w->n++;
}

/* Shunt LSBs → mA for a shunt of `mohm` milliohms (2.5 µV / R). */
static inline double inaf_raw_to_ma(double raw, int mohm) { return raw * 2.5 / mohm; }

/* Formats one window. left_s = whole seconds until the capture ends (see
 * inaf_left_s). Returns snprintf's result: >= size means truncated. */
static inline int inaf_format(char *buf, size_t size, const inaf_win_t *w, int t_ms,
                              int shunt_mohm, int left_s) {
    if (shunt_mohm <= 0) shunt_mohm = 10;
    if (w->n <= 0)
        return snprintf(buf, size,
                        "{\"t\":%d,\"n\":0,\"err\":%" PRId32 ",\"shunt_mohm\":%d,\"left_s\":%d,"
                        "\"mode\":\"%s\",\"dt_ms\":%" PRId32 ",\"cfg_fix\":%" PRId32 "}",
                        t_ms, w->err, shunt_mohm, left_s, inaf_mode_name(w->mode), w->dt_ms,
                        w->cfg_fix);
    const double n = (double)w->n;
    const double iavg_ma = inaf_raw_to_ma((double)w->isum_raw, shunt_mohm) / n;
    return snprintf(buf, size,
                    "{\"t\":%d,\"n\":%" PRId32 ",\"err\":%" PRId32
                    ",\"vmin\":%.3f,\"vmax\":%.3f,\"vavg\":%.4f,"
                    "\"imin\":%.4f,\"imax\":%.4f,\"iavg\":%.4f,\"iavg_ma\":%.3f,"
                    "\"isum_raw\":%" PRId64 ",\"vsum_raw\":%" PRIu64 ",\"shunt_mohm\":%d,"
                    "\"left_s\":%d,\"mode\":\"%s\",\"dt_ms\":%" PRId32 ",\"cfg_fix\":%" PRId32 "}",
                    t_ms, w->n, w->err, w->vmin_raw * 1.25e-3, w->vmax_raw * 1.25e-3,
                    (double)w->vsum_raw * 1.25e-3 / n,
                    inaf_raw_to_ma(w->imin_raw, shunt_mohm) / 1000.0,
                    inaf_raw_to_ma(w->imax_raw, shunt_mohm) / 1000.0, iavg_ma / 1000.0, iavg_ma,
                    w->isum_raw, w->vsum_raw, shunt_mohm, left_s, inaf_mode_name(w->mode),
                    w->dt_ms, w->cfg_fix);
}

/* ---- cmd/ina_fast parsing (#236) ---------------------------------------- */

#define INAF_SEC_DEFAULT  60
#define INAF_SEC_MAX      3600
#define INAF_WIN_DEFAULT  100
#define INAF_WIN_MIN      20
#define INAF_WIN_MAX      10000

typedef enum { INAF_CMD_START, INAF_CMD_STOP } inaf_cmd_t;

/* "<seconds>[,<window_ms>[,fast|int]]" starts (or replaces) a capture; "stop"
 * or a seconds value <= 0 ("0") stops it. An empty or unparsable body keeps
 * the defaults (60 s, 100 ms, fast), as before #236; an unknown mode word is
 * fast. Seconds clamp to 1..3600, the window to 20..10000 ms. */
static inline inaf_cmd_t inaf_parse(const char *body, int *sec, int *win, int *mode) {
    while (*body && isspace((unsigned char)*body)) body++;
    *sec = INAF_SEC_DEFAULT;
    *win = INAF_WIN_DEFAULT;
    *mode = INAF_MODE_FAST;
    if (tolower((unsigned char)body[0]) == 's' && tolower((unsigned char)body[1]) == 't' &&
        tolower((unsigned char)body[2]) == 'o' && tolower((unsigned char)body[3]) == 'p')
        return INAF_CMD_STOP;
    int s = INAF_SEC_DEFAULT, w = INAF_WIN_DEFAULT;
    char m[8] = "";
    int got = sscanf(body, "%d,%d,%7s", &s, &w, m);
    if (got >= 1 && s <= 0) return INAF_CMD_STOP;
    if (got < 1) s = INAF_SEC_DEFAULT;
    if (got < 2) w = INAF_WIN_DEFAULT;
    if (s > INAF_SEC_MAX) s = INAF_SEC_MAX;
    if (w < INAF_WIN_MIN) w = INAF_WIN_MIN;
    if (w > INAF_WIN_MAX) w = INAF_WIN_MAX;
    *sec = s;
    *win = w;
    if (got >= 3 && tolower((unsigned char)m[0]) == 'i' && tolower((unsigned char)m[1]) == 'n' &&
        tolower((unsigned char)m[2]) == 't' && (m[3] == 0 || isspace((unsigned char)m[3])))
        *mode = INAF_MODE_INT;
    return INAF_CMD_START;
}

/* ---- capture control (#236) ---------------------------------------------
 * One block, guarded by the caller's lock. gen changes on every start/stop,
 * so the capture task notices a replace or a stop mid-window. */
typedef struct {
    bool running;
    int64_t deadline_us;   /* capture ends when now >= deadline_us */
    int window_ms;
    int mode;              /* inaf_mode_t (#237) */
    uint32_t gen;
} inaf_ctl_t;

/* Start or replace. Returns true when the caller must create the task (none
 * running); false when the running task picks up the new deadline/window. */
static inline bool inaf_ctl_start(inaf_ctl_t *c, int64_t now_us, int sec, int win, int mode) {
    c->deadline_us = now_us + (int64_t)sec * 1000000;
    c->window_ms = win;
    c->mode = mode;
    c->gen++;
    if (c->running) return false;
    c->running = true;
    return true;
}

/* Stop a running capture (it ends at its next check). False if none runs. */
static inline bool inaf_ctl_stop(inaf_ctl_t *c, int64_t now_us) {
    if (!c->running) return false;
    c->deadline_us = now_us;
    c->gen++;
    return true;
}

/* The task calls this once its loop saw the deadline pass and the INA226 is
 * back on its default config. True = capture really over (running cleared,
 * the task exits); false = a start replaced it meanwhile, capture again. */
static inline bool inaf_ctl_finish(inaf_ctl_t *c, int64_t now_us) {
    if (now_us < c->deadline_us) return false;
    c->running = false;
    return true;
}

/* Whole seconds until the deadline, rounded up; 0 once it has passed. */
static inline int inaf_left_s(int64_t now_us, int64_t deadline_us) {
    if (now_us >= deadline_us) return 0;
    return (int)((deadline_us - now_us + 999999) / 1000000);
}

#endif
