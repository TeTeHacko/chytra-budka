/* ina226.c — INA226 driver, instance-based. See ina226.h.
 *
 * Register map (all 16-bit big-endian):
 *   0x00 Config        — averaging, conv. time, mode
 *   0x01 Shunt voltage — signed, 2.5 µV / LSB (full-scale ±81.92 mV)
 *   0x02 Bus voltage   — unsigned, 1.25 mV / LSB
 *   0xFE Manufacturer ID = 0x5449 ('TI')
 *
 * We do NOT use the on-chip Power/Current registers: doing the math in the
 * host removes the calibration-register precision foot-gun and lets the
 * shunt value (config key ina_shunt_mohm) change live, no calibration
 * write.
 *
 * The register path runs over an i2c_xport_t, so one instance serves
 * either bus. */
#include "ina226.h"

#include <stdlib.h>

#include "app_config.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_xport.h"
#include "log_throttle.h"

static const char *TAG = "ina226";

/* Shunt resistor from config: 10 mΩ (LaskaKit) → ±8.19 A full scale,
 * 100 mΩ → ±819 mA. */
static float shunt_ohm(void) {
    int32_t m = app_config_get_int("ina_shunt_mohm");
    return (float)(m > 0 ? m : 10) / 1000.0f;
}

#define REG_CONFIG  0x00
#define REG_SHUNT   0x01
#define REG_BUS     0x02
#define REG_MFR_ID  0xFE

/* avg=16, vbus_ct=1.1 ms, vshunt_ct=1.1 ms, mode=shunt+bus continuous */
#define CONFIG_DEFAULT 0x4527
#define I2C_TMO_MS 100

struct ina226 {
    i2c_xport_t x;
    bool ready;
    int  fails;            /* consecutive failed reads, see ina226_read() */
    float c_v, c_i, c_p;   /* last good read, for ina226_get_cached() */
    bool  c_valid;
};

static esp_err_t read_reg(ina226_t *n, uint8_t reg, uint16_t *out) {
    uint8_t rx[2] = {0};
    esp_err_t e = i2c_xport_txrx(&n->x, &reg, 1, rx, 2, I2C_TMO_MS);
    if (e != ESP_OK)
        return e;
    *out = ((uint16_t)rx[0] << 8) | rx[1];
    return ESP_OK;
}

static esp_err_t write_reg(ina226_t *n, uint8_t reg, uint16_t val) {
    uint8_t tx[3] = {reg, (uint8_t)(val >> 8), (uint8_t)(val & 0xFF)};
    return i2c_xport_tx(&n->x, tx, 3, I2C_TMO_MS);
}

ina226_t *ina226_create(cb_bus_t bus, uint8_t addr) {
    ina226_t *n = calloc(1, sizeof(*n));
    if (!n)
        return NULL;
    if (i2c_xport_open(&n->x, bus, addr, 100000, 0) != ESP_OK) {
        free(n);
        return NULL;
    }
    (void)ina226_probe(n);   /* absence is fine — registry retries later */
    return n;
}

esp_err_t ina226_probe(ina226_t *n) {
    if (!n)
        return ESP_ERR_INVALID_ARG;
    if (n->ready)
        return ESP_OK;

    /* Nobody at the address → absent. The registry probes every INA226
     * address (0x40–0x4F), several of them shared with other chips (an SHT4x
     * sits at 0x44), so identification is a plain MFR-ID read — no bus
     * resets: those would hit every device on the shared bus for a part that
     * simply isn't an INA226. */
    if (!i2c_xport_probe(&n->x, I2C_TMO_MS) && !i2c_xport_probe(&n->x, I2C_TMO_MS))
        return ESP_ERR_NOT_FOUND;

    uint16_t mfr = 0;
    esp_err_t e = ESP_FAIL;
    for (int i = 0; i < 3; i++) {
        e = read_reg(n, REG_MFR_ID, &mfr);
        if (e == ESP_OK)
            break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (e != ESP_OK || mfr != 0x5449)
        return ESP_ERR_NOT_FOUND;

    if (write_reg(n, REG_CONFIG, CONFIG_DEFAULT) != ESP_OK) {
        ESP_LOGW(TAG, "config write failed");
        return ESP_FAIL;
    }

    n->ready = true;
    ESP_LOGI(TAG, "INA226 ready (bus%d 0x%02x, R_shunt=%.3f Ω)",
             (int)n->x.bus, n->x.addr, (double)shunt_ohm());
    return ESP_OK;
}

bool ina226_ready(ina226_t *n) { return n && n->ready; }

/* Same policy as bmp388.c: a failed read drops the cache (no stale value
 * published as live); INA_MAX_FAILS in a row marks the chip absent so the
 * registry re-probe re-detects and re-configures a re-plugged module. */
#define INA_MAX_FAILS 3
static esp_err_t read_failed(ina226_t *n, esp_err_t e) {
    n->c_valid = false;
    if (++n->fails >= INA_MAX_FAILS) {
        n->ready = false;
        n->fails = 0;
        ESP_LOGW(TAG, "bus%d 0x%02x: %d failed reads — marked absent, re-probe will retry",
                 (int)n->x.bus, n->x.addr, INA_MAX_FAILS);
    }
    return e;
}

esp_err_t ina226_read(ina226_t *n, float *bus_v, float *current_a, float *power_w) {
    if (!n || !n->ready)
        return ESP_ERR_INVALID_STATE;

    uint16_t shunt_raw = 0, bus_raw = 0;
    esp_err_t e = read_reg(n, REG_SHUNT, &shunt_raw);
    if (e != ESP_OK) {
        LOG_THROTTLED_W(TAG, 60000, "shunt read failed: %s", esp_err_to_name(e));
        return read_failed(n, e);
    }
    e = read_reg(n, REG_BUS, &bus_raw);
    if (e != ESP_OK) {
        LOG_THROTTLED_W(TAG, 60000, "bus read failed: %s", esp_err_to_name(e));
        return read_failed(n, e);
    }

    int16_t s = (int16_t)shunt_raw;
    float vshunt = (float)s * 2.5e-6f;             /* V */
    float vbus   = (float)bus_raw * 1.25e-3f;      /* V */
    float i      = vshunt / shunt_ohm();           /* A */
    float p      = vbus * i;                        /* W */

    n->fails = 0;
    n->c_v = vbus;
    n->c_i = i;
    n->c_p = p;
    n->c_valid = true;
    if (bus_v)     *bus_v     = vbus;
    if (current_a) *current_a = i;
    if (power_w)   *power_w   = p;
    return ESP_OK;
}

bool ina226_get_cached(ina226_t *n, float *bus_v, float *current_a, float *power_w) {
    if (!n || !n->c_valid)
        return false;
    if (bus_v)     *bus_v     = n->c_v;
    if (current_a) *current_a = n->c_i;
    if (power_w)   *power_w   = n->c_p;
    return true;
}
