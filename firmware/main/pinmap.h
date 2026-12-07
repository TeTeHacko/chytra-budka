/* pinmap.h — pin map v2 model: slots, function kinds + channels, traits,
 * validation and the one-shot migration from the v1 int enum (PINMAP_V2.md).
 *
 * Pure C, no ESP dependencies: everything here is decided from values, so the
 * validator and the migration are unit-tested on the host
 * (tests/native/test_pinmap.c). The NVS side (T_STR knobs, markers) lives in
 * app_config.c, the hardware side in the pin providers.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── slots ─────────────────────────────────────────────────────────────── */

#define PM_NATIVE_SLOTS 11   /* d0..d10 */
#define PM_XP_MAX       4    /* expanders 1..4 */
#define PM_XP_PINS      8
#define PM_SLOTS        (PM_NATIVE_SLOTS + PM_XP_MAX * PM_XP_PINS)   /* 43 */
#define PM_SLOT_NAME_MAX 4   /* "d10", "x47" + NUL */

/* Slot index: 0..10 = d0..d10; 11 + (K-1)*8 + p = expander K pin p ("xKp"). */
int  pm_slot_from_name(const char *name);   /* -1 if not a slot name */
void pm_slot_name(int slot, char out[PM_SLOT_NAME_MAX]);
bool pm_slot_is_native(int slot);
int  pm_slot_gpio(int slot);                /* native only; -1 for expander slots */
int  pm_slot_xp(int slot);                  /* 1..4 for expander slots, 0 native */
int  pm_slot_xp_pin(int slot);              /* 0..7 for expander slots */

/* Traits (PINMAP_V2 §3.3), computed from the slot, never configured. */
#define PM_T_PWM  0x01
#define PM_T_ADC  0x02
#define PM_T_WAKE 0x04
#define PM_T_IN   0x08
#define PM_T_SD   0x10   /* d8..d10: the Sense microSD pins */
unsigned pm_slot_traits(int slot);

/* ── kinds + channels ─────────────────────────────────────────────────── */

typedef enum {
    PK_NONE = 0,
    PK_REED, PK_PIR, PK_BUTTON, PK_IRQ,
    PK_IR_LED, PK_BUZZER, PK_PCM, PK_CAPTURE_LED,
    PK_I2C0_SDA, PK_I2C0_SCL, PK_I2C1_SDA, PK_I2C1_SCL,
    PK_UART_TX, PK_UART_RX, PK_MC_TX, PK_SONAR,
    PK_SOIL, PK_LEVEL, PK_PUMP, PK_POWER,
    PK_CHG_CE,   /* rev4.4: BQ25798 /CE through the Q6 inverter (#182) */
    PK__COUNT,
} pm_kind_t;

typedef struct {
    pm_kind_t kind;
    uint8_t   ch;   /* 1..cap for repeatable kinds, 0 otherwise */
} pm_fn_t;

const char *pm_kind_name(pm_kind_t k);
int         pm_kind_cap(pm_kind_t k);     /* channel cap; 0 = not repeatable */
bool        pm_kind_is_input(pm_kind_t k);
bool        pm_kind_is_output(pm_kind_t k);

#define PM_FN_MAX 16   /* "capture_led", "power.8" + NUL */

/* Parse "soil.2" / "soil" (= soil.1) / "ir_led" / "none". False for an
 * unknown kind, a channel outside 1..cap, or a channel on a non-repeatable
 * kind. */
bool pm_parse_fn(const char *s, pm_fn_t *out);
/* Canonical text: "soil.1" for a bare "soil", "none", "ir_led". */
void pm_format_fn(pm_fn_t f, char out[PM_FN_MAX]);

/* ── board / config context for validation ─────────────────────────────── */

typedef enum { XP_NONE = 0, XP_TCA9534, XP_PCF8574, XP_PCF8574A } pm_xp_type_t;

typedef struct {
    bool         sd_enabled;
    pm_xp_type_t xp_type[PM_XP_MAX + 1];   /* [1..4] */
    uint8_t      xp_addr[PM_XP_MAX + 1];
    bool         xp_irq[PM_XP_MAX + 1];
    /* Board fact (preset code table, §3.5 rule 5): the load on this slot is
     * ON while the pin is released (before the first write / after an
     * expander-only reset). Native pads and TCA9534 only; a PCF8574 pin is
     * always released high, which the validator works out from `inv`. */
    bool         released_on[PM_SLOTS];
    bool         inv[PM_SLOTS];
} pm_ctx_t;

/* Set-time verdict for one slot (§5). REFUSE wins; WARN bits accumulate. */
typedef enum { PM_OK = 0, PM_REFUSE } pm_verdict_t;

#define PM_W_WAKE_ON_XP     0x0001   /* reed/pir/button on an expander: won't wake hibernate */
#define PM_W_POLLED         0x0002   /* expander input without xpK_irq */
#define PM_W_NEEDS_PULLUP   0x0004   /* reed/button on a TCA9534 pin */
#define PM_W_LEVEL_DIGITAL  0x0008   /* level without ADC: read as a float switch */
#define PM_W_BOOT_GLITCH    0x0010   /* pump/power on d6/d7 (UART0 boot toggle) */
#define PM_W_RELEASED_ON    0x0020   /* power on a released-on slot */
/* boot-time (map-level) warnings */
#define PM_W_DUPLICATE      0x0100   /* (kind, ch) already on an earlier slot — unavailable */
#define PM_W_HALF_PAIR      0x0200
#define PM_W_DANGLING_PWR   0x0400   /* pin_<slot>_pwr names an unmapped rail */
#define PM_W_PUMP_MAX_ON    0x0800
#define PM_W_UNGUARDED      0x1000   /* pump with no level.N and no level.1 */

