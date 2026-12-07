/* pinio.c — TCA9534 / PCF8574 providers. See pinio.h. */
#include "pinio.h"

#define TCA_IN  0x00
#define TCA_OUT 0x01
#define TCA_POL 0x02
#define TCA_CFG 0x03   /* 1 = input */

static bool is_pcf(pm_xp_type_t t) { return t == XP_PCF8574 || t == XP_PCF8574A; }

/* Bus result bookkeeping: 3 failures in a row = absent. */
static int track(pio_xp_t *x, int r) {
    if (r == 0) {
        x->fails = 0;
        return 0;
    }
    if (++x->fails >= PIO_ABSENT_AFTER) x->st = XS_ABSENT;
    return -1;
}

pio_state_t pio_probe(pio_xp_t *x, const pio_bus_t *b) {
    if (x->type == XP_NONE) return x->st = XS_NONE;
    if (b->probe(b->ctx, x->addr) != 0) {
        (void)track(x, -1);
        if (x->st != XS_ABSENT) x->st = XS_UNKNOWN;
        return x->st;
    }
    x->fails = 0;
    uint8_t v = 0;
    int r = b->read(b->ctx, x->addr, &v, 1);
    if (is_pcf(x->type)) {
        /* A PCF8574 always ACKs a read: a failure here is the bus, retried. */
        if (r != 0) return x->st = XS_UNKNOWN;
        x->in = v;
        return x->st = XS_OK;
    }
    /* TCA9534 we already used: the pointer was left at CONFIG and the value
     * matches RTC memory — proven without a write. */
    if (r == 0 && x->rtc_valid && v == x->rtc_cfg) return x->st = XS_OK;
    /* Otherwise identify it by its registers. A real TCA9534 ACKs a bare read
     * at power-on (rev4.3 U8, 2026-11-06), so the bare read alone can't tell
     * it from a PCF8574. POLARITY (0x02) resets to 0x00 and this firmware
     * never writes it. A PCF8574 latches the command byte as its port and
     * reads it back (≠ 0x00); it is then put back to its power-on 0xFF
     * (to a TCA9534 that byte is only a pointer). Only a declared TCA9534
     * gets this one command byte. */
    uint8_t ptr = TCA_POL;
    if (b->write(b->ctx, x->addr, &ptr, 1) != 0) return x->st = XS_UNKNOWN;
    uint8_t pol = 0xAA;
    r = b->read(b->ctx, x->addr, &pol, 1);
    if (r == 0 && pol == 0x00) {
        ptr = TCA_CFG;
        (void)b->write(b->ctx, x->addr, &ptr, 1);   /* pointer back to CONFIG */
        return x->st = XS_OK;
    }
    /* Not proven: 0xFF undoes the byte a PCF8574 latched. A failed read is
     * the bus (retried); a definite non-zero answer is the wrong type. */
    ptr = 0xFF;
    (void)b->write(b->ctx, x->addr, &ptr, 1);
    return x->st = r != 0 ? XS_UNKNOWN : XS_MISMATCH;
}

int pio_apply(pio_xp_t *x, const pio_bus_t *b) {
    if (x->st != XS_OK) return -1;
    if (is_pcf(x->type)) {
        /* quasi-bidirectional: inputs and unused pins written high */
        uint8_t port = (uint8_t)((x->out & x->out_mask) | (uint8_t)~x->out_mask);
        if (track(x, b->write(b->ctx, x->addr, &port, 1))) return -1;
        return pio_read_inputs(x, b);   /* the write cleared ~INT */
    }
    uint8_t drive = (uint8_t)(x->out_mask | (x->park_mask & (uint8_t)~x->in_mask));
    uint8_t cfg = (uint8_t)~drive;
    /* outputs at their level, parked pins LOW, inputs 1 (don't care) */
    uint8_t w1[2] = {TCA_OUT, (uint8_t)((x->out & x->out_mask) | (uint8_t)~drive)};
    uint8_t w2[2] = {TCA_CFG, cfg};
    if (track(x, b->write(b->ctx, x->addr, w1, 2))) return -1;
    if (track(x, b->write(b->ctx, x->addr, w2, 2))) return -1;   /* pointer stays at CONFIG */
    x->rtc_cfg = cfg;
    x->rtc_valid = true;
    return x->in_mask ? pio_read_inputs(x, b) : 0;
}

int pio_read_inputs(pio_xp_t *x, const pio_bus_t *b) {
    if (x->st != XS_OK) return -1;
    uint8_t v;
    if (is_pcf(x->type)) {
        if (track(x, b->read(b->ctx, x->addr, &v, 1))) return -1;
        x->in = v;
        return 0;
    }
    uint8_t p = TCA_IN, back = TCA_CFG;
    if (track(x, b->write(b->ctx, x->addr, &p, 1))) return -1;
    int r = b->read(b->ctx, x->addr, &v, 1);
    (void)b->write(b->ctx, x->addr, &back, 1);   /* pointer back to CONFIG */
    if (track(x, r)) return -1;
    x->in = v;
    return 0;
}

int pio_heal(pio_xp_t *x, const pio_bus_t *b) {
    if (x->st != XS_OK) return -1;
    if (!x->out_mask && !x->in_mask && !x->park_mask) return 0;
    bool bad = false;
    if (is_pcf(x->type)) {
        uint8_t v;
        if (track(x, b->read(b->ctx, x->addr, &v, 1))) return -1;
        x->in = v;
        /* masked to the outputs: inputs follow their wiring */
        bad = ((v ^ x->out) & x->out_mask) != 0;
    } else {
        uint8_t p = TCA_OUT, out = 0, cfg = 0;
        if (track(x, b->write(b->ctx, x->addr, &p, 1))) return -1;
        if (track(x, b->read(b->ctx, x->addr, &out, 1))) return -1;
        p = TCA_CFG;
        if (track(x, b->write(b->ctx, x->addr, &p, 1))) return -1;
        if (track(x, b->read(b->ctx, x->addr, &cfg, 1))) return -1;
        uint8_t park = (uint8_t)(x->park_mask & (uint8_t)~x->in_mask);
        bad = cfg != (uint8_t)~(x->out_mask | park) || ((out ^ x->out) & x->out_mask) != 0 ||
              (out & park) != 0;
    }
    if (!bad) return 0;
    return pio_apply(x, b) == 0 ? 1 : -1;
}
