/* water_model: moisture %, the 5 V port scale and every auto-watering rule of
 * PINMAP_V2 §4.4 (#86): 0 V never means dry, no automation uncalibrated,
 * hysteresis on/off, one dose per gap, lockout after three dry doses. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "water_model.h"

static int n_checks;
#define CHECK(c) do { assert(c); n_checks++; } while (0)

#define MIN_US (60LL * 1000000LL)
#define GAP    (60 * MIN_US)

static wm_in_t in_at(float pct, int64_t t_min) {
    wm_in_t in = {
        .on_pct = 30, .off_pct = 40, .calibrated = true, .have_reading = true,
        .mv = 800.0f, .pct = pct, .min_mv = 50,
        .now_us = 1 + t_min * MIN_US, .gap_us = GAP,
    };
    return in;
}

static void test_pct(void) {
    CHECK(wm_pct(50, 50, 1850) == 0.0f);
    CHECK(wm_pct(1850, 50, 1850) == 100.0f);
    CHECK(fabsf(wm_pct(950, 50, 1850) - 50.0f) < 0.01f);
    CHECK(wm_pct(0, 50, 1850) == 0.0f);          /* clamped */
    CHECK(wm_pct(3000, 50, 1850) == 100.0f);
    CHECK(isnan(wm_pct(900, 1800, 50)));         /* inverted calibration */
    CHECK(isnan(wm_pct(900, 500, 500)));         /* degenerate */
    CHECK(isnan(wm_pct(NAN, 50, 1850)));
}

static void test_5v(void) {
    CHECK(wm_probe_mv(1300, false) == 1300.0f);
    CHECK(fabsf(wm_probe_mv(1300, true) - 2300.0f) < 0.01f);   /* ×23/13 */
    CHECK(fabsf(wm_probe_mv(2930, true) - 5183.8f) < 1.0f);    /* 5.18 V → 2.93 V at the ADC */
    CHECK(wm_probe_mv(0, true) == 0.0f);
}

/* 0 V never means dry; uncalibrated never waters; on = 0 is off. */
static void test_safety(void) {
    wm_pump_t st = {0};
    wm_in_t in = in_at(5, 0);
    in.mv = 10;                                   /* unplugged / bone-dry fork */
    CHECK(wm_decide(&st, &in) == WM_SKIP_LOW_MV);
    CHECK(!st.watering && st.last_dose_us == 0);
    in.mv = 49;
    CHECK(wm_decide(&st, &in) == WM_SKIP_LOW_MV);
    in.mv = 50;                                   /* at the floor: a reading */
    CHECK(wm_decide(&st, &in) == WM_DOSE);

    wm_pump_t u = {0};
    in = in_at(5, 0);
    in.calibrated = false;
    CHECK(wm_decide(&u, &in) == WM_SKIP_UNCAL);
    CHECK(!u.watering && u.last_dose_us == 0);
    in.pct = 90;                                  /* wet: nothing to skip */
    CHECK(wm_decide(&u, &in) == WM_IDLE);

    wm_pump_t z = {0};
    in = in_at(5, 0);
    in.on_pct = 0;
    CHECK(wm_decide(&z, &in) == WM_IDLE && z.last_dose_us == 0);
    in = in_at(5, 0);
    in.have_reading = false;
    CHECK(wm_decide(&z, &in) == WM_IDLE);
    in = in_at(NAN, 0);                           /* mV fine but no % (degenerate cal) */
    CHECK(wm_decide(&z, &in) == WM_IDLE);
}

/* Hysteresis: start below on, keep going until off, one dose per gap. */
static void test_hysteresis(void) {
    wm_pump_t st = {0};
    wm_in_t in = in_at(35, 0);                    /* between on and off, not watering */
    CHECK(wm_decide(&st, &in) == WM_IDLE && !st.watering);
    in = in_at(25, 0);                            /* below on */
    CHECK(wm_decide(&st, &in) == WM_DOSE && st.watering);
    in = in_at(28, 30);                           /* within the gap */
    CHECK(wm_decide(&st, &in) == WM_IDLE && st.watering);
    in = in_at(35, 61);                           /* rose, but below off: dose again */
    CHECK(wm_decide(&st, &in) == WM_DOSE && st.fails == 0);
    in = in_at(40, 122);                          /* reached off */
    CHECK(wm_decide(&st, &in) == WM_IDLE && !st.watering);
    in = in_at(35, 200);                          /* back in the band, not below on */
    CHECK(wm_decide(&st, &in) == WM_IDLE);
    /* off <= on is treated as on + 1 */
    wm_pump_t b = {0};
    in = in_at(29, 0);
    in.off_pct = 10;
    CHECK(wm_decide(&b, &in) == WM_DOSE);
    in = in_at(30.5f, 61);
    in.off_pct = 10;
    CHECK(wm_decide(&b, &in) == WM_DOSE);         /* 30.5 < 31 */
    in = in_at(31, 122);
    in.off_pct = 10;
    CHECK(wm_decide(&b, &in) == WM_IDLE && !b.watering);
}

/* Three doses without a rise lock the pump until unlocked. */
static void test_lockout(void) {
    wm_pump_t st = {0};
    wm_in_t in = in_at(20, 0);
    CHECK(wm_decide(&st, &in) == WM_DOSE);        /* dose 1 */
    in = in_at(21, 61);
    CHECK(wm_decide(&st, &in) == WM_DOSE && st.fails == 1);   /* +1 % is no rise */
    in = in_at(21.5f, 122);
    CHECK(wm_decide(&st, &in) == WM_DOSE && st.fails == 2);
    in = in_at(22, 183);
    CHECK(wm_decide(&st, &in) == WM_LOCKOUT && st.locked && !st.watering);
    in = in_at(5, 300);
    CHECK(wm_decide(&st, &in) == WM_IDLE);        /* locked: nothing */
    wm_unlock(&st);
    CHECK(!st.locked && st.fails == 0 && st.last_dose_us == 0);
    CHECK(wm_decide(&st, &in) == WM_DOSE);

    /* a real rise resets the count */
    wm_pump_t r = {0};
    in = in_at(20, 0);
    CHECK(wm_decide(&r, &in) == WM_DOSE);
    in = in_at(20.5f, 61);
    CHECK(wm_decide(&r, &in) == WM_DOSE && r.fails == 1);
    in = in_at(25, 122);
    CHECK(wm_decide(&r, &in) == WM_DOSE && r.fails == 0);
    /* a wet port resets it too */
    in = in_at(20, 183);
    CHECK(wm_decide(&r, &in) == WM_DOSE && r.fails == 1);
    in = in_at(45, 244);
    CHECK(wm_decide(&r, &in) == WM_IDLE && r.fails == 0);
}

int main(void) {
    test_pct();
    test_5v();
    test_safety();
    test_hysteresis();
    test_lockout();
    printf("test_water_model: %d checks OK\n", n_checks);
    return 0;
}
