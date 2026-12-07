/* pinio: the expander providers against emulated chips (TCA9534 per TI
 * SCPS151 §8.6, PCF8574). Covers the PINMAP_V2 §10 items "a wrong xpK_type
 * writes nothing", "absent = 3 failures", "readback self-heal after an
 * expander-only reset" and the PCF quasi-bidirectional rules. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "pinio.h"

static int n_checks;
#define CHECK(c) do { assert(c); n_checks++; } while (0)

typedef enum { CHIP_NONE, CHIP_TCA, CHIP_PCF } chip_t;

typedef struct {
    chip_t  chip;
    uint8_t tca_ptr, tca_out, tca_pol, tca_cfg, pins_in;   /* pins_in: external levels */
    uint8_t pcf_latch;
    int     writes, reads;
    bool    flaky;         /* every transfer fails */
    uint8_t watch_low;     /* pins that must never be DRIVEN high (#213 relay rails) */
    uint8_t glitch_hi;     /* watched pins seen driven high after some write */
} emu_t;

static void emu_por(emu_t *e) {   /* chip power-on reset */
    e->tca_ptr = 0;
    e->tca_out = 0xFF;
    e->tca_pol = 0x00;
    e->tca_cfg = 0xFF;
    e->pcf_latch = 0xFF;
}

static int e_probe(void *c, uint8_t a) {
    emu_t *e = c;
    (void)a;
    return (e->chip == CHIP_NONE || e->flaky) ? -1 : 0;
}

static int e_write(void *c, uint8_t a, const uint8_t *buf, size_t n) {
    emu_t *e = c;
    (void)a;
    if (e->chip == CHIP_NONE || e->flaky) return -1;
    e->writes++;
    if (e->chip == CHIP_PCF) {
        e->pcf_latch = buf[n - 1];
        return 0;
    }
    e->tca_ptr = buf[0] & 3;
    if (n > 1) {
        if (e->tca_ptr == 1) e->tca_out = buf[1];
        if (e->tca_ptr == 2) e->tca_pol = buf[1];
        if (e->tca_ptr == 3) e->tca_cfg = buf[1];
    }
    e->glitch_hi |= (uint8_t)(~e->tca_cfg & e->tca_out & e->watch_low);
    return 0;
}

static int e_read(void *c, uint8_t a, uint8_t *buf, size_t n) {
    emu_t *e = c;
    (void)a;
    (void)n;
    if (e->chip == CHIP_NONE || e->flaky) return -1;
    e->reads++;
    if (e->chip == CHIP_PCF) {
        /* a pin reads low when the latch drives it low, else its level */
        buf[0] = e->pcf_latch & e->pins_in;
        return 0;
    }
    /* A real TCA9534 ACKs a bare read at power-on too (rev4.3 U8, #57). */
    uint8_t in = (uint8_t)((e->tca_out & ~e->tca_cfg) | (e->pins_in & e->tca_cfg));
    buf[0] = e->tca_ptr == 0 ? in : e->tca_ptr == 1 ? e->tca_out : e->tca_ptr == 2 ? e->tca_pol : e->tca_ptr == 3 ? e->tca_cfg : 0;
    return 0;
}

static pio_bus_t bus(emu_t *e) { return (pio_bus_t){e_probe, e_write, e_read, e}; }

static void test_tca_roundtrip(void) {
    emu_t e = {.chip = CHIP_TCA, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    pio_xp_t x = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0x70, .in_mask = 0x01};
    CHECK(pio_probe(&x, &b) == XS_OK);                     /* POLARITY = 0x00 */
    CHECK(e.tca_out == 0xFF && e.tca_cfg == 0xFF && e.tca_ptr == 3);   /* nothing driven */
    x.out = 0x10;                                           /* pump on P4, P5/P6 off */
    CHECK(pio_apply(&x, &b) == 0);
    CHECK(e.tca_cfg == (uint8_t)~0x70 && (e.tca_out & 0x70) == 0x10);
    CHECK(e.tca_ptr == 3);                                  /* left at CONFIG */
    e.pins_in = 0xFE;                                       /* reed on P0 closes */
    CHECK(pio_read_inputs(&x, &b) == 0 && (x.in & 1) == 0 && e.tca_ptr == 3);
    /* ESP reset, chip kept power: a bare read ACKs with CONFIG = RTC copy */
    pio_xp_t y = {.type = XP_TCA9534, .addr = 0x20, .rtc_cfg = x.rtc_cfg, .rtc_valid = true};
    int w = e.writes;
    CHECK(pio_probe(&y, &b) == XS_OK && e.writes == w);
    /* ... without a valid RTC copy: identified by POLARITY, the outputs and
     * direction stay as they were until pio_apply */
    pio_xp_t z = {.type = XP_TCA9534, .addr = 0x20};
    uint8_t cfg0 = e.tca_cfg, out0 = e.tca_out;
    CHECK(pio_probe(&z, &b) == XS_OK && e.tca_cfg == cfg0 && e.tca_out == out0);
    CHECK(e.tca_ptr == 3);
    /* POLARITY not at its reset value → not proven, nothing driven */
    e.tca_pol = 0x01;
    pio_xp_t q = {.type = XP_TCA9534, .addr = 0x20};
    CHECK(pio_probe(&q, &b) == XS_MISMATCH && pio_apply(&q, &b) != 0);
    CHECK(e.tca_cfg == cfg0 && e.tca_out == out0);
}

