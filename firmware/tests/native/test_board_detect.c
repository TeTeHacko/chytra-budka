/* board_detect_core.h — board auto-detect decisions, incl. the #174 look at
 * D6/D7 for a classic-mapped XIAO on a rev4 carrier. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "board_detect_core.h"

int main(void) {
    bool partial;
    /* main probe: (tca 0x20, tca 0x21, bq, uart) */
    assert(!strcmp(bd_main(true, false, true, true, &partial), "rev4") && !partial);
    /* #182: rev4.4 straps the TCA9534's A0 high → 0x21 */
    assert(!strcmp(bd_main(false, true, true, true, &partial), "rev4.4") && !partial);
    assert(!strcmp(bd_main(true, false, false, false, &partial), "garden") && !partial);
    assert(!bd_main(false, false, false, false, &partial) && !partial);   /* classic */
    assert(!bd_main(true, false, true, false, &partial) && partial);      /* set by hand */
    assert(!bd_main(false, false, true, false, &partial) && partial);
    /* an expander at 0x21 alone is no garden (garden = 0x20) */
    assert(!bd_main(false, true, false, false, &partial) && partial);
    /* both addresses answer: no known board, set it by hand */
    assert(!bd_main(true, true, true, true, &partial) && partial);
    assert(!bd_main(true, true, false, false, &partial) && partial);
    assert(BD_TCA_ADDR == 0x20 && BD_TCA_ADDR_R44 == 0x21);
    /* #174: on D6/D7 only a sure rev4 match switches: (bq, tca 0x20, tca 0x21) */
    assert(!strcmp(bd_rev4_pads(true, true, false), "rev4"));
    assert(!strcmp(bd_rev4_pads(true, false, true), "rev4.4"));
    assert(!bd_rev4_pads(false, true, false));    /* a lone expander might be anything */
    assert(!bd_rev4_pads(false, false, true));
    assert(!bd_rev4_pads(true, false, false));
    assert(!bd_rev4_pads(true, true, true));      /* both: ambiguous */
    assert(!bd_rev4_pads(false, false, false));
    /* when to look at D6/D7 at all */
    assert(bd_should_look(false, false, false));    /* ex02: classic map, d6/d7 free */
    assert(!bd_should_look(true, false, false));    /* bus0 already on D6/D7 */
    assert(!bd_should_look(false, true, false));    /* bench: buzzer on d6 */
    assert(!bd_should_look(false, false, true));    /* capture LED on d7 */
    /* identities */
    assert(bd_is_bq25798(0x19));           /* board #2's REG48 */
    assert(!bd_is_bq25798(0x11) && !bd_is_bq25798(0x00) && !bd_is_bq25798(0x7F));
    assert(bd_is_tca9534(0x00, 0xFF));
    assert(!bd_is_tca9534(0x00, 0x7F) && !bd_is_tca9534(0xAA, 0xFF));
    printf("test_board_detect: OK\n");
    return 0;
}
