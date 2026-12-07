/* i2c_scope.c — poor man's logic analyser for bus0 SDA (debug endpoint).
 *
 * Wire bus0 SDA to D0 (GPIO1 = ADC1_CH0). The ADC samples it in continuous
 * (DMA) mode at ~83 kS/s while, under the bus0 lock (nothing else on the
 * bus), N one-byte writes go to `addr` at a slow SCL (default 10 kHz → ~8
 * samples per bit). The handler returns each transfer's result plus the raw
 * SDA trace in mV, so the ACK slot's actual voltage can be read off.
 *
 *   GET /debug/i2c_scope?addr=0x36&hz=10000&n=5
 *
 * It found the bench's 2026-10-20 bus problem: the ESP's own LOW on SDA (D6)
 * sat at 0.3–1.2 V depending on how many modules were plugged in, while a
 * slave's ACK low was ~10 mV and SCL (D7) was clean — a contact resistance in
 * the D6 path, past the 0.5 V VIL of the MAX17048. On D4/D5 the same bus
 * reads ~20 mV. Host-side decoding: scratch scripts, not in the repo.
 *
 * Uses ADC1 on GPIO1 (D0) — whatever D0 is mapped to must be unplugged. */
#include "i2c_scope.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_continuous.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "i2c_xport.h"

static const char *TAG = "i2c_scope";

#define SCOPE_GPIO     1        /* D0 */
#define SCOPE_FS       83333    /* S3 max continuous rate */
#define SCOPE_MAX      4096     /* samples kept (16 KB DMA pool; ~49 ms) */

/* gpio_mode: 0 = I2C transfers (normal); 1 = drive SDA (GPIO43) LOW as a
 * plain open-drain GPIO; 2 = plain push-pull LOW. Modes 1/2 detach the pin
 * from the I2C peripheral — the caller reboots afterwards. */
static int s_gpio_mode;
void i2c_scope_set_gpio_mode(int m) { s_gpio_mode = m; }