static void test_wrong_type(void) {
    /* configured TCA9534, the chip is a PCF8574 (relay board, active low):
     * the POLARITY command byte reads back as the port → mismatch, the port
     * is put back to its power-on 0xFF, nothing else written */
    emu_t e = {.chip = CHIP_PCF, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    pio_xp_t x = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0xFF, .out = 0};
    CHECK(pio_probe(&x, &b) == XS_MISMATCH);
    CHECK(pio_apply(&x, &b) != 0 && pio_heal(&x, &b) < 0 && pio_read_inputs(&x, &b) < 0);
    CHECK(e.writes == 2 && e.pcf_latch == 0xFF);
    /* configured PCF8574, the chip is a TCA9534: can't be told apart read-only,
     * but a PCF port write is a 1-byte transfer = only a pointer to a
     * TCA9534, so its outputs and direction never change */
    emu_t t = {.chip = CHIP_TCA, .pins_in = 0xFF};
    emu_por(&t);
    pio_bus_t bt = bus(&t);
    pio_xp_t p = {.type = XP_PCF8574, .addr = 0x20, .out_mask = 0x0F};
    CHECK(pio_probe(&p, &bt) == XS_OK && t.writes == 0);
    CHECK(pio_apply(&p, &bt) == 0 && t.tca_out == 0xFF && t.tca_cfg == 0xFF);
}

static void test_pcf(void) {
    emu_t e = {.chip = CHIP_PCF, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    pio_xp_t x = {.type = XP_PCF8574, .addr = 0x21, .out_mask = 0x0F, .in_mask = 0x10};
    CHECK(pio_probe(&x, &b) == XS_OK && e.writes == 0);
    x.out = 0x0E;                                   /* P0 low (relay on, inv), P1–P3 high */
    int r0 = e.reads;
    CHECK(pio_apply(&x, &b) == 0);
    CHECK(e.pcf_latch == (uint8_t)(0x0E | 0xF0));   /* inputs + unused kept high */
    CHECK(e.reads == r0 + 1);                        /* inputs read right after the write */
    e.pins_in = 0xEF;                                /* P4 input goes low */
    CHECK(pio_read_inputs(&x, &b) == 0 && !(x.in & 0x10));
    CHECK(pio_heal(&x, &b) == 0);                    /* an input changing is not a mismatch */
}

static void test_heal_and_absent(void) {
    emu_t e = {.chip = CHIP_TCA, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    pio_xp_t x = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0x80, .out = 0x80};
    CHECK(pio_probe(&x, &b) == XS_OK && pio_apply(&x, &b) == 0);
    CHECK(pio_heal(&x, &b) == 0);
    emu_por(&e);                                    /* SYS dip resets the expander alone */
    CHECK(pio_heal(&x, &b) == 1);                   /* noticed + re-applied */
    CHECK(e.tca_cfg == (uint8_t)~0x80 && (e.tca_out & 0x80));
    /* one failure is not absence, three in a row are */
    e.flaky = true;
    CHECK(pio_heal(&x, &b) < 0 && x.st == XS_OK);
    CHECK(pio_heal(&x, &b) < 0 && x.st == XS_OK);
    CHECK(pio_heal(&x, &b) < 0 && x.st == XS_ABSENT);
    e.flaky = false;
    pio_xp_t n = {.type = XP_TCA9534, .addr = 0x27};
    emu_t none = {.chip = CHIP_NONE};
    pio_bus_t bn = bus(&none);
    CHECK(pio_probe(&n, &bn) == XS_UNKNOWN);
    CHECK(pio_probe(&n, &bn) == XS_UNKNOWN);
    CHECK(pio_probe(&n, &bn) == XS_ABSENT);
    pio_xp_t off = {.type = XP_NONE};
    CHECK(pio_probe(&off, &bn) == XS_NONE);
}

/* #213: a relay rail is an output wanted LOW ("rail on" with inv = target
 * ON). The TCA9534 powers up OUT = 0xFF, CONFIG = 0xFF (inputs): switching
 * CONFIG to output before OUT is written would drive the pin HIGH for one
 * transfer — a short cut of the target. OUT must go first. */
static void test_tca_no_high_glitch_on_init(void) {
    emu_t e = {.chip = CHIP_TCA, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    pio_xp_t x = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0x7F, .out = 0x00};
    e.watch_low = 0x7F;
    CHECK(pio_probe(&x, &b) == XS_OK);
    CHECK(pio_apply(&x, &b) == 0);
    CHECK(e.glitch_hi == 0);                                /* never driven high */
    CHECK(e.tca_cfg == 0x80 && (e.tca_out & 0x7F) == 0);    /* outputs, LOW */
    /* an ESP reset with the expander still powered and a pin cut (driven
     * high): the first apply of the new boot brings it back LOW */
    e.tca_out |= 0x02;
    pio_xp_t y = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0x7F, .out = 0x00,
                  .rtc_cfg = 0x80, .rtc_valid = true};
    CHECK(pio_probe(&y, &b) == XS_OK);
    CHECK(pio_apply(&y, &b) == 0);
    CHECK((e.tca_out & 0x7F) == 0);
}

