/* buzzer_vol.h — the volume knob's duty curve (#216). */
#include <assert.h>
#include <stdio.h>

#include "buzzer_vol.h"

int main(void) {
    const uint32_t half = 512, full = 1024;   /* 10-bit LEDC */
    assert(buzzer_tone_duty(100, half) == half);   /* default = today's sound */
    assert(buzzer_tone_duty(0, half) == 0);         /* muted */
    assert(buzzer_tone_duty(-5, half) == 0 && buzzer_tone_duty(250, half) == half);   /* clamp */
    /* amplitude ∝ sin(π·d): 50 % volume → d = 1/6 (171 of 1024) */
    assert(buzzer_tone_duty(50, half) == 171);
    /* low steps stay audible: 1 % is not 0, 10 % ≈ 3 % duty */
    assert(buzzer_tone_duty(1, half) >= 1 && buzzer_tone_duty(10, half) == 33);
    /* monotonic, never above 50 % */
    uint32_t prev = 0;
    for (int v = 0; v <= 100; v++) {
        uint32_t d = buzzer_tone_duty(v, half);
        assert(d >= prev && d <= half);
        prev = d;
    }
    /* active buzzer: on or muted */
    assert(buzzer_active_duty(100, full) == full && buzzer_active_duty(1, full) == full);
    assert(buzzer_active_duty(0, full) == 0);
    printf("test_buzzer_vol: OK\n");
    return 0;
}
