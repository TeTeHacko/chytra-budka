/* bmp280_comp.c — see bmp280_comp.h. */
#include "bmp280_comp.h"

static uint16_t u16le(const uint8_t *d) { return (uint16_t)(d[1] << 8 | d[0]); }
static int16_t  s16le(const uint8_t *d) { return (int16_t)u16le(d); }

void bmp280_parse_calib(const uint8_t d[BMP280_CALIB_LEN], bmp280_calib_t *c) {
    c->t1 = u16le(&d[0]);
    c->t2 = s16le(&d[2]);
    c->t3 = s16le(&d[4]);
    c->p1 = u16le(&d[6]);
    c->p2 = s16le(&d[8]);
    c->p3 = s16le(&d[10]);
    c->p4 = s16le(&d[12]);
    c->p5 = s16le(&d[14]);
    c->p6 = s16le(&d[16]);
    c->p7 = s16le(&d[18]);
    c->p8 = s16le(&d[20]);
    c->p9 = s16le(&d[22]);
}

bool bmp280_compensate(const bmp280_calib_t *c, int32_t adc_t, int32_t adc_p,
                       double *t_c, double *p_pa) {
    if (adc_t == 0x80000 || adc_p == 0x80000)
        return false;

    double v1 = ((double)adc_t / 16384.0 - (double)c->t1 / 1024.0) * (double)c->t2;
    double v2 = (double)adc_t / 131072.0 - (double)c->t1 / 8192.0;
    v2 = v2 * v2 * (double)c->t3;
    double t_fine = v1 + v2;

    v1 = t_fine / 2.0 - 64000.0;
    v2 = v1 * v1 * (double)c->p6 / 32768.0;
    v2 = v2 + v1 * (double)c->p5 * 2.0;
    v2 = v2 / 4.0 + (double)c->p4 * 65536.0;
    v1 = ((double)c->p3 * v1 * v1 / 524288.0 + (double)c->p2 * v1) / 524288.0;
    v1 = (1.0 + v1 / 32768.0) * (double)c->p1;
    if (v1 == 0.0)
        return false;
    double p = 1048576.0 - (double)adc_p;
    p = (p - v2 / 4096.0) * 6250.0 / v1;
    v1 = (double)c->p9 * p * p / 2147483648.0;
    v2 = p * (double)c->p8 / 32768.0;
    p = p + (v1 + v2 + (double)c->p7) / 16.0;

    *t_c = t_fine / 5120.0;
    *p_pa = p;
    return true;
}
