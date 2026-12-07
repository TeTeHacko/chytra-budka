// cb_ds_wake.h — which source woke the board from hibernate (#220).
//
// Pure logic, no IDF: native-tested in tests/native/test_cb_ds_wake.c.
//
// Until #220 every EXT0/EXT1/GPIO wake was reported as "pir". A floating
// button line on the bench (D3, after a desk re-cabling) then read as "the PIR
// woke it" with pir_enabled OFF, and the gate failure pointed at the wrong part.
// cb_ds now remembers which pins it armed for which function (RTC memory, set
// right before esp_deep_sleep_start) and matches them against the EXT1 status.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DS_WAKE_COLD = 0,
    DS_WAKE_TIMER,
    DS_WAKE_PIR,
    DS_WAKE_BUTTON,
    DS_WAKE_REED,
    DS_WAKE_PIN,  // a pin wake none of our armed masks explains (EXT0/GPIO, empty status)
} ds_wake_t;

// The pins cb_ds armed for each function before the sleep (GPIO bit masks).
typedef struct {
    uint64_t pir;
    uint64_t button;
    uint64_t reed;
} ds_wake_masks_t;

// pin_wake: the wake causes include EXT0/EXT1/GPIO. timer_wake: they include
// the timer. ext1_status: esp_sleep_get_ext1_wakeup_status() (the pins that
// fired). When several fired at once the actionable one wins: PIR, then reed,
// then the button. A pin wake beats a coinciding timer.
static inline ds_wake_t ds_wake_classify(bool pin_wake, uint64_t ext1_status,
                                         const ds_wake_masks_t *m) {
    if (!pin_wake) return DS_WAKE_TIMER;  // timer, or an unknown deep-sleep cause
    if (ext1_status & m->pir) return DS_WAKE_PIR;
    if (ext1_status & m->reed) return DS_WAKE_REED;
    if (ext1_status & m->button) return DS_WAKE_BUTTON;
    return DS_WAKE_PIN;
}

static inline const char *ds_wake_str(ds_wake_t w) {
    switch (w) {
        case DS_WAKE_TIMER:  return "timer";
        case DS_WAKE_PIR:    return "pir";
        case DS_WAKE_BUTTON: return "button";
        case DS_WAKE_REED:   return "reed";
        case DS_WAKE_PIN:    return "pin";
        default:             return "cold";
    }
}

// The lowest GPIO in a mask, -1 when empty (for the log line).
static inline int ds_wake_first_gpio(uint64_t mask) {
    for (int i = 0; i < 64; i++)
        if (mask & (1ULL << i)) return i;
    return -1;
}
