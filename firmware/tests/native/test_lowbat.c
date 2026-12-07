/* lowbat_core.h — the rev4 low-battery cut-off decision table (#183). */
#include <assert.h>
#include <stdio.h>

#include "lowbat_core.h"

static lb_in_t cell(int mv) {
    lb_in_t in = {.bq_read = true, .vbat_present = true, .adc_ok = true, .vbat_mv = mv,
                  .cut_mv = 3500, .wake_mv = 3800};
    return in;
}

int main(void) {
    lb_in_t in = cell(3600);
    /* above the cut: nothing */
    assert(lb_decide(&in, LB_OFF) == LB_OFF);
    /* below the cut on battery: cut off */
    in = cell(3450);
    assert(lb_decide(&in, LB_OFF) == LB_LOW_VBAT);
    /* recovered to 3.7 V: still below the 3.8 V release, stays off (the old
     * +150 mV rule let go at 3.65 V) */
    in = cell(3700);
    assert(lb_decide(&in, LB_LOW_VBAT) == LB_LOW_VBAT);
    /* ... but a fresh boot at 3.7 V is not cut off (only < cut starts it):
     * which is why the state must survive deep sleep */
    assert(lb_decide(&in, LB_OFF) == LB_OFF);
    /* above the release: let go */
    in = cell(3810);
    assert(lb_decide(&in, LB_LOW_VBAT) == LB_OFF);
    /* a release set at or below cut + 150 is lifted to cut + 150 */
    in = cell(3640);
    in.wake_mv = 3400;
    assert(lb_release_mv(3500, 3400) == 3650);
    assert(lb_decide(&in, LB_LOW_VBAT) == LB_LOW_VBAT);
    in.vbat_mv = 3660;
    assert(lb_decide(&in, LB_LOW_VBAT) == LB_OFF);
    /* an input appears: released whatever the cell says */
    in = cell(3300);
    in.pg = true;
    assert(lb_decide(&in, LB_LOW_VBAT) == LB_OFF);
    /* no cell, gauge board, failed read: never */
    in = cell(3300);
    in.vbat_present = false;
    assert(lb_decide(&in, LB_LOW_VBAT) == LB_OFF);
    in = cell(3300);
    in.gauge = true;
    assert(lb_decide(&in, LB_OFF) == LB_OFF);
    in = cell(3300);
    in.bq_read = false;
    assert(lb_decide(&in, LB_OFF) == LB_OFF);
    /* ADC dead (#168): VSYS_STAT decides */
    in = cell(0);
    in.adc_ok = false;
    assert(lb_decide(&in, LB_OFF) == LB_OFF);
    in.vsys_stat = true;
    assert(lb_decide(&in, LB_OFF) == LB_LOW_VSYS);
    in.vsys_stat = false;   /* the comparator clears: released */
    assert(lb_decide(&in, LB_LOW_VSYS) == LB_OFF);
    /* ADC "ok" but VBAT 0 counts as no reading */
    in = cell(0);
    in.vsys_stat = true;
    assert(lb_decide(&in, LB_OFF) == LB_LOW_VSYS);
    /* ... and an input still wins over VSYS_STAT */
    in.pg = true;
    assert(lb_decide(&in, LB_LOW_VSYS) == LB_OFF);
    /* gap 3: early re-sleep on a timer wake */
    in = cell(3600);
    assert(lb_resleep_early(true, LB_LOW_VBAT, &in));         /* still below 3.8 V */
    assert(!lb_resleep_early(false, LB_LOW_VBAT, &in));       /* button/PIR wake: boot */
    assert(!lb_resleep_early(true, LB_OFF, &in));             /* not latched: boot */
    in = cell(3900);
    assert(!lb_resleep_early(true, LB_LOW_VBAT, &in));        /* recovered: boot */
    in = cell(3300);
    in.pg = true;
    assert(!lb_resleep_early(true, LB_LOW_VBAT, &in));        /* input appeared: boot */
    /* invalid readings never keep it asleep (pm's rule) */
    in = cell(3300);
    in.bq_read = false;
    assert(!lb_resleep_early(true, LB_LOW_VBAT, &in));
    in = cell(3300);
    in.vbat_present = false;
    assert(!lb_resleep_early(true, LB_LOW_VBAT, &in));
    in = cell(0);
    in.adc_ok = false;   /* ADC dead, VSYS_STAT clear */
    assert(!lb_resleep_early(true, LB_LOW_VSYS, &in));
    in.vsys_stat = true; /* ADC dead, comparator says low: stay asleep */
    assert(lb_resleep_early(true, LB_LOW_VSYS, &in));
    printf("test_lowbat: OK\n");
    return 0;
}
