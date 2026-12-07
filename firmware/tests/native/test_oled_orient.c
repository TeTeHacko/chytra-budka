/* oled_rot → SSD1306 orientation bytes (#166). */
#include <stdio.h>

#include "oled_orient.h"

int main(void) {
    int fails = 0;
    uint8_t b[2];
    oled_orient_bytes(0, b); /* bench mounting: the historical init bytes */
    if (b[0] != 0xA1 || b[1] != 0xC8) { fprintf(stderr, "rot 0: %02X %02X\n", b[0], b[1]); fails++; }
    oled_orient_bytes(1, b); /* 180°: both axes mirrored */
    if (b[0] != 0xA0 || b[1] != 0xC0) { fprintf(stderr, "rot 180: %02X %02X\n", b[0], b[1]); fails++; }
    oled_orient_bytes(7, b); /* out of range never flips by accident */
    if (b[0] != 0xA1 || b[1] != 0xC8) { fprintf(stderr, "rot 7: %02X %02X\n", b[0], b[1]); fails++; }
    if (fails) return 1;
    printf("test_oled_orient: 3 checks OK\n");
    return 0;
}
