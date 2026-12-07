/* oled_orient.h — SSD1306 orientation bytes for the oled_rot knob (#166).
 *
 * The panel flips itself: 180° is segment remap off + COM scan normal
 * (0xA0/0xC0) instead of the default 0xA1/0xC8. Segment remap only applies to
 * data written after it, so the caller re-sends the framebuffer afterwards;
 * COM scan takes effect on the next scan. Portrait (90/270) is NOT a panel
 * feature and is not offered. Header-only so the native test needs no IDF. */
#pragma once

#include <stdint.h>

/* rot = the oled_rot knob index: 0 = as mounted on the bench, 1 = 180°. */
static inline void oled_orient_bytes(int rot, uint8_t out[2]) {
    const int flip = (rot == 1);
    out[0] = flip ? 0xA0 : 0xA1; /* segment remap */
    out[1] = flip ? 0xC0 : 0xC8; /* COM output scan direction */
}
