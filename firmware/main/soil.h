/* soil.h — Grove Soil Moisture (analog resistive probe) on the "soil"
 * pin function — one channel per mapped pad, up to SOIL_MAX_CH.
 *
 * Optional — runtime-enabled via the `soil_enabled` NVS bool (default
 * OFF) + pad(s) mapped to the "soil" pin function. The pads must be
 * ADC1-capable: D0..D5 = GPIO1..6 qualify, D6/D7 = GPIO43/44 do NOT
 * (the pin-map setter refuses those up front). Wiring (Grove cable):
 * SIG → the mapped D-pad, VCC → 3V3, GND → GND.
 *
 * Channel N is the pad mapped to soil.N (N = 1..SOIL_MAX_CH); the API's
 * index ch is N-1, fixed — an unmapped soil.1 doesn't renumber the others
 * (#86). Each probe's supply is the rail on its own slot (pin_<slot>_pwr),
 * powered only for the reading — resistive forks electrolyse under DC.
 *
 * A poll task takes a one-shot ADC average every `soil_poll_s` seconds
 * (live — drop to 1–2 s while calibrating) and publishes soil_mv +
 * soil_moist per channel (channel 1 on the historic topics, 2–4 with a
 * _b/_c/_d suffix). The mV is the probe's own (soilN_5v scales a garden
 * port in 5 V mode back up); the % comes from the live two-point
 * calibration soilN_dry / soilN_wet: probe in dry air → copy the published
 * mV into soilN_dry; probe in wet soil → into soilN_wet.
 */
#pragma once

#include <stdbool.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SOIL_MAX_CH 4

/* Boot init. No-op (ESP_OK) when soil_enabled=OFF or no ADC1 pad
 * carries the "soil" function. */
esp_err_t soil_init(void);

/* Live apply for the soil_enabled toggle — arms/disarms the poll task
 * without a reboot (the ADC unit itself is created once and kept). */
void soil_apply_config(void);

/* True while the poll task is armed. */
bool soil_ready(void);

/* Number of armed channels (0 when idle). */
int soil_channels(void);

/* Channel ch (0 = soil.1 … 3 = soil.4) armed? */
bool soil_has_ch(int ch);

/* Fresh averaged read of channel A (poll-task internal, but safe to call
 * from the telemetry owner too). out_mv = calibrated millivolts on SIG;
 * out_pct = calibrated moisture percent, NAN when the dry/wet knobs are
 * degenerate (wet ≤ dry). False when disabled/unarmed or the ADC read
 * fails. Also refreshes the cache behind soil_last(). */
bool soil_read(float *out_mv, float *out_pct);

/* Cached copy of channel A's last successful read — for the HTML status
 * page, which must never do its own conversions. */
bool soil_last(float *out_mv, float *out_pct);

/* Same, for channel ch (0 = soil.1 … 3 = soil.4). */
bool soil_read_ch(int ch, float *out_mv, float *out_pct);
bool soil_last_ch(int ch, float *out_mv, float *out_pct);

/* NVS keys of channel ch's dry / wet calibration (soilN_dry / soilN_wet).
 * NULL for an out-of-range channel. */
const char *soil_cal_key(int ch, bool wet);

/* The ADC1 oneshot unit, created on first use and shared with pump.c's
 * level input (a second adc_oneshot_new_unit on ADC1 fails). Called from
 * init paths only. NULL on failure. */
adc_oneshot_unit_handle_t soil_adc1_unit(void);

#ifdef __cplusplus
}
#endif
