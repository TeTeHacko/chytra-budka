/* power.h — switched supply rails power.1 … power.8 (PINMAP_V2.md §6, #85).
 *
 * A rail is a `power.N` function on any output slot. It does not know what it
 * feeds. Its mode (`pwrN_mode`) says when it is on; consumers that need it
 * only for a moment hold it with power_acquire()/power_release() (demand
 * mode); `cmd/power` overrides the mode until the next mode change or reboot.
 * The rules themselves are pure logic in power_model.c (host-tested).
 *
 * What a rail does on each path (the #88 lesson: written down, not implied):
 *   cold boot     pins_init() drives the slot straight to its mode's level
 *                 (awake env, no holders: demand/off → off, on/awake/lowbat → on)
 *                 before any consumer runs. No off-then-on glitch.
 *   hibernate     power_before_sleep(): hibernate env → awake/demand rails off,
 *    entry        on/lowbat stay on (lowbat off in the low-battery cut-off);
 *                 native pads are held so the level survives the deep sleep;
 *                 an expander keeps its outputs by itself.
 *   hibernate     same as cold boot: pins_init() writes the same level the
 *    wake         rail already has (on stays on); awake rails come back on.
 *   restart /     nothing is written: a native pad is released by the ESP
 *    panic        reset (its board pull decides) until the next boot sets it;
 *                 an expander rail keeps its level. Rails feed supplies, not
 *                 water — pumps are the outputs that pins_safe_off() stops.
 *   expander      pins.c's readback heal re-applies the shadow, which holds
 *    reset        the rail's current level.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "power_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Hooks are code, not config (§6.4). Each is optional. They run on the task
 * that switched the rail (MQTT, main loop, a consumer), never from an ISR. */
typedef struct {
    void (*pre_off)(int ch);              /* rail about to go off */
    void (*post_on)(int ch);              /* rail just came on (settle here) */
    void (*init)(int ch, bool on);        /* once, at registration, with the
                                             rail's current state — a reset is
                                             not a switch (R3) */
} power_hooks_t;

/* The level pins_init() must give a power.N slot at boot, from the mode
 * alone (awake, no holders, no override). Reads config; safe before
 * power_init(). */
bool power_boot_level(int ch);

/* After pins_init(): picks up the mapped rails and their modes. */
void power_init(void);

/* Is power.N mapped on an available slot? */
bool power_mapped(int ch);

/* Current state of power.N (false when unmapped). */
bool power_is_on(int ch);

/* Demand holders. Return ESP_ERR_INVALID_ARG for a bad/unmapped channel;
 * acquire returns after post_on (the consumer still waits its own settle). */
esp_err_t power_acquire(int ch);
esp_err_t power_release(int ch);

/* One consumer per rail may register hooks; init() runs immediately. */
esp_err_t power_register_hooks(int ch, const power_hooks_t *h);

/* cmd/power {"ch":N,"op":"on|off|cycle"}. cycle = off for 2 s, then back to
 * the state before the cycle: its mode, or the on/off override it had (#209;
 * an esp_timer finishes it; the caller does not block). on/off during the
 * cycle cancels it. */
esp_err_t power_cmd(int ch, int op, long off_s);

/* `pwrN_mode` changed (app_config apply hook): a new mode replaces any
 * override. */
void power_mode_changed(int ch);

/* 10 s tick from the main loop: lowbat rails follow the cut-off. */
void power_tick(void);

/* Every main-loop pass (10 Hz): publish state/power if a rail changed outside
 * a command — e.g. a cycle's 2 s restore on the esp_timer task (#209). */
void power_publish_if_dirty(void);

/* Hibernate entry (cb_ds.c, after pins_safe_off): apply the hibernate
 * levels and hold native rail pads through the deep sleep. */
void power_before_sleep(void);

/* What power.N feeds, for HA/manager labels (§6.3: no naming knob):
 * "soil.1, soil.2", "oled", "radio", or "" when nothing is bound. */
void power_feeds(int ch, char *out, size_t cap);

/* Retained <id>/state/power: per mapped rail its slot, mode, level,
 * holders and override. */
void power_publish_state(void);

#ifdef __cplusplus
}
#endif
