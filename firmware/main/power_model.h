/* power_model.h — what a power rail should be doing, as pure logic
 * (PINMAP_V2.md §6, #85). No IDF: host-tested in tests/native/test_power_rail.c.
 *
 * power.c owns the rails (pins, hooks, MQTT); this file only answers "on or
 * off?" from the rail's mode, its consumers, a manual override and the board
 * state, so every rule is testable and written down in one place.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PWR_RAILS 8   /* power.1 … power.8 (pinmap.h caps the kind at 8) */

typedef enum {
    PWR_MODE_ON = 0,   /* always on, also through hibernate */
    PWR_MODE_AWAKE,    /* on unless hibernating */
    PWR_MODE_LOWBAT,   /* like on, but off in the low-battery cut-off */
    PWR_MODE_DEMAND,   /* off unless a consumer holds it */
    PWR_MODE_OFF,      /* never on */
    PWR_MODE__COUNT
} pwr_mode_t;

typedef enum { PWR_OVR_NONE = 0, PWR_OVR_ON, PWR_OVR_OFF } pwr_ovr_t;

typedef struct {
    pwr_mode_t mode;
    pwr_ovr_t  ovr;     /* cmd/power on|off: until the next mode change or reboot */
    uint8_t    refs;    /* power_acquire() holders (demand mode) */
    bool       cycling; /* inside a cmd/power cycle's off phase */
    pwr_ovr_t  pre;     /* the override before that cycle, restored at its end */
} pwr_rail_t;

/* Board state the modes depend on. */
typedef struct {
    bool hibernate;     /* in (or entering) a hibernate deep sleep */
    bool cutoff;        /* the low-battery cut-off is active */
    bool have_batmon;   /* a battery monitor exists (rev4 charger / gauge) */
} pwr_env_t;

/* Mode labels, index = pwr_mode_t: "on", "awake", "lowbat", "demand", "off". */
extern const char *const PWR_MODE_LABELS[PWR_MODE__COUNT];

/* Should this rail be on now? */
bool pwr_want(const pwr_rail_t *r, const pwr_env_t *env);

/* A new mode replaces any override (§6.2) and cancels a cycle. Refs are kept: a consumer that
 * holds a rail still holds it when the mode returns to demand. */
void pwr_set_mode(pwr_rail_t *r, pwr_mode_t m);

/* cmd/power on|off: an explicit override; it also cancels a cycle in
 * progress, so the cycle's end can't undo it. */
void pwr_set_ovr(pwr_rail_t *r, pwr_ovr_t o);

/* cmd/power cycle (#209): off now, and at pwr_cycle_end back to the state the
 * rail had before — its override as it was (none = follow the mode, on = on,
 * off = off). A second cycle during the off phase is REFUSED (false, nothing
 * changed): it used to restart the wait, which let repeated commands keep a
 * relay-switched board dark (#213). */
bool pwr_cycle_begin(pwr_rail_t *r);

/* The off phase of a cycle, in s: off_s as asked, ≤ 0 (absent) = the default,
 * clamped to PWR_CYCLE_MIN_S..PWR_CYCLE_MAX_S; *clamped says it was (#213). */
#define PWR_CYCLE_DEFAULT_S 2
#define PWR_CYCLE_MIN_S     2
#define PWR_CYCLE_MAX_S     30
int pwr_cycle_off_s(long off_s, bool *clamped);

/* The cycle's off phase is over: restore. False (and nothing changed) when no
 * cycle is in progress any more — an on/off or a mode change came first. */
bool pwr_cycle_end(pwr_rail_t *r);

/* Refcount. acquire saturates at 255; release at 0 is refused (returns
 * false) so a double release can't hide another consumer's hold. */
bool pwr_acquire(pwr_rail_t *r);
bool pwr_release(pwr_rail_t *r);

/* "on" / "off" / "cycle" → 1 / 0 / 2; anything else → -1. */
int pwr_parse_op(const char *s);

#ifdef __cplusplus
}
#endif
