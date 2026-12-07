/* bq25798_json.h — the retained <id>/diag/charger payload (#168).
 *
 * One object with everything the charger knows, published on every
 * telemetry tick: the input (J1 = power good on VBUS), the charge state,
 * the ADC values in their native units (null while no real conversion is
 * held, so a viewer shows "--", not 0), and the raw ADC control / data
 * registers, so a single field OTA can tell why the ADC misbehaves.
 *
 *   {"input":"J1","pg":true,"vbus_stat":0,"chg":"idle","bat_present":false,
 *    "fault0":0,"fault1":0,"adc_ok":true,"vbus_mv":12010,"ibus_ma":85,
 *    "vbat_mv":2490,"ibat_ma":0,"vsys_mv":3710,"tdie_c":31.5,
 *    "adc":{"mode":"cont","ctl":"90","dis0":"00","dis1":"F0","good":12,
 *           "bad":0,"wait":0,"restarts":0,"last_good_s":4,"raw":"0055…","raw_good":"0055…","wr":40,
 *           "bad_wr_since_good":0,"bad_ops":4,"bad_errs":"r31=0107"}}
 *
 * Header-only, no ESP deps: tests/native/test_bq25798_json.c. */
#pragma once

#include <stdio.h>

#include "bq25798_regs.h"
#include "text_util.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes written (excluding the NUL), or -1 if buf is too small. */
static inline int bq_charger_json(const bq_status_t *s, const bq_adc_t *a, bool adc_ok,
                                  const bq_adc_diag_t *d, char *buf, size_t cap) {
    char raw[2 * BQ_ADC_LEN + 1], good[2 * BQ_ADC_LEN + 1];
    for (int i = 0; i < BQ_ADC_LEN; i++) {
        snprintf(raw + 2 * i, 3, "%02X", d->raw[i]);
        snprintf(good + 2 * i, 3, "%02X", d->raw_good[i]);
    }
    char errs[BQ_DIAG_ERRS * 12 + 1];   /* "w0F=0107," per failed op */
    errs[0] = '\0';
    for (int i = 0, o = 0; i < d->bad_nerr && i < BQ_DIAG_ERRS; i++)
        o = text_appendf(errs, sizeof(errs), o, "%s%c%02X=%04X", i ? "," : "",
                      d->bad_err[i].op, d->bad_err[i].reg, d->bad_err[i].err);
    /* Per channel (#211): a channel the gate dropped is null, not 0. */
    char vb[8], ib[8], vt[8], it[8], vs[8], td[12];
#define BQ_J_(buf, ch, fmt, val) \
    if (adc_ok && bq_ch_ok(a, ch)) snprintf(buf, sizeof(buf), fmt, val); \
    else snprintf(buf, sizeof(buf), "null");
    BQ_J_(vb, BQ_CH_VBUS, "%u", a->vbus_mv)
    BQ_J_(ib, BQ_CH_IBUS, "%d", a->ibus_ma)
    BQ_J_(vt, BQ_CH_VBAT, "%u", a->vbat_mv)
    BQ_J_(it, BQ_CH_IBAT, "%d", a->ibat_ma)
    BQ_J_(vs, BQ_CH_VSYS, "%u", a->vsys_mv)
    BQ_J_(td, BQ_CH_TDIE, "%.1f", (double)a->tdie_c)
#undef BQ_J_
    char v[160];
    snprintf(v, sizeof(v),
             "\"vbus_mv\":%s,\"ibus_ma\":%s,\"vbat_mv\":%s,\"ibat_ma\":%s,\"vsys_mv\":%s,"
             "\"tdie_c\":%s",
             vb, ib, vt, it, vs, td);
    int n = snprintf(buf, cap,
                     "{\"input\":\"%s\",\"pg\":%s,\"vbus_stat\":%u,\"chg\":\"%s\","
                     "\"bat_present\":%s,\"fault0\":%u,\"fault1\":%u,\"adc_ok\":%s,%s,"
                     "\"adc\":{\"mode\":\"%s\",\"ctl\":\"%02X\",\"dis0\":\"%02X\",\"dis1\":\"%02X\","
                     "\"good\":%lu,\"bad\":%lu,\"wait\":%lu,\"restarts\":%lu,\"last_good_s\":%ld,\"raw\":\"%s\",\"raw_good\":\"%s\","
                     "\"wr\":%lu,\"bad_wr_since_good\":%lu,\"bad_ops\":%u,\"bad_errs\":\"%s\"}}",
                     s->pg ? "J1" : "none", s->pg ? "true" : "false", s->vbus_stat,
                     bq_chg_name(s->chg), s->vbat_present ? "true" : "false", s->fault0, s->fault1,
                     adc_ok ? "true" : "false", v, d->cont ? "cont" : "oneshot", d->ctl, d->dis0,
                     d->dis1, (unsigned long)d->good, (unsigned long)d->bad,
                     (unsigned long)d->wait, (unsigned long)d->restarts, (long)d->last_good_s, raw, good, (unsigned long)d->wr,
                     (unsigned long)d->bad_wr_since_good, d->bad_ops, errs);
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

#ifdef __cplusplus
}
#endif
