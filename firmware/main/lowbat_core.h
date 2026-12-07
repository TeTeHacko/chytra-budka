/* lowbat_core.h — the rev4 low-battery cut-off decision (#183), without the
 * bus or NVS (battery.c feeds it). Header-only: tests/native/test_lowbat.c.
 *
 * Holds while the board runs on its cell (no input, PG=0) and the cell is low:
 *   - the ADC works: VBAT < bat_cut_mv starts it; it lets go above
 *     max(bat_wake_mv, bat_cut_mv + 150) — Meshtastic's 3.8 V by default, so a
 *     rested cell's 50–100 mV bounce can't wake the board under load and cut
 *     it again;
 *   - the ADC is dead (#168, board #2): VBAT reads nothing, so the charger's
 *     own comparator decides — VSYS_STAT (BAT below VSYSMIN). Without this
 *     the cut-off never fired and the cell ran down to its own protection.
 * An input (PG) always releases it: the board is no longer living off the
 * cell. A fuel-gauge board (rev3 MAX17048) has no cut-off. */
#pragma once

#include <stdbool.h>

#define LB_MIN_HYST_MV 150

typedef struct {
    bool gauge;          /* a MAX17048 answers: rev3, no cut-off */
    bool bq_read;        /* the BQ25798 status read worked */
    bool pg;             /* an input powers the board */
    bool vbat_present;   /* the BQ sees a cell */
    bool adc_ok;         /* the BQ ADC has converted at least once */
    int vbat_mv;         /* BQ ADC VBAT (0 = no reading) */
    bool vsys_stat;      /* REG1E b4: SYS regulated at VSYSMIN, BAT < VSYSMIN */
    int cut_mv, wake_mv; /* bat_cut_mv, bat_wake_mv */
} lb_in_t;

typedef enum { LB_OFF = 0, LB_LOW_VBAT, LB_LOW_VSYS } lb_state_t;

static inline int lb_release_mv(int cut_mv, int wake_mv) {
    return wake_mv > cut_mv + LB_MIN_HYST_MV ? wake_mv : cut_mv + LB_MIN_HYST_MV;
}

/* The next state from the inputs and the current one (prev survives deep
 * sleep in RTC memory: a timer wake must not reset the hysteresis). */
static inline lb_state_t lb_decide(const lb_in_t *in, lb_state_t prev) {
    if (in->gauge || !in->bq_read || in->pg || !in->vbat_present)
        return LB_OFF;
    if (in->adc_ok && in->vbat_mv > 0) {
        if (prev != LB_OFF)
            return in->vbat_mv > lb_release_mv(in->cut_mv, in->wake_mv) ? LB_OFF : LB_LOW_VBAT;
        return in->vbat_mv < in->cut_mv ? LB_LOW_VBAT : LB_OFF;
    }
    /* No VBAT reading: the charger's comparator is all there is. */
    return in->vsys_stat ? LB_LOW_VSYS : LB_OFF;
}

/* Early decision on a wake out of deep sleep (#183 gap 3): go straight back
 * to sleep, before camera / WiFi / TLS, only when ALL hold:
 *   - it is a timer wake (a button or PIR wake means someone wants the box up);
 *   - the cut-off was latched when it went to sleep (RTC state);
 *   - a fresh reading still says low.
 * Anything else — a cold boot, an invalid reading (BQ read failed, no cell
 * seen, ADC dead with VSYS_STAT clear) — takes the normal boot: a cut-off
 * wake must never brick the board (pm, #183). */
static inline bool lb_resleep_early(bool timer_wake, lb_state_t latched, const lb_in_t *now) {
    if (!timer_wake || latched == LB_OFF) return false;
    return lb_decide(now, latched) != LB_OFF;
}
