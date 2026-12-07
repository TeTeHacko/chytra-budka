/* spl07_comp: coefficient unpacking (the register table in the Tokmas
 * datasheet, REV4_PORT.md §6), 24-bit result sign, scale factors and the
 * compensation formula. No vendor test vector exists, so the coefficients
 * are packed here independently, bit by bit from the table, with negative
 * values in every width (the sign extension is where packing bugs hide). */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "spl07_comp.h"

static uint32_t tw(int v, int bits) { return (uint32_t)v & ((1u << bits) - 1); }

int main(void) {
    const spl07_coef_t w = {.c0 = 204, .c1 = -261, .c00 = 80469, .c10 = -54383,
                            .c01 = -2131, .c11 = 1427, .c20 = -10289, .c21 = 203,
                            .c30 = -1514, .c31 = -512, .c40 = 300};
    uint8_t d[SPL07_COEF_LEN] = {0};
    uint32_t c0 = tw(w.c0, 12), c1 = tw(w.c1, 12), c00 = tw(w.c00, 20), c10 = tw(w.c10, 20);
    uint32_t c31 = tw(w.c31, 12), c40 = tw(w.c40, 12);
    d[0x10 - 0x10] = (uint8_t)(c0 >> 4);                          /* c0[11:4] */
    d[0x11 - 0x10] = (uint8_t)((c0 & 0xF) << 4 | c1 >> 8);        /* c0[3:0] | c1[11:8] */
    d[0x12 - 0x10] = (uint8_t)c1;                                 /* c1[7:0] */
    d[0x13 - 0x10] = (uint8_t)(c00 >> 12);                        /* c00[19:12] */
    d[0x14 - 0x10] = (uint8_t)(c00 >> 4);                         /* c00[11:4] */
    d[0x15 - 0x10] = (uint8_t)((c00 & 0xF) << 4 | c10 >> 16);     /* c00[3:0] | c10[19:16] */
    d[0x16 - 0x10] = (uint8_t)(c10 >> 8);
    d[0x17 - 0x10] = (uint8_t)c10;
    const int c16[5] = {w.c01, w.c11, w.c20, w.c21, w.c30};       /* 0x18..0x21 */
    for (int i = 0; i < 5; i++) {
        d[0x18 - 0x10 + 2 * i] = (uint8_t)(tw(c16[i], 16) >> 8);
        d[0x19 - 0x10 + 2 * i] = (uint8_t)tw(c16[i], 16);
    }
    d[0x22 - 0x10] = (uint8_t)(c31 >> 4);                         /* c31[11:4] */
    d[0x23 - 0x10] = (uint8_t)((c31 & 0xF) << 4 | c40 >> 8);      /* c31[3:0] | c40[11:8] */
    d[0x24 - 0x10] = (uint8_t)c40;

    spl07_coef_t c;
    spl07_parse_coef(d, &c);
    assert(c.c0 == w.c0 && c.c1 == w.c1 && c.c00 == w.c00 && c.c10 == w.c10);
    assert(c.c01 == w.c01 && c.c11 == w.c11 && c.c20 == w.c20 && c.c21 == w.c21);
    assert(c.c30 == w.c30 && c.c31 == w.c31 && c.c40 == w.c40);

    /* 24-bit two's complement results. */
    const uint8_t neg[3] = {0xFF, 0xFF, 0xFE}, pos[3] = {0x01, 0x02, 0x03};
    assert(spl07_raw24(neg) == -2);
    assert(spl07_raw24(pos) == 0x010203);

    /* Scale factors (datasheet Table 4) — note the drop at 16×. */
    assert(spl07_scale(0) == 524288 && spl07_scale(3) == 7864320);
    assert(spl07_scale(4) == 253952 && spl07_scale(7) == 2088960);
    assert(spl07_scale(8) == 0);

    /* Compensation = the §4.6 polynomial, expanded term by term here. */
    int32_t traw = -262144, praw = -3932160;   /* Traw_sc = -0.5, Praw_sc = -0.5 at 1×/8× */
    double t, p;
    assert(spl07_compensate(&c, traw, spl07_scale(0), praw, spl07_scale(3), &t, &p));
    double ts = -0.5, ps = -0.5;
    double pe = w.c00 + w.c10 * ps + w.c20 * ps * ps + w.c30 * ps * ps * ps +
                w.c40 * ps * ps * ps * ps +
                ts * (w.c01 + w.c11 * ps + w.c21 * ps * ps + w.c31 * ps * ps * ps);
    assert(fabs(t - (w.c0 * 0.5 + w.c1 * ts)) < 1e-9);
    assert(fabs(p - pe) < 1e-6);
    assert(!spl07_compensate(&c, traw, 0, praw, spl07_scale(3), &t, &p));

    printf("test_spl07_comp: OK (T=%.2f C, p=%.1f Pa)\n", t, p);
    return 0;
}
