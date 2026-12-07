/* pump.h — pumps pump.1 … pump.4 and water levels level.1 … level.4 on any
 * slot (PINMAP_V2 §4.3/§4.4, #86). Idle unless something is mapped.
 *
 * Safety rules (hw/garden/PLAN.md, #88):
 *   - every pump output is driven OFF at boot (an expander is not reset by
 *     an ESP reboot, so a crash mid-watering would otherwise leave it on);
 *   - one pump at a time (the garden's input diode is sized for one;
 *     pump_max_on > 1 only warns, the task stays sequential);
 *   - every run is capped at `pump_max_s`, manual ones too;
 *   - with `level_enabled`, pump.N doesn't run while its level reads empty:
 *     level.N, or level.1 when level.N isn't mapped (unguarded otherwise);
 *   - a failed OFF write is retried every second until it lands.
 *
 * Auto-watering: pump.N follows soil.N. Below `pumpN_on` % it gives a
 * `pump_dose_s` dose, at most once per `pump_gap_min`, and keeps dosing
 * until `pumpN_off` %. Never on a port without its own soilN_dry/soilN_wet
 * written by the operator, never on a reading under `soil_min_mv` (an
 * unplugged port and a bone-dry fork both read ~0 V). Three doses in a row
 * without the moisture rising lock that pump out until cmd/pump
 * {"unlock":N} — or a reboot. The rules are pure logic in water_model.c.
 *
 * MQTT: cmd/pump {"n":1,"s":10} runs pump 1 for 10 s, {"stop":true} stops
 * everything, {"unlock":2} clears pump 2's lockout. State on state/pumpN
 * (ON/OFF), state/pumpN_lock, state/water (level.1) and state/waterN
 * (ok/empty); each run ends with event/pump.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PUMP_N 4   /* pump.1 … pump.4 (pinmap cap) */

/* Boot: outputs off, level input armed, task started. Garden only. */
void pump_init(void);

/* True on a garden board with the expander up. */
bool pump_ready(void);

/* Queue a run of pump n (1..PUMP_N) for `seconds` (capped at pump_max_s).
 * Refused (ESP_ERR_INVALID_STATE) when not ready, another pump runs, the
 * bucket is empty or the pump is locked out. */
esp_err_t pump_run(int n, int seconds);

void pump_stop_all(void);

/* Synchronous: every pump output, the level excitation and the Grove port
 * supplies off, now (also
 * re-probes the expander). For the deep-sleep entry and restart — the
 * TCA9534 holds its outputs through both (#88). True when the write landed;
 * no-op (true) on other boards. */
bool pump_safe_off(void);

esp_err_t pump_unlock(int n);

/* Parse and act on a cmd/pump payload (see above). */
void pump_handle_cmd(const char *json, int len);

/* pump.n mapped to a slot? */
bool pump_mapped(int n);

/* Pump running now (1..PUMP_N), 0 = none. */
int pump_running(void);

/* True while pump n is locked out by the auto-watering check. */
bool pump_locked(int n);

/* level.1: 1 = water, 0 = empty, -1 = not enabled / no reading. */
int pump_water_level(void);

/* Republish every pump/level state (MQTT reconnect, telemetry tick). */
void pump_publish_state(void);

#ifdef __cplusplus
}
#endif
