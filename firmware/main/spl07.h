/* spl07.h — SPL07-003 pressure/temperature driver, instance-based.
 *
 * Drives the Tokmas "BMP388" fitted on the rev4 board (0x76): Bosch
 * pinout, SPL07/DPS310-style registers (REV4_PORT.md §6), so bmp388.c
 * cannot see it. Identified by ID reg 0x0D = 0x11. Runs in background mode
 * (pressure 8× + temperature 1×, 1 Hz each), so a read just fetches the
 * latest results.
 *
 * Same API shape as bmp388.h; instances are owned by the sensor registry
 * (sensors.c). */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "i2c_xport.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SPL07_ADDR 0x76   /* SDO tied to GND on rev4 */

typedef struct spl07 spl07_t;

/* Allocate + initial probe. NULL only if the bus is unavailable / OOM. */
spl07_t *spl07_create(cb_bus_t bus, uint8_t addr);

/* (Re)probe: check the ID, soft-reset, load coefficients, start background
 * mode. Cheap no-op once ready. */
esp_err_t spl07_probe(spl07_t *s);

bool spl07_ready(spl07_t *s);

/* Latest compensated temperature (°C) + pressure (hPa), cached. */
bool spl07_read(spl07_t *s, float *temp_c, float *press_hpa);

/* Last cached values without touching the bus. */
bool spl07_get_cached(spl07_t *s, float *temp_c, float *press_hpa);

#ifdef __cplusplus
}
#endif
