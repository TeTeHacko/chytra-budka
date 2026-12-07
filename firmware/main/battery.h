/* battery.h — MAX17048 fuel-gauge driver (I²C master).
 *
 * Single-shot init consumes the SHARED I²C bus (i2c_bus_get()), adds the
 * MAX17048 device, and issues a QuickStart so the gauge re-models the cell.
 * Subsequent reads are stateless register fetches.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Simulated cell for HIL on boards without one (#202). Debug builds only
 * (no-op otherwise); RAM only — cleared by any reboot. While set, every
 * accessor here reports it: SOC, VBAT, discharging, no charger input. */
void battery_sim_set(float soc, int mv);
void battery_sim_clear(void);
bool battery_sim_active(void);

/* Returns ESP_OK on success, ESP_ERR_NOT_FOUND if device does not respond. */
esp_err_t battery_init(void);

/* True after battery_init() succeeded. Reads return -1.0f when not ready. */
bool battery_ready(void);

/* State of charge in percent (0..100). Returns -1.0f on error. */
float battery_soc(void);

/* Cell voltage in volts. Returns -1.0f on error. */
float battery_vbat(void);

/* Charge rate %/h, signed (positive = charging). Returns 0.0f on error. */
float battery_charge_rate(void);

/* True when the board appears to be on external power (no fuel gauge present →
 * USB/mains board, or the gauge reports clearly-positive charge rate). Used by
 * the OTA SOC gate to bypass the battery threshold on a mains/USB unit. */
bool battery_on_external_power(void);

/* rev4 (BQ25798, no gauge): true while the charger reports power good on its
 * input (5 V supply, panel in sun). The board then doesn't run from the cell,
 * so the SOC power ladder must not descend; without a cell the BQ even
 * reports VBAT_PRESENT on its charged BAT caps, and that wandering voltage
 * read as a 0–30 % SOC (#57, rev4.3 board #2). False on gauge boards. */
bool battery_charger_input_good(void);

/* rev4 (BQ25798, no gauge): true while the cell is below `bat_cut_mv` with
 * no input power — the board must hibernate (REV4_PORT.md §3). Latched
 * with 150 mV hysteresis. Always false on gauge / no-charger boards. */
bool battery_low_cutoff(void);
/* The cut-off as latched in RTC memory, without a new reading (power rails
 * at boot, #183). */
bool battery_cutoff_latched(void);
/* On a timer wake with the cut-off latched: true when a fresh reading still
 * says low and the board should go straight back to sleep (#183 gap 3).
 * Any invalid reading returns false: the board then boots normally. */
bool battery_resleep_early(bool timer_wake);

#ifdef __cplusplus
}
#endif
