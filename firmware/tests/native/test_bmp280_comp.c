/* bmp280_comp: calibration parse + compensation against the worked
 * example in the BMP280 datasheet (§8.1 / Table 16). */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "bmp280_comp.h"

static void put16(uint8_t *d, int v) {
    d[0] = (uint8_t)(v & 0xFF);
    d[1] = (uint8_t)((v >> 8) & 0xFF);
}

int main(void) {
    static const int dig[12] = {27504, 26435, -1000, 36477, -10685, 3024,
                                2855,  140,   -7,    15500, -14600, 6000};
    uint8_t raw[BMP280_CALIB_LEN];
    for (int i = 0; i < 12; i++)
        put16(&raw[2 * i], dig[i]);
    bmp280_calib_t c;
    bmp280_parse_calib(raw, &c);
    assert(c.t1 == 27504 && c.t3 == -1000 && c.p1 == 36477 && c.p8 == -14600);

    double t, p;
    assert(bmp280_compensate(&c, 519888, 415148, &t, &p));
    assert(fabs(t - 25.08) < 0.01);
    assert(fabs(p - 100653.27) < 0.1);

    /* 20-bit assembly: msb<<12 | lsb<<4 | xlsb>>4 */
    const uint8_t d[3] = {0x7E, 0xED, 0x00};
    assert(bmp280_raw20(d) == 519888);

    /* skipped measurement / zero calibration */
    assert(!bmp280_compensate(&c, 0x80000, 415148, &t, &p));
    bmp280_calib_t z = {0};
    assert(!bmp280_compensate(&z, 519888, 415148, &t, &p));

    printf("test_bmp280_comp: OK (T=%.2f C, p=%.2f Pa)\n", t, p);
    return 0;
}
