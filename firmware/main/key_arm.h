/* key_arm.h — a key counts only after it has read released for arm_us since
 * boot (main.cpp boot_button_task). A key already low at power-up — a hand or
 * a wire on the bench button while the XIAO is plugged in — must not become
 * the 10 s factory-reset hold: the bench wiped itself three times on
 * 2026-11-07 that way. One high sample from a chattering wire must not arm it
 * either (review of 7f74aa1). Header-only: tests/native/test_key_arm.c. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t rel_since_us;   /* released since, -1 while low */
    bool    armed;
    bool    was_low;        /* read low before arming (held at boot) */
} key_arm_t;

static inline void key_arm_init(key_arm_t *k, bool armed) {
    k->rel_since_us = -1;
    k->armed = armed;   /* true for a key that isn't mapped */
    k->was_low = false;
}

/* One poll: low = the raw key level. Returns the level that counts (false
 * until armed). */
static inline bool key_arm_step(key_arm_t *k, bool low, int64_t now_us, int64_t arm_us) {
    if (!k->armed) {
        if (low) {
            k->rel_since_us = -1;
            k->was_low = true;
        } else if (k->rel_since_us < 0) {
            k->rel_since_us = now_us;
        }
        k->armed = k->rel_since_us >= 0 && now_us - k->rel_since_us >= arm_us;
    }
    return k->armed && low;
}
