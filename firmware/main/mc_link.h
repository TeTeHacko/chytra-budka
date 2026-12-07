/* mc_link.h — one-way telemetry line to a MeshCore sensor node.
 *
 * Optional — active only when a pad is mapped to the "mc_tx" pin function
 * (no enable flag: the mapping IS the switch, and an unmapped board is
 * untouched). The pad drives UART1 TX at 115200 8N1; wire it to the RX of
 * a MeshCore node (XIAO nRF52840: D0) plus GND. Each board keeps its own
 * USB supply — do not tie 3V3/5V together.
 *
 * Every MC_LINK_PERIOD_S seconds the module sends one NMEA-style line:
 *
 *   CB1 id=ex01 t=21.4 h=63 p=1013.2 v1=5.04 i1=0.221 w1=1.11 wh1=310.75
 *       v2=4.96 i2=0.090 w2=0.45 wh2=111.70 mot=3 up=1234*5A\r\n   (one line)
 *
 * "CB1" is the format version, the trailing *XX is the XOR of every byte
 * between the leading 'C' and the '*' (exclusive), as two hex digits. A key
 * is left out when its value is not currently valid (sensor absent, no
 * meter streaming), so the receiver never sees a stale number dressed up as
 * fresh. Meter k is the meter's position among the SAVED BLE devices sorted
 * by id, so it keeps its number while another meter drops out or reconnects;
 * the numbering only changes when the operator saves or forgets a device. `mot` is the cumulative PIR count since boot and `up` the uptime
 * in seconds — together they let the receiver derive "new motion" and
 * "budka rebooted" without the line carrying events.
 */
#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Boot init. No-op (ESP_OK) when no pad carries "mc_tx". */
esp_err_t mc_link_init(void);

/* Build the current line into out (NUL-terminated, including the trailing
 * CRLF). Returns the length, or 0 if out is too small. */
size_t mc_link_format(char *out, size_t out_sz);

#ifdef __cplusplus
}
#endif
