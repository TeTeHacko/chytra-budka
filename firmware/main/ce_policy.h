/* ce_policy.h — rev4.4: the BQ25798 /CE pin through TCA9534 P6 and an
 * inverter (#182; hw/rev4.4 64ba4cf, pre-order review 2 of 2026-11-14).
 *
 * Topology: U8 TCA9534 P6 → net CHG_EN → Q6 2N7002 gate (R36 100k to GND),
 * Q6 drain on BQ_CE. CE is pulled up from REGN through 10k + JP8 (bridged by
 * default) against R34 100k to GND.
 *
 *   P6 HIGH                → Q6 on  → CE low  → charging ON (if EN_CHG 1)
 *   P6 low / input / TCA
 *   unpowered or clamped   → Q6 off → CE high → charging OFF (JP8 bridged)
 *
 * Two gates, both always: P6 and EN_CHG (REG0F b5).
 *
 *   want     | P6          | EN_CHG
 *   ---------+-------------+-------
 *   off      | output LOW  | 0
 *   on       | output HIGH | 1
 *   fault    | output LOW  | 0      (OVP or anything that must stop now)
 *
 * Wiring: P6 is the pin-map function `chg_ce` — the `rev4.4` board preset maps
 * x16 = chg_ce (auto-detected by the TCA9534 at 0x21, board_detect_core.h;
 * expander pins only, refused where "released" would mean ON). The
 * pin layer owns the expander: it writes OUTPUT before CONFIG, so P6 never
 * becomes an output at the TCA's power-on HIGH (test_pinio
 * test_tca_no_high_glitch_on_init), and starts `chg_ce` LOW at every boot.
 * bq25798.c drives it from the same policy decision as EN_CHG, in the order
 * below, and drops it at once on an OVP (poll and IRQ path). A board without
 * `chg_ce` mapped (rev4.3, classic) is unchanged; a rev4.4 forced to
 * `board` = rev4 (no chg_ce) never charges — the fail-safe side.
 *
 * - JP8 cut: R34 holds CE low whatever P6 does (the rev4.3 behaviour), so
 *   EN_CHG 0 is the only "off" there — which is why "off" always clears it.
 * - JP8 can't be read: P6's input bit sees only the gate and R36 (always low).
 *
 * tests/native/test_ce_policy.c. */
#pragma once

#include <stdbool.h>

typedef struct {
    bool p6_high;   /* P6 as an output: HIGH = charge, LOW = no charge */
    bool en_chg;    /* REG0F bit 5 */
} ce_plan_t;

/* want_on = the charge policy's decision; fault = OVP or anything else that
 * must stop charging now. */
static inline ce_plan_t ce_plan(bool want_on, bool fault) {
    bool on = want_on && !fault;
    return (ce_plan_t){on, on};
}

typedef enum { CE_STEP_P6, CE_STEP_EN_CHG } ce_step_t;

/* The order of the two gate writes. Turning off: EN_CHG 0 first (the gate
 * every variant has, JP8 cut included), then P6 low. Turning on: P6 high
 * first, then EN_CHG 1 — so the BQ's own enable is the last switch either
 * way and a failed P6 write never leaves a half-on board that EN_CHG
 * didn't agree to. */
static inline void ce_sequence(bool on, ce_step_t s[2]) {
    s[0] = on ? CE_STEP_P6 : CE_STEP_EN_CHG;
    s[1] = on ? CE_STEP_EN_CHG : CE_STEP_P6;
}