esp_err_t i2c_scope_run(int addr, int hz, int n, i2c_scope_emit_fn emit, void *ctx) {
    adc_unit_t unit;
    adc_channel_t ch;
    if (adc_continuous_io_to_channel(SCOPE_GPIO, &unit, &ch) != ESP_OK)
        return ESP_ERR_INVALID_ARG;
    ESP_LOGI(TAG, "GPIO%d = ADC%d ch%d", SCOPE_GPIO, (int)unit + 1, (int)ch);

    adc_continuous_handle_t h = NULL;
    adc_continuous_handle_cfg_t hc = {
        .max_store_buf_size = SCOPE_MAX * SOC_ADC_DIGI_RESULT_BYTES,
        .conv_frame_size = 256 * SOC_ADC_DIGI_RESULT_BYTES,
    };
    esp_err_t e = adc_continuous_new_handle(&hc, &h);
    if (e != ESP_OK)
        return e;
    adc_digi_pattern_config_t pat = {
        .atten = ADC_ATTEN_DB_12, .channel = ch, .unit = unit,
        .bit_width = SOC_ADC_DIGI_MAX_BITWIDTH,
    };
    adc_continuous_config_t cc = {
        .pattern_num = 1, .adc_pattern = &pat, .sample_freq_hz = SCOPE_FS,
        .conv_mode = ADC_CONV_SINGLE_UNIT_1,
    };
    adc_cali_handle_t cal = NULL;
    adc_cali_curve_fitting_config_t cf = {
        .unit_id = unit, .chan = ch, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    (void)adc_cali_create_scheme_curve_fitting(&cf, &cal);

    adc_continuous_data_t *smp = heap_caps_malloc(SCOPE_MAX * sizeof(*smp), MALLOC_CAP_SPIRAM);
    uint8_t *raw = heap_caps_malloc(256 * SOC_ADC_DIGI_RESULT_BYTES, MALLOC_CAP_INTERNAL);
    esp_err_t res[16];
    if (n > 16) n = 16;
    if (!smp || !raw) {
        e = ESP_ERR_NO_MEM;
        goto out;
    }
    e = adc_continuous_config(h, &cc);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "adc_continuous_config: %s", esp_err_to_name(e));
        goto out;
    }

    i2c_xport_t x;
    if (i2c_xport_open(&x, CB_BUS0, (uint8_t)addr, (uint32_t)hz, 20000) != ESP_OK) {
        e = ESP_FAIL;
        goto out;
    }
    if (!i2c_bus0_lock(2000)) {
        i2c_xport_close(&x);
        e = ESP_ERR_TIMEOUT;
        goto out;
    }
    adc_continuous_start(h);
    esp_rom_delay_us(3000);
    if (s_gpio_mode) {
        const int pin = 43;
        gpio_set_drive_capability(pin, GPIO_DRIVE_CAP_3);
        gpio_set_direction(pin, s_gpio_mode == 1 ? GPIO_MODE_OUTPUT_OD : GPIO_MODE_OUTPUT);
        for (int k = 0; k < n; k++) {
            gpio_set_level(pin, 0);
            esp_rom_delay_us(1000);
            gpio_set_level(pin, 1);
            esp_rom_delay_us(1000);
            res[k] = ESP_OK;
        }
    } else {
        for (int k = 0; k < n; k++) {
            uint8_t reg = 0x08;
            res[k] = i2c_xport_tx(&x, &reg, 1, 50);
            esp_rom_delay_us(2000);
        }
    }
    esp_rom_delay_us(3000);

    /* Drain the pool while the ADC still runs (reads are refused once
     * stopped) and the bus is still locked; stop at the buffer cap. */
    uint32_t ns = 0;
    esp_err_t re = ESP_OK;
    while (ns < SCOPE_MAX) {
        uint32_t got = 0;
        re = adc_continuous_read(h, raw, 256 * SOC_ADC_DIGI_RESULT_BYTES, &got, 20);
        if (re != ESP_OK || !got)
            break;
        uint32_t np = 0;
        if (ns + got / SOC_ADC_DIGI_RESULT_BYTES > SCOPE_MAX)
            break;
        if (adc_continuous_parse_data(h, raw, got, smp + ns, &np) == ESP_OK)
            ns += np;
    }
    adc_continuous_stop(h);
    /* Unlock only now: the whole capture window is ours, no OLED/sensor
     * traffic can land in the trace. */
    i2c_bus0_unlock();
    i2c_xport_close(&x);
    if (ns == 0)
        ESP_LOGW(TAG, "no samples (last read: %s)", esp_err_to_name(re));

    char line[96];
    int l = snprintf(line, sizeof(line), "addr 0x%02x scl %d Hz fs %d samples %lu\n",
                     addr, hz, SCOPE_FS, (unsigned long)ns);
    emit(ctx, line, l);
    for (int k = 0; k < n; k++) {
        l = snprintf(line, sizeof(line), "xfer %d: %s\n", k, esp_err_to_name(res[k]));
        emit(ctx, line, l);
    }
    emit(ctx, "mV:", 3);
    for (uint32_t i = 0; i < ns; i++) {
        int mv = -1;
        if (smp[i].valid && cal)
            (void)adc_cali_raw_to_voltage(cal, (int)smp[i].raw_data, &mv);
        else if (smp[i].valid)
            mv = (int)smp[i].raw_data;
        l = snprintf(line, sizeof(line), " %d", mv);
        emit(ctx, line, l);
    }
    emit(ctx, "\n", 1);
    e = ESP_OK;

out:
    if (h)
        adc_continuous_deinit(h);
    if (cal)
        adc_cali_delete_scheme_curve_fitting(cal);
    free(smp);
    free(raw);
    ESP_LOGI(TAG, "scope run addr 0x%02x: %s", addr, esp_err_to_name(e));
    return e;
}
