/* power_model.c — see power_model.h. */
#include "power_model.h"

#include <string.h>

const char *const PWR_MODE_LABELS[PWR_MODE__COUNT] = {"on", "awake", "lowbat", "demand", "off"};

bool pwr_want(const pwr_rail_t *r, const pwr_env_t *env) {
    if (r->ovr == PWR_OVR_ON) return true;
    if (r->ovr == PWR_OVR_OFF) return false;
    switch (r->mode) {
        case PWR_MODE_ON:     return true;
        case PWR_MODE_AWAKE:  return !env->hibernate;
        /* Without a battery monitor there is no cut-off to honour: it acts
         * as `on` (PINMAP_V2 §12.3; power.c warns once). */
        case PWR_MODE_LOWBAT: return !(env->have_batmon && env->cutoff);
        /* A demand rail is never held into a hibernate: consumers don't
         * run while the ESP sleeps, and a forgotten hold must not drain
         * the cell all night. */
        case PWR_MODE_DEMAND: return r->refs > 0 && !env->hibernate;
        case PWR_MODE_OFF:
        default:              return false;
    }
}

void pwr_set_mode(pwr_rail_t *r, pwr_mode_t m) {
    r->mode = (m >= 0 && m < PWR_MODE__COUNT) ? m : PWR_MODE_OFF;
    r->ovr = PWR_OVR_NONE;
    r->cycling = false;
}

void pwr_set_ovr(pwr_rail_t *r, pwr_ovr_t o) {
    r->ovr = o;
    r->cycling = false;
}

bool pwr_cycle_begin(pwr_rail_t *r) {
    if (r->cycling) return false;
    r->pre = r->ovr;
    r->cycling = true;
    r->ovr = PWR_OVR_OFF;
    return true;
}

int pwr_cycle_off_s(long off_s, bool *clamped) {
    long s = off_s <= 0 ? PWR_CYCLE_DEFAULT_S : off_s;
    int out = s < PWR_CYCLE_MIN_S ? PWR_CYCLE_MIN_S : s > PWR_CYCLE_MAX_S ? PWR_CYCLE_MAX_S : (int)s;
    if (clamped) *clamped = off_s > 0 && out != off_s;
    return out;
}

bool pwr_cycle_end(pwr_rail_t *r) {
    if (!r->cycling) return false;
    r->ovr = r->pre;
    r->cycling = false;
    return true;
}

bool pwr_acquire(pwr_rail_t *r) {
    if (r->refs == UINT8_MAX) return false;
    r->refs++;
    return true;
}

bool pwr_release(pwr_rail_t *r) {
    if (r->refs == 0) return false;
    r->refs--;
    return true;
}

int pwr_parse_op(const char *s) {
    if (!s) return -1;
    if (strcmp(s, "on") == 0) return 1;
    if (strcmp(s, "off") == 0) return 0;
    if (strcmp(s, "cycle") == 0) return 2;
    return -1;
}
