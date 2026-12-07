/* i2c_bus.h — shared I²C master buses owned by the firmware.
 *
 * Bus0 (main) is the HW I²C NUM_0 controller (pins from the pin map) — shared between
 * the battery fuel gauge (MAX17048 @ 0x36) and SHT41 ambient sensor
 * (@ 0x44). HW NUM_1 is owned by the camera SCCB, so it's unavailable.
 *
 * Bus1 (diagnostic) lives on D6/D7 via *bit-banged* I²C in i2c_bb.[ch].
 * Used for a quarantined SHT41 or a misbehaving MAX17048 clone; opt-in,
 * lazy-init on the first probe / read.
 *
 * Idempotent: i2c_bus_get() initializes on first call, returns the same
 * handle thereafter; NULL on init failure. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

i2c_master_bus_handle_t i2c_bus_get(void);

/* Recover a wedged bus0: issue the IDF bus reset (9 SCL pulses + STOP via
 * the controller) so a slave that latched SDA low lets go. Use after a
 * driver exhausts its own retries — bus0 (unlike the bit-bang bus1) has no
 * recovery built into its read paths, so a single stuck slave (e.g. a
 * MAX17048 clone) could otherwise wedge SHT41 — the *required* sensor —
 * indefinitely. Returns ESP_OK on a successful reset, an error (or
 * ESP_ERR_INVALID_STATE if bus0 isn't up) otherwise. Takes the bus0 lock:
 * IDF's i2c_master_bus_reset() does NOT take the driver's own bus lock, so
 * an unlocked reset would abort another task's transfer mid-flight. */
esp_err_t i2c_bus0_recover(void);

/* bus0 lock — every bus0 transfer (i2c_xport, the /i2c scan) runs under it.
 *
 * Why our own lock on top of IDF's: when IDF (v6.1) gives up waiting for a
 * transfer's interrupt it returns ESP_ERR_TIMEOUT but leaves the controller
 * running, so that transfer can still be on the wire when the next caller
 * starts. Holding this lock, i2c_bus0_done() resets the controller after a
 * timeout, so nothing is left in flight for the next caller. Bench-measured
 * (2026-10-20): OLED init/flush failures 6 → 0 per 70 s. The random phantom
 * ACKs a runtime /i2c sweep shows (~1 per sweep) did NOT go away with it —
 * still open. Recursive, so recover can run inside a locked section. */
bool i2c_bus0_lock(int tmo_ms);
void i2c_bus0_unlock(void);
/* Call with the lock held, with the result of the transfer just made. */
esp_err_t i2c_bus0_done(esp_err_t e);

/* bus0's GPIOs, -1 when it isn't up (#176 diag/i2c). */
void i2c_bus0_pins(int *sda, int *scl);

/* How many bus0 transactions IDF left with `contains_read` set (cleared by
 * i2c_bus0_done, #174) — the precondition of the ISR panic. /debug/i2c_quiet
 * prints it; test_i2c_isr.py asserts the guard saw it. */
uint32_t i2c_bus0_stale_reads(void);

/* #211 debug (cmd/bq_debug bus0_quiet, RAM only, default off): the periodic
 * bus0 pollers (mc_link, expander inputs, the sensor tick, the OLED) skip
 * their traffic, so only the charger talks on the bus. */
void i2c_bus0_set_quiet(bool on);
bool i2c_bus0_quiet(void);

/* Initialise the bit-bang bus1 pins (idempotent). Callers that want to
 * read SHT41 / probe a device on bus1 should call this first; the
 * diagnostic scan does it transparently. Returns true on success. */
bool i2c_bus1_ensure(void);

/* Sweep 0x08..0x77 on both I²C buses, write a human-readable report to `out`.
 * Format:
 *   "bus0 D4/D5 (GPIO5/GPIO6): found: 0x44\n"
 *   "  0x36 — MAX17048 (battery)   MISSING\n"
 *   "  0x40 — INA226 (solar)        MISSING\n"
 *   "  0x44 — SHT41 (temp/RH)       OK\n"
 *   "bus1 D6/D7 (GPIO43/GPIO44): found: (nothing)\n"
 *   "  0x36 — MAX17048 quarantine   MISSING\n"
 *   "  0x44 — SHT41 secondary       MISSING\n"
 *   "  0x6C — variant: MAX17041/44 (driver expects 0x36)\n"
 * Returns number of devices that responded on all buses. */
/* ACKs out of 3 probes at addr on bus0 (brings bus0 up from the pin map);
 * -1 = bus0 not up (pin map incomplete). */
int i2c_bus0_probe_hits(uint8_t addr);

int i2c_bus_scan_report(char *out, size_t out_sz);

#ifdef __cplusplus
}
#endif
