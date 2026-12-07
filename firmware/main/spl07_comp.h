/* spl07_comp.h — SPL07-003 / DPS310-family coefficient parsing + compensation,
 * pure C.
 *
 * The Tokmas "BMP388" on the rev4 board (LCSC C54582187) has the Bosch
 * pinout but this register map (REV4_PORT.md §6). No ESP deps, so the math
 * is unit-tested on the host (tests/native/test_spl07_comp.c). The bus side
 * lives in spl07.c. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPL07_COEF_REG 0x10
#define SPL07_COEF_LEN 21   /* 0x10..0x24 */

typedef struct {
    int32_t c0, c1;                     /* 12 bit */
    int32_t c00, c10;                   /* 20 bit */
    int32_t c01, c11, c20, c21, c30;    /* 16 bit */
    int32_t c31, c40;                   /* 12 bit */
} spl07_coef_t;

void spl07_parse_coef(const uint8_t d[SPL07_COEF_LEN], spl07_coef_t *c);

/* 24-bit two's-complement result from the B2/B1/B0 register triplet. */
static inline int32_t spl07_raw24(const uint8_t *d) {
    int32_t v = (int32_t)((uint32_t)d[0] << 16 | (uint32_t)d[1] << 8 | d[2]);
    return (v & 0x800000) ? v - 0x1000000 : v;
}

/* Scale factor kP/kT for an oversampling code PRC 0..7 (1×..128×);
 * 0 for a reserved code. */
int32_t spl07_scale(uint8_t prc);

/* Datasheet §4.6 formulas. t_raw/p_raw are the 24-bit results, kt/kp the
 * scale factors for the precision they were measured at. false when a
 * scale factor is 0. */
bool spl07_compensate(const spl07_coef_t *c, int32_t t_raw, int32_t kt, int32_t p_raw,
                      int32_t kp, double *t_c, double *p_pa);

#ifdef __cplusplus
}
#endif
