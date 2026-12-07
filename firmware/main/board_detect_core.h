/* board_detect_core.h — the board auto-detect decision (board.c), without
 * the bus. Header-only: tests/native/test_board_detect.c. */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* BQ25798 REG48: PN[5:3] = 3. */
static inline bool bd_is_bq25798(uint8_t part) { return ((part >> 3) & 7) == 3; }
/* TCA9534 has no ID register: POL resets to 0x00, CFG to 0xFF. */
static inline bool bd_is_tca9534(uint8_t pol, uint8_t cfg) { return pol == 0x00 && cfg == 0xFF; }

/* The TCA9534 address tells the rev4 revisions apart: 0x20 on rev4.3 and
 * garden, 0x21 on rev4.4 (A0 strapped high, #182). */
#define BD_TCA_ADDR      0x20
#define BD_TCA_ADDR_R44  0x21

/* The main probe on the configured bus0: all three = rev4 (rev4.4 when the
 * expander sits at 0x21), the expander at 0x20 alone = garden, anything else
 * NULL (partial when some answered). Expanders at both addresses fit no
 * known board: set it by hand. */
static inline const char *bd_main(bool tca20, bool tca21, bool bq, bool uart, bool *partial) {
    *partial = false;
    if (tca20 && tca21) {
        *partial = true;
        return NULL;
    }
    bool tca = tca20 || tca21;
    if (tca && bq && uart) return tca21 ? "rev4.4" : "rev4";
    if (tca20 && !bq && !uart) return "garden";
    *partial = tca || bq || uart;
    return NULL;
}

/* Look at D6/D7 at all? Only when bus0 isn't there already and neither pad
 * has a function on this map: a classic board using them (the bench: buzzer
 * on d6, capture LED on d7) would only see a held line — "i2c_bb: line stuck
 * LOW" on every boot — and a XIAO really on a rev4 carrier with its classic
 * map leaves D6/D7 unmapped (ex02's field map: d0–d5 only). */
static inline bool bd_should_look(bool bus0_on_d6, bool d6_mapped, bool d7_mapped) {
    return !bus0_on_d6 && !d6_mapped && !d7_mapped;
}

/* The D6/D7 look when bus0 is on the classic pads and nothing answered
 * there (#174): switch only on a sure rev4 match (BQ part number AND the
 * expander's reset defaults); a lone expander might be anything. */
static inline const char *bd_rev4_pads(bool bq, bool tca20, bool tca21) {
    if (!bq || tca20 == tca21) return NULL;
    return tca21 ? "rev4.4" : "rev4";
}
