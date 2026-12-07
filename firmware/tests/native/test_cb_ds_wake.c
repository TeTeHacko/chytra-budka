/* cb_ds_wake.h — the hibernate wake names its real source (#220). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cb_ds_wake.h"

#define B(g) (1ULL << (g))

int main(void) {
    /* bench ex01: PIR D2 = GPIO3 (off), button D3 = GPIO4, no reed */
    ds_wake_masks_t bench = {.pir = 0, .button = B(4), .reed = 0};

    /* the #220 case: a floating button line woke it with the PIR off. It used
     * to read "pir"; it must name the button. */
    assert(ds_wake_classify(true, B(4), &bench) == DS_WAKE_BUTTON);
    assert(strcmp(ds_wake_str(DS_WAKE_BUTTON), "button") == 0);
    assert(ds_wake_first_gpio(B(4)) == 4);

    /* the timer, also with a stale EXT1 status and no pin cause */
    assert(ds_wake_classify(false, 0, &bench) == DS_WAKE_TIMER);
    assert(ds_wake_classify(false, B(4), &bench) == DS_WAKE_TIMER);
    assert(strcmp(ds_wake_str(DS_WAKE_TIMER), "timer") == 0);

    /* PIR armed and fired */
    ds_wake_masks_t all = {.pir = B(3), .button = B(4), .reed = B(1) | B(2)};
    assert(ds_wake_classify(true, B(3), &all) == DS_WAKE_PIR);
    assert(ds_wake_classify(true, B(2), &all) == DS_WAKE_REED);
    /* several at once: PIR, then reed, then the button */
    assert(ds_wake_classify(true, B(3) | B(4), &all) == DS_WAKE_PIR);
    assert(ds_wake_classify(true, B(1) | B(4), &all) == DS_WAKE_REED);

    /* a pin wake nothing we armed explains (EXT0/GPIO, empty status, or a pin
     * not in the masks): its own label, never "pir" */
    assert(ds_wake_classify(true, 0, &bench) == DS_WAKE_PIN);
    assert(ds_wake_classify(true, B(5), &bench) == DS_WAKE_PIN);
    assert(strcmp(ds_wake_str(DS_WAKE_PIN), "pin") == 0);

    /* the PIR pin fired but the PIR was not armed (pir_enabled OFF): not "pir" */
    assert(ds_wake_classify(true, B(3), &bench) == DS_WAKE_PIN);

    assert(strcmp(ds_wake_str(DS_WAKE_COLD), "cold") == 0);
    assert(ds_wake_first_gpio(0) == -1);
    assert(ds_wake_first_gpio(B(21) | B(6)) == 6);

    printf("test_cb_ds_wake: OK\n");
    return 0;
}
