/* water_model.h — soil moisture and the auto-watering decision as pure logic
 * (PINMAP_V2.md §4.4, #86). No IDF: host-tested in
 * tests/native/test_water_model.c.
 *
 * soil.c measures, pump.c switches pumps; this file only answers "what is
 * the moisture?" and "should pump N dose now?", so every safety rule from
 * the garden designer (#86/#88) is written down and tested in one place:
 *   - 0 V never means dry: below soil_min_mv a port is "no reading" and
 *     never waters (an unplugged Grove port and a bone-dry fork both read ~0);
 *   - no automation on a port until the operator wrote dry AND wet;
 *   - hysteresis: dosing starts below pumpN_on % and continues, one dose per
 *     pump_gap_min, until the port reaches pumpN_off %;
 *   - three doses in a row without the moisture rising lock the pump out
 *     (empty bucket, hose off the pot) until it is unlocked.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WM_LOCKOUT_DOSES 3       /* doses in a row without a rise */
#define WM_RISE_MIN_PCT  2.0f    /* what counts as "the moisture rose" */

/* ADC millivolts → probe millivolts. A garden port in 5 V mode feeds the ADC
 * through a 10k/13k divider, ADC = SIG × 13/23 (garden/generate_sch.py:452,
 * PINMAP_V2 §4.4): scale back up so the calibration and the published mV are
 * the probe's own, whichever mode the port's jumper is in. */
float wm_probe_mv(int adc_mv, bool port_5v);

/* Moisture % from the two-point calibration, clamped 0..100. NAN when the
 * calibration is degenerate (wet <= dry). */
float wm_pct(float mv, int32_t dry, int32_t wet);

/* Per-pump automation state (pump.c keeps one per channel). */
typedef struct {
    bool    watering;      /* inside the hysteresis band, dosing */
    bool    locked;        /* lockout: no automation until unlocked */
    int     fails;         /* doses in a row without a rise */
    float   pct_at_dose;   /* moisture when the last dose started */
    int64_t last_dose_us;  /* 0 = never dosed */
} wm_pump_t;

/* One decision's inputs. */
typedef struct {
    int     on_pct;        /* pumpN_on: start below this; 0 = no automation */
    int     off_pct;       /* pumpN_off: stop at this; <= on → on + 1 */
    bool    calibrated;    /* soilN_dry and soilN_wet both written */
    bool    have_reading;  /* a fresh soil read exists */
    float   mv;            /* probe mV of that read */
    float   pct;           /* its moisture %, may be NAN */
    int     min_mv;        /* soil_min_mv */
    int64_t now_us;
    int64_t gap_us;        /* pump_gap_min in µs */
} wm_in_t;

typedef enum {
    WM_IDLE = 0,           /* nothing to do */
    WM_DOSE,               /* start one dose now (state already updated) */
    WM_LOCKOUT,            /* just locked out */
    WM_SKIP_UNCAL,         /* would act, but the port isn't calibrated */
    WM_SKIP_LOW_MV,        /* reading below soil_min_mv: unplugged / bone dry */
} wm_act_t;

/* Decide for one pump and update its state. A DOSE records the dose
 * (time, moisture); the caller runs the pump. */
wm_act_t wm_decide(wm_pump_t *st, const wm_in_t *in);

/* cmd/pump {"unlock":N}: clear the lockout and the dose history. */
void wm_unlock(wm_pump_t *st);

#ifdef __cplusplus
}
#endif
