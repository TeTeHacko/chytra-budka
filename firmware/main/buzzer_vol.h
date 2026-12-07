/* buzzer_vol.h — the `buzzer_vol` knob (0–100 %) → LEDC duty (#216). Pure:
 * tests/native/test_buzzer_vol.c.
 *
 * A passive piezo driven by a square wave of duty d sounds with the
 * fundamental's amplitude ∝ sin(π·d): loudest at 50 %, nothing at 0. So the
 * duty for a wanted relative amplitude a = vol/100 is asin(a)/π — linear in
 * amplitude (≈ 20·log10(a) dB), which keeps the low steps audible where a
 * linear duty would bunch all the change near 50 %. 100 = 50 % = today's
 * sound; 0 = muted. An active buzzer (DC-on) can only be on or muted. */
#pragma once

#include <math.h>
#include <stdint.h>

static inline int buzzer_vol_clamp(long v) { return v < 0 ? 0 : v > 100 ? 100 : (int)v; }

/* duty for a tone note; half = the 50 % duty of the timer resolution */
static inline uint32_t buzzer_tone_duty(long vol, uint32_t half) {
    int v = buzzer_vol_clamp(vol);
    if (v == 0) return 0;
    if (v == 100) return half;
    double d = asin(v / 100.0) / M_PI;   /* 0 … 0.5 */
    uint32_t duty = (uint32_t)lround(d * 2.0 * half);
    return duty ? duty : 1;   /* any non-zero volume makes a sound */
}

/* duty for an active (self-drive) buzzer: full on, or muted at 0 */
static inline uint32_t buzzer_active_duty(long vol, uint32_t full) {
    return buzzer_vol_clamp(vol) == 0 ? 0 : full;
}