typedef struct {
    pm_verdict_t verdict;
    unsigned     warn;
    const char  *why;   /* refusal reason (static string), NULL when OK */
} pm_check_t;

/* Does `f` on `slot` make sense? Set-time rules only: per pin, independent
 * of the other slots, so the order of writes never matters (§5). */
pm_check_t pm_check_set(const pm_ctx_t *ctx, int slot, pm_fn_t f);

/* Expander config check: type/address range, OLED 0x3C, clashes with the
 * other configured expanders. NULL = OK, else the reason. */
const char *pm_check_xp(const pm_ctx_t *ctx, int k, pm_xp_type_t t, uint8_t addr);

/* ── meta/pins (#127) ──────────────────────────────────────────────────── */

/* Slots that a board preset keeps ON while the pin is released (a pull-up
 * on the load's enable): rev4 x17 (radio 5 V), garden d10 (LED enable).
 * One table for the validator context (app_config.c) and meta/pins. */
typedef struct {
    const char *board;   /* the `board` knob label */
    const char *slot;
} pm_released_t;
extern const pm_released_t PM_RELEASED_ON[];
extern const int PM_RELEASED_ON_N;

#define PM_META_V   1
#define PM_META_CAP 3072
/* The rules the manager's pin editor checks before Apply, as one JSON
 * object, built from the same tables the validator uses: kinds (cap,
 * flags, pair), native slot traits, the uniform expander slot, warning bit
 * names, expander address ranges and the presets' released-on slots.
 * Returns the length, or 0 if it didn't fit in `cap` (never half a JSON). */
size_t pm_meta_json(char *buf, size_t cap);

/* ── whole map (boot) ──────────────────────────────────────────────────── */

typedef struct {
    pm_fn_t  fn[PM_SLOTS];
    uint8_t  pwr[PM_SLOTS];   /* pin_<slot>_pwr: rail feeding the slot, 0 = none */
} pm_map_t;

typedef struct {
    bool     available[PM_SLOTS];   /* false = refused at boot / duplicate / provider absent */
    unsigned warn[PM_SLOTS];
    unsigned map_warn;              /* PM_W_PUMP_MAX_ON, ... */
} pm_resolved_t;

/* Map-level resolution (§5 "at boot"): set-time refusals re-checked (legacy
 * NVS can hold anything), duplicates resolved first-slot-wins, half pairs,
 * dangling supplies, pump guards. Deterministic in slot order only. */
void pm_resolve(const pm_ctx_t *ctx, const pm_map_t *m, int pump_max_on, pm_resolved_t *out);

/* Slot carrying (kind, ch), or -1. Only available slots when `r` is given. */
int pm_find(const pm_map_t *m, const pm_resolved_t *r, pm_kind_t k, int ch);

/* ── migration from v1 (§8) ────────────────────────────────────────────── */

#define PM_V1_SLOTS 8   /* pin_d0_fn .. pin_d7_fn */

/* v1 effective map: per slot the stored ordinal, or -1 when the key is not
 * in NVS (then the frozen default for this build applies). */
typedef struct {
    int32_t stored[PM_V1_SLOTS];
} pm_v1_t;

typedef struct {
    pm_map_t map;              /* d0..d7 filled, everything else none */
    int      oled_rail;        /* > 0: "oled_pwr" became power.<oled_rail> (demand + oled_pwr) */
    int      unknown;          /* ordinals that didn't convert (→ none) */
} pm_migrated_t;

/* The frozen v1 default ordinal of slot d<slot> for a bench (debug) or a
 * release build. */
int32_t pm_v1_default(int slot, bool debug_build);

/* Convert the effective v1 map verbatim — no set-time refusals (§8.4).
 * Channels of soil/reed/pir/level come from their slot order, as v1 does. */
void pm_migrate_v1(const pm_v1_t *v1, bool debug_build, pm_migrated_t *out);

/* pinmap_src: a hash of the effective v1 map. The migration re-runs whenever
 * the stored marker differs (a rolled-back image edited the old keys). */
uint32_t pm_v1_hash(const pm_v1_t *v1, bool debug_build);

/* Does NVS hold any v1 key? None = a fresh / factory-reset board: nothing to
 * migrate, the v2 schema defaults apply (they may differ from the frozen v1
 * defaults, e.g. the bench's d2 = pir.2, #129). */
bool pm_v1_any_stored(const pm_v1_t *v1);

/* Wiring keys (#134): the cfg keys that rewire the board — pin_<slot>[_inv|_pwr],
 * xpK_type|addr|irq, xp_poll_ms, pwrN_mode, sd_enabled, oled_pwr, mc_pwr,
 * uart_baud, board. HA discovery publishes them read-only (a wrong tap there
 * can cut a rail or remap the bus). Must stay equal to the manager's
 * DANGER_CFG_RE (server/manager/budka_manager/api/devices.py). */
bool pm_cfg_is_wiring(const char *key);

#ifdef __cplusplus
}
#endif
