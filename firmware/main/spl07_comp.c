/* spl07_comp.c — see spl07_comp.h. */
#include "spl07_comp.h"

static int32_t sext(uint32_t v, int bits) {
    uint32_t sign = 1u << (bits - 1);
    return (int32_t)((v ^ sign) - sign);
}

void spl07_parse_coef(const uint8_t d[SPL07_COEF_LEN], spl07_coef_t *c) {
    /* Offsets relative to 0x10; layout from the register table (0x10..0x24). */
    c->c0  = sext((uint32_t)d[0] << 4 | d[1] >> 4, 12);
    c->c1  = sext((uint32_t)(d[1] & 0x0F) << 8 | d[2], 12);
    c->c00 = sext((uint32_t)d[3] << 12 | (uint32_t)d[4] << 4 | d[5] >> 4, 20);
    c->c10 = sext((uint32_t)(d[5] & 0x0F) << 16 | (uint32_t)d[6] << 8 | d[7], 20);
    c->c01 = sext((uint32_t)d[8] << 8 | d[9], 16);
    c->c11 = sext((uint32_t)d[10] << 8 | d[11], 16);
    c->c20 = sext((uint32_t)d[12] << 8 | d[13], 16);
    c->c21 = sext((uint32_t)d[14] << 8 | d[15], 16);
    c->c30 = sext((uint32_t)d[16] << 8 | d[17], 16);
    c->c31 = sext((uint32_t)d[18] << 4 | d[19] >> 4, 12);
    c->c40 = sext((uint32_t)(d[19] & 0x0F) << 8 | d[20], 12);
}

int32_t spl07_scale(uint8_t prc) {
    static const int32_t K[8] = {524288, 1572864, 3670016, 7864320,
                                 253952, 516096,  1040384, 2088960};
    return prc < 8 ? K[prc] : 0;
}

bool spl07_compensate(const spl07_coef_t *c, int32_t t_raw, int32_t kt, int32_t p_raw,
                      int32_t kp, double *t_c, double *p_pa) {
    if (kt == 0 || kp == 0)
        return false;
    double t = (double)t_raw / kt;
    double p = (double)p_raw / kp;
    *t_c = c->c0 * 0.5 + c->c1 * t;
    *p_pa = c->c00 + p * (c->c10 + p * (c->c20 + p * (c->c30 + p * c->c40))) +
            t * (c->c01 + p * (c->c11 + p * (c->c21 + p * c->c31)));
    return true;
}
