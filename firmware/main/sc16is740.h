/* sc16is740.h — SC16IS740 I²C→UART bridge (rev4 board, bus0 0x48).
 *
 * Carries the MeshCore radio link on rev4 (the XIAO has no pin to spare):
 * TX to the radio XIAO's RX and RX from its TX. The bridge is clocked by a
 * 14.7456 MHz oscillator on XTAL1, which divides to every standard baud
 * exactly. Polled, no interrupts armed (IER = 0): REV4_PORT.md §4 says not
 * to arm interrupts on a line whose far end may be unpowered, and the link
 * only sends one line every 30 s anyway.
 *
 * Radio power-off etiquette (§4): call sc16is740_set_break(true) BEFORE the
 * radio's 5 V goes off — TX then idles LOW instead of back-powering the
 * dead nRF through the 1 k series resistor — and set_break(false) after it
 * is back on.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SC16IS740_ADDR  0x48
#define SC16IS740_XTAL  14745600u

/* Baud-rate divisor for the 16× sampling clock (prescaler 1); 0 when the
 * rate is out of range. Pure — host-tested. */
static inline uint16_t sc16is740_divisor(uint32_t xtal, uint32_t baud) {
    if (baud == 0)
        return 0;
    uint32_t d = (xtal + baud * 8u) / (baud * 16u);   /* rounded */
    return (d == 0 || d > 0xFFFF) ? 0 : (uint16_t)d;
}

/* Probe + configure 8N1 at `baud`, FIFOs on. ESP_ERR_NOT_FOUND when absent. */
esp_err_t sc16is740_init(uint32_t baud);

bool sc16is740_ready(void);

/* Queue bytes into the 64-byte TX FIFO, waiting for room as needed.
 * Returns ESP_ERR_TIMEOUT if the FIFO does not drain (TX held in break). */
esp_err_t sc16is740_write(const uint8_t *buf, size_t len);

/* Drain up to `cap` received bytes; *got = how many. */
esp_err_t sc16is740_read(uint8_t *buf, size_t cap, size_t *got);

/* LCR[6]: true = force TX low (break). */
esp_err_t sc16is740_set_break(bool on);

/* Shared-IRQ hook. IER stays 0, so the bridge should never be the source;
 * reads IIR + LSR and logs if it ever is. */
void sc16is740_service_irq(void);

#ifdef __cplusplus
}
#endif
