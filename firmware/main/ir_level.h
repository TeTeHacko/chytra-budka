/* ir_level.h — the ir_level knob (percent) → IR LEDC duty (#186).
 *
 * Pure (no IDF), so firmware/tests/native checks the clamp and rounding.
 * The IR channel is 8-bit LEDC: 100 % = 255 = the old fixed full power,
 * so the default changes nothing on upgrade. Out-of-range values clamp to
 * 1..100 — the knob never turns IR off (ir_led_enabled does that). */
#pragma once

#include <stdint.h>

#define IR_LEVEL_MIN 1
#define IR_LEVEL_MAX 100
#define IR_LEVEL_DEF 100

static inline int ir_level_clamp(int pct) {
    return pct < IR_LEVEL_MIN ? IR_LEVEL_MIN : pct > IR_LEVEL_MAX ? IR_LEVEL_MAX : pct;
}

/* Rounded to nearest: 1 % → 3, 50 % → 128, 100 % → 255. */
static inline uint8_t ir_level_duty(int pct) {
    return (uint8_t)((ir_level_clamp(pct) * 255 + 50) / 100);
}