/* #182 rev4.4: chg_ce on P6 = the Q6 gate, HIGH = charging ON. From the
 * TCA power-on state (OUT 0xFF, CONFIG 0xFF) the pin layer's first apply
 * (chg_ce wanted LOW, the boot level) must never drive P6 high, not even for
 * one transfer; on → off then reaches LOW, and an ESP reset with the TCA
 * still powered and P6 left HIGH comes back LOW on the first apply. */
static void test_chg_ce_starts_low(void) {
    emu_t e = {.chip = CHIP_TCA, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    pio_xp_t x = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0xC0, .out = 0x80};   /* P7 rail on */
    e.watch_low = 0x40;
    CHECK(pio_probe(&x, &b) == XS_OK);
    CHECK(pio_apply(&x, &b) == 0);
    CHECK(e.glitch_hi == 0);
    CHECK(!(e.tca_cfg & 0x40) && !(e.tca_out & 0x40));     /* P6 output, LOW */
    x.out |= 0x40;                                          /* policy: charge */
    CHECK(pio_apply(&x, &b) == 0 && (e.tca_out & 0x40));
    x.out &= (uint8_t)~0x40;                                /* OVP / no cell */
    CHECK(pio_apply(&x, &b) == 0 && !(e.tca_out & 0x40));
    e.tca_out |= 0x40;                                      /* ESP reset, P6 left HIGH */
    pio_xp_t y = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0xC0, .out = 0x80,
                  .rtc_cfg = (uint8_t)~0xC0, .rtc_valid = true};
    CHECK(pio_probe(&y, &b) == XS_OK);
    CHECK(pio_apply(&y, &b) == 0 && !(e.tca_out & 0x40));
}

/* #226: TCA9534 pins nothing is mapped on are driven LOW (outputs) instead
 * of floating — the chip has no pull-ups. Mapped outputs/inputs keep their
 * roles; heal puts a parked pin back; a PCF8574 ignores the park mask. */
static void test_tca_parks_unused_low(void) {
    emu_t e = {.chip = CHIP_TCA, .pins_in = 0xFF};
    emu_por(&e);
    pio_bus_t b = bus(&e);
    /* rev4: x17 = power.1 (P7, on), P0..P6 unmapped */
    pio_xp_t x = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0x80, .out = 0x80,
                  .park_mask = 0x7F};
    CHECK(pio_probe(&x, &b) == XS_OK);
    CHECK(pio_apply(&x, &b) == 0);
    CHECK(e.tca_cfg == 0x00);                     /* every pin an output */
    CHECK(e.tca_out == 0x80);                     /* P7 on, P0..P6 LOW */
    /* an input wins over a stale park bit: x10 = reed */
    pio_xp_t y = {.type = XP_TCA9534, .addr = 0x20, .out_mask = 0x80, .in_mask = 0x01,
                  .out = 0x80, .park_mask = 0x7F};
    CHECK(pio_probe(&y, &b) == XS_OK && pio_apply(&y, &b) == 0);
    CHECK(e.tca_cfg == 0x01 && (e.tca_out & 0x7E) == 0);
    /* heal: a parked pin found HIGH (expander reset → OUT 0xFF, CFG 0xFF) */
    CHECK(pio_heal(&x, &b) == 1);                 /* cfg was y's: re-applied */
    CHECK(pio_heal(&x, &b) == 0);                 /* now matches */
    e.tca_out |= 0x04;
    CHECK(pio_heal(&x, &b) == 1 && (e.tca_out & 0x7F) == 0);
    emu_por(&e);
    CHECK(pio_heal(&x, &b) == 1 && e.tca_cfg == 0x00 && e.tca_out == 0x80);
    /* PCF8574: park ignored — unused pins stay quasi-high (written 1) */
    emu_t p = {.chip = CHIP_PCF, .pins_in = 0xFF};
    emu_por(&p);
    pio_bus_t bp = bus(&p);
    pio_xp_t z = {.type = XP_PCF8574, .addr = 0x21, .out_mask = 0x01, .out = 0x00,
                  .park_mask = 0xFE};
    CHECK(pio_probe(&z, &bp) == XS_OK && pio_apply(&z, &bp) == 0);
    CHECK(p.pcf_latch == 0xFE);
}

int main(void) {
    test_tca_no_high_glitch_on_init();
    test_tca_parks_unused_low();
    test_chg_ce_starts_low();
    test_tca_roundtrip();
    test_wrong_type();
    test_pcf();
    test_heal_and_absent();
    printf("test_pinio: OK (%d checks)\n", n_checks);
    return 0;
}
