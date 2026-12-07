/* pinio.h — expander providers for the pin layer (PINMAP_V2 §3.2, §3.5):
 * TCA9534 and PCF8574/PCF8574A, behind an injected I²C bus so the protocol
 * rules are host-tested against emulated chips (tests/native/test_pinio.c).
 * The ESP side (pins.c) supplies the bus, the task, the RTC memory and the
 * GPIO provider.
 *
 * Rules this file keeps:
 * - A WRONG TYPE IS NEVER DRIVEN. A TCA9534 this firmware already used (ESP
 *   reset, chip kept power) is proven read-only: a bare read returns CONFIG,
 *   which matches the value kept in RTC memory. Otherwise a declared TCA9534
 *   is identified by POLARITY (0x02) = 0x00: one command byte, then a read.
 *   A PCF8574 there latches that byte (its pins dip low for one transfer),
 *   reads it back ≠ 0x00 → XS_MISMATCH, and is written back to its
 *   power-on 0xFF. A declared PCF8574 gets no command byte. (The old rule
 *   "a TCA9534 NACKs a bare read after power-on" was emulator-only; the real
 *   rev4.3 U8 ACKs it, #57.)
 * - PCF8574 is quasi-bidirectional: input bits are written 1 on every port
 *   write, and the inputs are read right after each write (a write clears
 *   ~INT, an edge would be lost otherwise).
 * - TCA9534: OUT is written before CONFIG (an output starts at its level),
 *   and the register pointer is left at CONFIG after every transaction (the
 *   read-only proof above relies on it).
 * - "Absent" = 3 bus failures in a row; one timeout on a busy bus is not.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pinmap.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int (*probe)(void *ctx, uint8_t addr);                               /* addr-only: 0 = ACK */
    int (*write)(void *ctx, uint8_t addr, const uint8_t *buf, size_t n); /* 0 = ok */
    int (*read)(void *ctx, uint8_t addr, uint8_t *buf, size_t n);        /* 0 = ok */
    void *ctx;
} pio_bus_t;

typedef enum {
    XS_NONE = 0,    /* not configured */
    XS_UNKNOWN,     /* configured, not proven yet (retrying) */
    XS_OK,
    XS_ABSENT,      /* 3 failures in a row; still retried */
    XS_MISMATCH,    /* answers, but not as the configured type: never written */
} pio_state_t;

#define PIO_ABSENT_AFTER 3

typedef struct {
    pm_xp_type_t type;
    uint8_t      addr;
    uint8_t      out_mask;   /* pins driven as outputs (mapped output kinds) */
    uint8_t      in_mask;    /* pins read as inputs */
    /* TCA9534 only (#226): pins nothing is mapped on, driven LOW as outputs
     * instead of floating (the TCA9534 has no pull-ups — leakage, and ~INT
     * chatter with JP4 bridged). Ignored on a PCF8574 (its quasi-high is a
     * weak pull-up already). Map a function there and the pin is released. */
    uint8_t      park_mask;
    uint8_t      out;        /* wanted PHYSICAL levels of the output pins */
    uint8_t      in;         /* cached PHYSICAL input levels (pin_in reads only this) */
    uint8_t      fails;
    pio_state_t  st;
    /* TCA9534: the CONFIG value last written by this firmware, kept in RTC
     * memory across an ESP reset (valid = the RTC magic was intact). */
    uint8_t      rtc_cfg;
    bool         rtc_valid;
} pio_xp_t;

/* Prove the type; XS_OK only when proven. Writes at most a command byte
 * (declared TCA9534 without an RTC proof, see above). */
pio_state_t pio_probe(pio_xp_t *x, const pio_bus_t *b);

/* Write the wanted state (outputs + direction), read the inputs. Only when
 * XS_OK. Returns 0 on success. Updates rtc_cfg for the caller to persist. */
int pio_apply(pio_xp_t *x, const pio_bus_t *b);

/* Refresh the input cache (one read; TCA: pointer → IN, read, pointer back
 * to CONFIG). Only when XS_OK. */
int pio_read_inputs(pio_xp_t *x, const pio_bus_t *b);

/* Readback self-heal (§3.5 rule 3): compare the chip with the wanted state
 * (TCA: OUT + CONFIG; PCF: the output bits of the port) and re-apply on a
 * mismatch. Returns 1 when it re-applied, 0 when it matched, <0 on error. */
int pio_heal(pio_xp_t *x, const pio_bus_t *b);

/* Physical level for a logical "on" with the slot's polarity. */
static inline bool pio_level(bool on, bool inv) { return on != inv; }

#ifdef __cplusplus
}
#endif
