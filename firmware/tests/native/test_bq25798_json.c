/* bq25798_json.h — the diag/charger payload (#168). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bq25798_json.h"

int main(void) {
    char buf[640];
    bq_status_t s = {.pg = true, .vbus_stat = 0, .chg = BQ_CHG_IDLE};
    bq_adc_t a = {.vbus_mv = 12010, .ibus_ma = 85, .vbat_mv = 2490, .ibat_ma = -3,
                  .vsys_mv = 3710, .tdie_c = 31.5f};
    bq_adc_diag_t d = {.ctl = 0x90, .dis0 = 0, .dis1 = 0xF0, .cont = true, .good = 12,
                      .last_good_s = 4};
    d.raw[0] = 0x00; d.raw[1] = 0x55; d.raw[17] = 0x3F;
    d.wr = 40;

    int n = bq_charger_json(&s, &a, true, &d, buf, sizeof(buf));
    assert(n > 0 && (size_t)n == strlen(buf));
    assert(strstr(buf, "\"input\":\"J1\",\"pg\":true,"));
    assert(strstr(buf, "\"chg\":\"idle\",\"bat_present\":false,"));
    assert(strstr(buf, "\"adc_ok\":true,\"vbus_mv\":12010,\"ibus_ma\":85,\"vbat_mv\":2490,"
                       "\"ibat_ma\":-3,\"vsys_mv\":3710,\"tdie_c\":31.5,"));
    assert(strstr(buf, "\"adc\":{\"mode\":\"cont\",\"ctl\":\"90\",\"dis0\":\"00\",\"dis1\":\"F0\","
                       "\"good\":12,\"bad\":0,\"wait\":0,\"restarts\":0,\"last_good_s\":4,"
                       "\"raw\":\"0055"));
    assert(strstr(buf, "3F\",\"raw_good\":\"") && buf[n - 1] == '}');

    assert(strstr(buf, "\"wr\":40,\"bad_wr_since_good\":0,\"bad_ops\":0,\"bad_errs\":\"\"}}"));

    /* #168 bus diagnostics of the last bad cycle: failed ops as op+reg=err. */
    d.bad_wr_since_good = 2;
    d.bad_ops = 5;
    d.bad_nerr = 2;
    d.bad_err[0].op = 'w'; d.bad_err[0].reg = 0x0F; d.bad_err[0].err = 0x107;   /* timeout */
    d.bad_err[1].op = 'r'; d.bad_err[1].reg = 0x31; d.bad_err[1].err = 0x108;   /* invalid response */
    n = bq_charger_json(&s, &a, true, &d, buf, sizeof(buf));
    assert(n > 0);
    assert(strstr(buf, "\"bad_wr_since_good\":2,\"bad_ops\":5,\"bad_errs\":\"w0F=0107,r31=0108\"}}"));
    d.bad_nerr = 0; d.bad_ops = 0; d.bad_wr_since_good = 0;

    /* No real conversion: values are null, the raw bytes still go out. */
    s.pg = false;
    d.cont = false;
    d.ctl = 0x50;
    d.raw[16] = 0xF8;
    n = bq_charger_json(&s, &a, false, &d, buf, sizeof(buf));
    assert(n > 0);
    assert(strstr(buf, "\"input\":\"none\",\"pg\":false,"));
    assert(strstr(buf, "\"adc_ok\":false,\"vbus_mv\":null,\"ibus_ma\":null,\"vbat_mv\":null,"
                       "\"ibat_ma\":null,\"vsys_mv\":null,\"tdie_c\":null,"));
    assert(strstr(buf, "\"mode\":\"oneshot\",\"ctl\":\"50\""));
    /* #211: no good bank this boot yet → -1, not a fake age */
    d.last_good_s = -1;
    n = bq_charger_json(&s, &a, false, &d, buf, sizeof(buf));
    assert(n > 0 && strstr(buf, "\"restarts\":0,\"last_good_s\":-1,\"raw\""));
    assert(strstr(buf, "F83F\",\"raw_good\":"));
    assert(strstr(buf, "\"raw_good\":\"000000000000000000000000000000000000\","));

    /* #211 per channel: only the dropped channel is null */
    s.pg = true;
    a.bad = BQ_CH_TDIE | BQ_CH_IBAT;
    n = bq_charger_json(&s, &a, true, &d, buf, sizeof(buf));
    assert(n > 0 && strstr(buf, "\"adc_ok\":true,\"vbus_mv\":12010,\"ibus_ma\":85,\"vbat_mv\":2490,"
                                "\"ibat_ma\":null,\"vsys_mv\":3710,\"tdie_c\":null,"));
    a.bad = 0;

    /* Worst case fits the 640 B buffer in mqtt.c with room to spare. */
    bq_status_t w = {.pg = true, .vbat_present = true, .vbus_stat = 15, .chg = BQ_CHG_PRE,
                     .fault0 = 255, .fault1 = 255};
    bq_adc_t wa = {.vbus_mv = 65535, .ibus_ma = -32768, .vbat_mv = 65535, .ibat_ma = -32768,
                   .vsys_mv = 65535, .tdie_c = -16384.0f};
    bq_adc_diag_t wd = {.ctl = 255, .dis0 = 255, .dis1 = 255, .cont = false,
                        .good = 4294967295u, .bad = 4294967295u, .wait = 4294967295u,
                        .restarts = 4294967295u, .last_good_s = -2147483647 - 1};
    memset(wd.raw, 0xFF, sizeof(wd.raw));
    memset(wd.raw_good, 0xFF, sizeof(wd.raw_good));
    wd.wr = 4294967295u;
    wd.bad_wr_since_good = 4294967295u;
    wd.bad_ops = 255;
    wd.bad_nerr = BQ_DIAG_ERRS;
    for (int i = 0; i < BQ_DIAG_ERRS; i++) {
        wd.bad_err[i].op = 'w'; wd.bad_err[i].reg = 0xFF; wd.bad_err[i].err = 0xFFFF;
    }
    n = bq_charger_json(&w, &wa, true, &wd, buf, sizeof(buf));
    assert(n > 0 && n < 640 - 16);   /* mqtt.c's static buffer, with margin */

    /* Too small a buffer: -1, never a cut-off JSON. */
    assert(bq_charger_json(&s, &a, true, &d, buf, 100) == -1);

    printf("test_bq25798_json: OK (worst case %d B)\n", n);
    return 0;
}
