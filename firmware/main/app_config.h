/* app_config.h — runtime-mutable configuration backed by NVS.
 *
 * Schema-driven. Each key is declared once in app_config.c as a
 * cfg_entry_t and is then accessible at runtime via the typed getters.
 *
 * Workflow:
 *   1) app_config_init() opens NVS and loads each entry's cached value
 *      (or default).
 *   2) Any module reads the live value via app_config_get_<type>(key).
 *   3) MQTT receives chytra-budka/cmd/cfg/<key> with a value payload,
 *      app_config_set_from_string() validates + persists + republishes
 *      retained state to chytra-budka/state/cfg/<key>.
 *   4) On every MQTT (re)connect, app_config_publish_state_all() and
 *      app_config_publish_discovery() are called to keep HA in sync.
 *
 * Live application: float/int/bool getters always return the latest
 * cached value, so most consumers (telemetry periods, camera_enabled,
 * pir_enabled, force_mode, etc.) need no callback. The exception is
 * cb::Vad, whose Config is captured at object construction; audio.cpp
 * exposes audio_apply_config() to re-init the VAD when its keys change. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "pinmap.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t app_config_init(void);

/* Erase the cb_cfg NVS namespace and restore every cached value to its
 * schema default (config-only reset). Does NOT touch WiFi creds or TLS
 * certs. Re-publishes retained state. Callers usually reboot afterward so
 * pin-map / apply-on-change side effects re-run from a clean state. */
esp_err_t app_config_reset_defaults(void);

/* Introspection for the local web /config page (mirrors what HA discovery
 * exposes over MQTT). Lets http_server render + apply every setting without
 * duplicating the schema. */
size_t      app_config_count(void);
const char *app_config_key_at(size_t i);
/* Render entry i as an HTML <p><label>…<input/select></label></p> form row
 * (number / ON-OFF select / mode + pin selects), pre-filled with the current
 * value. Returns false if i is out of range. */
bool        app_config_form_row(size_t i, char *buf, size_t cap);

/* Typed getters — never fail; on unknown key the schema default is returned. */
float    app_config_get_float(const char *key);
int32_t  app_config_get_int(const char *key);
/* True when the operator has written `key` (it is stored in NVS), i.e. the
 * value is not just the schema default. Reads NVS — not for hot paths. */
bool     app_config_is_set(const char *key);
bool     app_config_get_bool(const char *key);

/* Parse `value` according to the entry's type and persist. Re-publishes
 * the retained state topic. Returns ESP_ERR_NOT_FOUND for unknown keys
 * or ESP_ERR_INVALID_ARG when out of range / unparseable. */
/* The current value of `key` the way state/cfg echoes it (and
 * app_config_set_from_string accepts it back). False for an unknown key. */
bool app_config_value_str(const char *key, char *out, size_t cap);
/* The schema default of `key` in the same wire form (bool ON/OFF, float %.2f,
 * select label); false for unknown keys and wiring knobs (#187). */
bool app_config_default_str(const char *key, char *out, size_t cap);
/* Keys that take effect only at boot: the pin map (pin_*, xpK_*, board,
 * sd_enabled, oled_pwr). */
bool app_config_is_boot_key(const char *key);

/* Why the last app_config_set_from_string() refused ("" if it didn't). */
const char *app_config_last_set_error(void);

esp_err_t app_config_set_from_string(const char *key, const char *value);

/* Idempotent: call from MQTT_EVENT_CONNECTED. */
void app_config_publish_discovery(void);

/* Knob metadata (#77): groups in display order + each knob's group and
 * label. app_config_group_at(i) = group index of schema entry i;
 * app_config_group_label(g) = that group's name in the current language.
 * app_config_publish_meta() publishes the retained <id>/meta/cfg_groups +
 * <id>/meta/cfg/<key> the manager renders from (call on connect). */
int         app_config_group_count(void);
const char *app_config_group_label(int g);
int         app_config_group_at(size_t i);
void        app_config_publish_meta(void);
void app_config_publish_state_all(void);

/* Pin function map — see SCHEMA[] / pin_fn_t in app_config.c.
 *
 * `app_config_pins_for("reed", out, 4)` writes up to 4 GPIO numbers
 * assigned to function "reed" into `out` and returns the actual count
 * (capped at out_max). Pass NULL/0 to just probe the count. The order
 * is stable: pin slot D0 < D1 < … < D7.
 *
 * `app_config_pin_for_first("reed")` is the convenience for singleton
 * functions — returns the first matching GPIO or -1 if unassigned.
 *
 * Callers usually invoke these once at module init; the pin map only
 * changes across a reboot so caching the result for the lifetime of
 * the boot is fine. */
size_t   app_config_pins_for(const char *fn_label, int *out, size_t out_max);

/* T_STR knob value (the pin map: pin_<slot> = "kind[.N]"). False for an
 * unknown key or a non-text knob. */
bool     app_config_get_str(const char *key, char *out, size_t cap);

/* The pin map as resolved at boot (PINMAP_V2, #84): what the modules run on
 * until the next reboot, plus whether the v1 → v2 migration marker is set.
 * Any pointer may be NULL. False before app_config_init(). */
bool     app_config_pinmap(pm_map_t *map, pm_resolved_t *res, bool *migrated);
int      app_config_pin_for_first(const char *fn_label);

/* Slot introspection — for status pages enumerating the full D0..D7 row.
 * slot ∈ [0..7]. *gpio_out gets the ESP32-S3 GPIO for that slot.
 * *fn_label_out gets a stable pointer to the function label (e.g. "reed",
 * "uart_tx", "none"). Returns false if slot is out of range. */
/* Board type (`board` knob). AUTO = not decided yet: board.c detects it
 * at boot. Setting REV4/GARDEN also writes that board's pin preset. */
#define APP_BOARD_AUTO    0
#define APP_BOARD_CLASSIC 1
#define APP_BOARD_REV4    2
#define APP_BOARD_GARDEN  3
#define APP_BOARD_REV44   4   /* rev4.4: TCA9534 at 0x21 (A0 strapped), /CE gate on P6 (#182) */
/* rev4.3 and rev4.4 share everything but the expander address and the /CE
 * gate: every "is this the rev4 carrier" check goes through this. */
static inline bool app_board_is_rev4(int b) { return b == APP_BOARD_REV4 || b == APP_BOARD_REV44; }
int      app_config_board(void);
/* "auto" / "classic" / "rev4" / "garden" / "rev4.4"; "?" out of range. */
const char *app_config_board_label(int b);

bool     app_config_pin_slot_info(int slot, int *gpio_out, const char **fn_label_out);
int      app_config_pin_slot_count(void);

#ifdef __cplusplus
}
#endif
