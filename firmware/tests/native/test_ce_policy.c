/* ce_policy.h — rev4.4 /CE via TCA9534 P6 and the Q6 inverter (#182).
 * The OUTPUT-before-CONFIG rule lives in the pin layer now and is tested
 * there (test_pinio: test_tca_no_high_glitch_on_init, test_chg_ce_starts_low);
 * the pin-map rules for `chg_ce` in test_pinmap. */
#include <assert.h>
#include <stdio.h>

#include "ce_policy.h"

int main(void) {
    /* the plan: P6 and EN_CHG together, a fault wins */
    ce_plan_t p;
    p = ce_plan(false, false); assert(!p.p6_high && !p.en_chg);
    p = ce_plan(true, false);  assert(p.p6_high && p.en_chg);
    p = ce_plan(true, true);   assert(!p.p6_high && !p.en_chg);
    p = ce_plan(false, true);  assert(!p.p6_high && !p.en_chg);

    /* the order: EN_CHG is the last switch either way — off clears EN_CHG
     * before P6, on raises P6 before EN_CHG */
    ce_step_t s[2];
    ce_sequence(false, s); assert(s[0] == CE_STEP_EN_CHG && s[1] == CE_STEP_P6);
    ce_sequence(true, s);  assert(s[0] == CE_STEP_P6 && s[1] == CE_STEP_EN_CHG);

    /* model of the two gates through every step: turning off, EN_CHG is 0
     * from the first write on (JP8 cut: the only gate); turning on, EN_CHG
     * is never 1 while P6 is still low */
    for (int from = 0; from <= 1; from++)
        for (int to = 0; to <= 1; to++) {
            bool p6 = from, en = from;
            ce_sequence(to, s);
            for (int i = 0; i < 2; i++) {
                if (s[i] == CE_STEP_P6) p6 = to; else en = to;
                if (!to) assert(!en);
                if (to && en) assert(p6);
            }
            assert(p6 == (bool)to && en == (bool)to);
        }

    printf("test_ce_policy: OK\n");
    return 0;
}
