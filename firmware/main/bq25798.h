/* bq25798.h — BQ25798 solar charger (rev4 board, bus0 0x6B).
 *
 * Singleton. Soft-detected: on a board without the chip every call is a
 * cheap no-op and bq25798_ready() stays false.
 *
 * What the driver keeps true (REV4_PORT.md §3):
 *   - the I²C watchdog is OFF — an expiry would reset ICHG/EN_MPPT and drop
 *     VINDPM to VBUS−1.4 V, which kills solar harvest;
 *   - MPPT is ON, ICHG = the `bq_ichg_ma` knob;
 *   - the ADC runs CONTINUOUS while an input is present and ONE-SHOT on
 *     battery (≈540 µA vs ≈17 µA): each poll reads the last finished cycle
 *     and (one-shot) starts the next, so nothing blocks. Each channel that
 *     cannot be real is dropped (bq_adc_check, adc.bad), never shown as 0;
 *     without VBUS + VSYS the whole bank is (#168, #211).
 * Every poll re-reads those registers and re-applies them if the chip lost
 * them (watchdog, brown-out, REG_RST) — self-healing, logged.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "bq25798_regs.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Probe + configure. ESP_ERR_NOT_FOUND when absent (re-callable). */
esp_err_t bq25798_init(void);

bool bq25798_ready(void);

/* Status + ADC refresh (see above). Call from the sensor tick. False when
 * absent or the bus read failed. */
bool bq25798_poll(void);

/* Shared-IRQ hook: read (and so clear) the flag registers, log what fired. */
void bq25798_service_irq(void);

/* Cached snapshot from the last poll; never touches the bus. adc may be
 * NULL. False before the first good poll. *adc_ok reports whether the ADC
 * part holds a finished conversion. */
bool bq25798_snapshot(bq_status_t *st, bq_adc_t *adc, bool *adc_ok);

/* Raw ADC read-back for diag/charger (#168, bq_adc_diag_t). False when the
 * chip is absent. */
bool bq25798_adc_diag(bq_adc_diag_t *d);

/* cmd/charger_adc (#168 bisect, until reboot): REG2F value (dis0, 0..0xFE;
 * -1 = back to 0x00), ADC_SAMPLE (0..3; -1 = back to 14 bit), -2 = leave
 * as is; reset = REG_RST first. The driver's settings (EN_CHG off without a
 * cell, watchdog off, ICHG, IINDPM, MPPT) are re-applied under the same lock
 * right after. vindpm_mv (3600..22000; -1 = release, -2 = leave): REG05
 * held at that value, re-written (and counted) when the chip changes it —
 * hw's input re-qualification A/B test (#168). */
esp_err_t bq25798_adc_override(int dis0, int sample, bool reset, int vindpm_mv);

/* cmd/charger_regs → diag/charger_regs (#168): {"map":"<REG00..48 hex>",
 * "adc_single":"<REG31..42 as 2-byte reads>", "flags_acc":"<REG22..27 OR'ed
 * since the last dump>", "ints":<INT count since then>, "vindpm_rw", "good",
 * "bad"}. Bytes written, -1 if absent
 * or cap too small. Touches the bus (a few ms). */
int bq25798_regs_json(char *out, size_t cap);

/* Re-apply ICHG after a live `bq_ichg_ma` change. */
void bq25798_apply_config(void);

/* #211 debug tools: apply one cmd/bq_debug JSON (bq25798_dbg.h), start a
 * sample / trace dump task if asked, and write the diag/bq_debug reply.
 * Everything is RAM-only and off until a command turns it on. */
int bq25798_debug_cmd(const char *json, char *reply, size_t cap);

#ifdef __cplusplus
}
#endif
