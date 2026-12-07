/* water_model.c — see water_model.h. */
#include "water_model.h"

#include <math.h>
#include <string.h>

float wm_probe_mv(int adc_mv, bool port_5v) {
    return port_5v ? (float)adc_mv * 23.0f / 13.0f : (float)adc_mv;
}

float wm_pct(float mv, int32_t dry, int32_t wet) {
    if (wet <= dry || !isfinite(mv)) return NAN;
    float p = 100.0f * (mv - (float)dry) / (float)(wet - dry);
    if (p < 0.0f) p = 0.0f;
    if (p > 100.0f) p = 100.0f;
    return p;
}

wm_act_t wm_decide(wm_pump_t *st, const wm_in_t *in) {
    if (in->on_pct <= 0 || st->locked || !in->have_reading) return WM_IDLE;
    /* 0 V never means dry: no reading → no watering, and leave the band so
     * a probe that comes back starts from a clean decision. */
    if (in->mv < (float)in->min_mv) {
        st->watering = false;
        return WM_SKIP_LOW_MV;
    }
    if (!isfinite(in->pct)) return WM_IDLE;
    int off = in->off_pct > in->on_pct ? in->off_pct : in->on_pct + 1;
    /* Hysteresis: start below `on`, keep going until `off`. */
    if (in->pct >= (float)off || (!st->watering && in->pct >= (float)in->on_pct)) {
        st->watering = false;
        st->fails = 0;
        return WM_IDLE;
    }
    /* Would water. Never on a port the operator hasn't calibrated: the
     * schema defaults are a guess, and a wrong dry point waters forever. */
    if (!in->calibrated) {
        st->watering = false;
        return WM_SKIP_UNCAL;
    }
    st->watering = true;
    if (st->last_dose_us && in->now_us - st->last_dose_us < in->gap_us) return WM_IDLE;
    /* Still dry a full gap after the last dose: did that dose do anything? */
    if (st->last_dose_us) {
        if (in->pct < st->pct_at_dose + WM_RISE_MIN_PCT) {
            if (++st->fails >= WM_LOCKOUT_DOSES) {
                st->locked = true;
                st->watering = false;
                return WM_LOCKOUT;
            }
        } else {
            st->fails = 0;
        }
    }
    st->pct_at_dose = in->pct;
    st->last_dose_us = in->now_us;
    return WM_DOSE;
}

void wm_unlock(wm_pump_t *st) {
    memset(st, 0, sizeof(*st));
}
