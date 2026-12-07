/* tca9534.h — read-only identity probe of a TCA9534 at bus0 0x20, for the
 * rev4/garden board auto-detect (board.c).
 *
 * The chip itself is driven by the pin layer (pins.c / pinio.c, xpK_*) — one
 * owner per expander (F3, #85). This used to be a second driver with its own
 * output shadow for the rev4 radio rail and the garden pumps/level/Grove
 * supplies; those are power.N / pump.N on x1N slots now.
 */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#define TCA9534_ADDR     0x20   /* rev4.3, garden */
#define TCA9534_ADDR_R44 0x21   /* rev4.4: A0 strapped high (#182) */

/* Reads only (polarity register at its reset value); never writes. ESP_OK =
 * looks like a TCA9534/PCA9534 at `addr`, ESP_ERR_NOT_FOUND otherwise.
 * Leaves no bus0 device handle behind. */
esp_err_t tca9534_probe(uint8_t addr);

#ifdef __cplusplus
}
#endif
