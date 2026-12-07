/* pins.h — the pin layer (PINMAP_V2 §3, #84): native pads + configured
 * expanders behind one API, and the output-safety rules of §3.5.
 *
 * Phase-1 scope: pump.N and capture_led outputs, reed/pir/button/level
 * inputs. power.N rails are not driven yet — modes, cmd/power and the
 * consumers come with #85 — so a rail pin stays released (its board
 * pull decides) and nothing changes on a deep-sleep wake.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "pinmap.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*pin_cb_t)(int slot, int level, void *arg);

/* Boot: right after app_config + bus0, before camera/SD/any module (§3.5
 * rule 1). Drives every pump off — native pads now, expanders on the first
 * attempt — and starts the task that keeps retrying expanders that aren't
 * proven yet, polls inputs and re-applies after an expander-only reset.
 * Never blocks long: a missing expander costs one NACK here. */
void pins_init(void);

/* Slot of the available (kind, ch) in the boot map, or -1. */
int pins_find(pm_kind_t kind, int ch);

/* Every available slot of `kind` — native AND expander — in channel order
 * (reed.1, reed.2, …); for a non-repeatable kind at most one. Capped at max. */
size_t pins_slots_for(pm_kind_t kind, int *slots, size_t max);

/* Function mapped on a slot ("soil.1", "none"), whatever its availability. */
void pins_slot_fn(int slot, char *out, size_t cap);

/* pin_<slot>_pwr of an available slot: the rail feeding whatever is mapped
 * there (1..8), 0 = not switched / unavailable (PINMAP_V2 §6.3). */
int pins_slot_rail(int slot);

/* Drive an output slot logically on/off (its pin_<slot>_inv applied).
 * ESP_ERR_INVALID_STATE when its expander isn't proven/present. */
esp_err_t pin_out(int slot, bool on);

/* Physical input level: native = the pad, expander = the cached byte from
 * the last poll / interrupt read — never a bus transaction. <0 = unavailable. */
int pin_in(int slot);
/* Expander slot level read from the chip now (debug/HIL), -1 if unavailable. */
int pin_in_fresh(int slot);

/* Callback on a cached level change of an EXPANDER input (poll or irq). */
esp_err_t pin_on_change(int slot, pin_cb_t cb, void *arg);

/* Publish diag/inputs: the live level of every mapped input + the BOOT key
 * (cmd/inputs, #163). lvl -1 = unavailable. */
void pins_publish_inputs(void);

/* All pumps off, synchronously (native + expander). Deep-sleep entry and
 * the shutdown handler (§3.5 rule 4). */
void pins_safe_off(void);

/* 10 s tick: readback self-heal of every proven expander (§3.5 rule 3). */
void pins_tick(void);

/* The shared `irq` pad fired: one input read of every expander with
 * xpK_irq on (refreshes the cache, clears its ~INT). */
void pins_irq(void);

/* Retained <id>/state/pins: format version, migration flag, per mapped slot
 * function / polarity / supply / availability / warnings, per expander its
 * state (ok, absent, type-mismatch, …). */
void pins_publish_state(void);

/* Read-only view of the boot map for the board's /pins page (#125). Same
 * data as state/pins. pins_row: false for an unmapped slot. */
typedef struct {
    char     slot[PM_SLOT_NAME_MAX];
    char     fn[PM_FN_MAX];
    int      inv, pwr;
    bool     ok;
    unsigned warn;
} pins_row_t;
bool     pins_row(int slot, pins_row_t *out);

typedef struct {
    int         k;
    const char *type;   /* "tca9534" … */
    unsigned    addr;
    const char *st;     /* "ok", "absent", "type-mismatch", "unused" … */
} pins_xp_row_t;
bool     pins_xp_row(int k, pins_xp_row_t *out);   /* false when not configured */
unsigned pins_map_warn(void);                      /* map-level PM_W_* */

#ifdef __cplusplus
}
#endif
