/* oled_power_label.h — what the status bar shows next to the battery icon
 * (#167). Header-only so the native test needs no IDF.
 *
 *   gauge SOC known          → "NN%" (icon filled)
 *   BQ25798 running, input   → "J1"  (power good on VBUS = the J1 terminal;
 *                                     the XIAO's own USB does not reach the BQ)
 *   BQ25798 running, a cell  → "3.9V" (rev4 has no gauge: the cell voltage)
 *   anything else            → "--"  (unknown — it used to say "USB", which
 *                                     was wrong on a board fed from J1) */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    int soc;          /* gauge SOC %, < 0 = none */
    bool bq_ok;       /* BQ25798 snapshot valid */
    bool bq_input;    /* BQ power good on VBUS */
    bool adc_ok;      /* vbat_mv holds a finished conversion */
    uint16_t vbat_mv;
} oled_pwr_in_t;

/* Writes the label; returns true when the icon should be filled to soc. */
static inline bool oled_power_label(const oled_pwr_in_t *in, char *out, size_t cap) {
    if (in->soc >= 0) {
        snprintf(out, cap, "%d%%", in->soc > 100 ? 100 : in->soc);
        return true;
    }
    if (in->bq_ok && in->bq_input) {
        snprintf(out, cap, "J1");
    } else if (in->bq_ok && in->adc_ok && in->vbat_mv >= 3000) { /* BQ_CELL_MV */
        unsigned dv = (in->vbat_mv + 50u) / 100u;               /* round to 0.1 V */
        snprintf(out, cap, "%u.%uV", dv / 10u, dv % 10u);
    } else {
        snprintf(out, cap, "--");
    }
    return false;
}
