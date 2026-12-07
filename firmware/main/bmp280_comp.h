/* bmp280_comp.h — Bosch BMP280/BME280 calibration + compensation, pure C.
 *
 * No ESP deps, so the math is unit-tested on the host
 * (tests/native/test_bmp280_comp.c, datasheet §8.1 vector). The bus side
 * lives in bmp388.c, which detects the chip and picks this path. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BMP280_CALIB_LEN 24   /* 0x88..0x9F: dig_T1..dig_P9, little-endian */

typedef struct {
    uint16_t t1;
    int16_t  t2, t3;
    uint16_t p1;
    int16_t  p2, p3, p4, p5, p6, p7, p8, p9;
} bmp280_calib_t;

void bmp280_parse_calib(const uint8_t d[BMP280_CALIB_LEN], bmp280_calib_t *c);

/* 20-bit raw ADC from the msb/lsb/xlsb register triplet. */
static inline int32_t bmp280_raw20(const uint8_t *d) {
    return (int32_t)((uint32_t)d[0] << 12 | (uint32_t)d[1] << 4 | d[2] >> 4);
}

/* Double-precision formulas from the datasheet (§8.1). false when the
 * conversion is not usable (skipped / not ready reads 0x80000, or a
 * zero divisor from an all-zero calibration). */
bool bmp280_compensate(const bmp280_calib_t *c, int32_t adc_t, int32_t adc_p,
                       double *t_c, double *p_pa);

#ifdef __cplusplus
}
#endif
