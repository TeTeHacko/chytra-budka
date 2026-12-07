/* spl07.c — SPL07-003 (Tokmas "BMP388") driver. See spl07.h.
 *
 * Register map from the Tokmas datasheet (LCSC C54582187), summarised in
 * REV4_PORT.md §6. The compensation math is in spl07_comp.c (host-tested). */

#include "spl07.h"

#include "spl07_comp.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_xport.h"
#include "log_throttle.h"

static const char *TAG = "spl07";

#define REG_PSR      0x00   /* PSR_B2..B0, TMP_B2..B0 */
#define REG_PRS_CFG  0x06
#define REG_TMP_CFG  0x07
#define REG_MEAS_CFG 0x08
#define REG_CFG      0x09
#define REG_RESET    0x0C
#define REG_ID       0x0D
#define ID_SPL07     0x11
#define SOFT_RST     0x09
#define MEAS_COEF_RDY   0x80
#define MEAS_SENSOR_RDY 0x40
#define MEAS_BG_PT      0x07   /* background, pressure + temperature */
/* 1 measurement/s each. Pressure 8× (the highest without the result
 * shift, CFG_REG P_SHIFT), temperature single. */
#define PRS_PRC      3
#define TMP_PRC      0
#define I2C_TMO_MS   50
#define MAX_FAILS    3

struct spl07 {
    i2c_xport_t x;
    bool ready;
    int  fails;
    spl07_coef_t c;
    float c_t, c_p;
    bool  c_valid;
};

static esp_err_t rd(spl07_t *s, uint8_t reg, uint8_t *buf, size_t n) {
    return i2c_xport_txrx(&s->x, &reg, 1, buf, n, I2C_TMO_MS);
}
static esp_err_t wr(spl07_t *s, uint8_t reg, uint8_t val) {
    uint8_t b[2] = {reg, val};
    return i2c_xport_tx(&s->x, b, 2, I2C_TMO_MS);
}

spl07_t *spl07_create(cb_bus_t bus, uint8_t addr) {
    spl07_t *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    if (i2c_xport_open(&s->x, bus, addr, 100000, 0) != ESP_OK) {
        free(s);
        return NULL;
    }
    (void)spl07_probe(s);   /* absence is fine — the registry retries */
    return s;
}

esp_err_t spl07_probe(spl07_t *s) {
    if (!s)
        return ESP_ERR_INVALID_ARG;
    if (s->ready)
        return ESP_OK;
    uint8_t id = 0;
    esp_err_t e = rd(s, REG_ID, &id, 1);
    if (e != ESP_OK || id != ID_SPL07) {
        LOG_THROTTLED_I(TAG, 600000, "no SPL07 at bus%d 0x%02x (id 0x%02X, %s)", (int)s->x.bus,
                        s->x.addr, id, esp_err_to_name(e));
        return ESP_ERR_NOT_FOUND;
    }
    wr(s, REG_RESET, SOFT_RST);
    /* Coefficients + self-init are ready ~40 ms after a reset. */
    uint8_t meas = 0;
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (rd(s, REG_MEAS_CFG, &meas, 1) == ESP_OK &&
            (meas & (MEAS_COEF_RDY | MEAS_SENSOR_RDY)) == (MEAS_COEF_RDY | MEAS_SENSOR_RDY))
            break;
    }
    if (!(meas & MEAS_COEF_RDY)) {
        ESP_LOGW(TAG, "coefficients not ready (MEAS_CFG 0x%02X)", meas);
        return ESP_FAIL;
    }
    uint8_t d[SPL07_COEF_LEN];
    if (rd(s, SPL07_COEF_REG, d, sizeof(d)) != ESP_OK) {
        ESP_LOGW(TAG, "coefficient read failed");
        return ESP_FAIL;
    }
    spl07_parse_coef(d, &s->c);
    /* CFG_REG 0: no interrupts — SDO doubles as INT and is tied to GND on
     * rev4 — no FIFO, no result shift (both precisions ≤ 8×). */
    wr(s, REG_CFG, 0x00);
    wr(s, REG_PRS_CFG, PRS_PRC);
    wr(s, REG_TMP_CFG, TMP_PRC);
    if (wr(s, REG_MEAS_CFG, MEAS_BG_PT) != ESP_OK) {
        ESP_LOGW(TAG, "MEAS_CFG write failed");
        return ESP_FAIL;
    }
    s->ready = true;
    s->fails = 0;
    ESP_LOGI(TAG, "SPL07 ready (bus%d 0x%02x), c0=%ld c1=%ld c00=%ld", (int)s->x.bus, s->x.addr,
             (long)s->c.c0, (long)s->c.c1, (long)s->c.c00);
    return ESP_OK;
}

bool spl07_ready(spl07_t *s) { return s && s->ready; }

static bool read_failed(spl07_t *s) {
    s->c_valid = false;
    if (++s->fails >= MAX_FAILS) {
        s->ready = false;
        s->fails = 0;
        ESP_LOGW(TAG, "bus%d 0x%02x: %d failed reads — marked absent, re-probe will retry",
                 (int)s->x.bus, s->x.addr, MAX_FAILS);
    }
    return false;
}

bool spl07_read(spl07_t *s, float *temp_c, float *press_hpa) {
    if (!s || !s->ready)
        return false;
    uint8_t d[6];
    if (rd(s, REG_PSR, d, sizeof(d)) != ESP_OK)
        return read_failed(s);
    int32_t p_raw = spl07_raw24(&d[0]), t_raw = spl07_raw24(&d[3]);
    if (p_raw == 0 && t_raw == 0)
        return false;   /* first background conversion not done yet */
    double t, p;
    if (!spl07_compensate(&s->c, t_raw, spl07_scale(TMP_PRC), p_raw, spl07_scale(PRS_PRC), &t,
                          &p) ||
        !isfinite(t) || !isfinite(p) || p < 30000.0 || p > 110000.0)
        return read_failed(s);
    s->fails = 0;
    s->c_t = (float)t;
    s->c_p = (float)(p / 100.0);
    s->c_valid = true;
    if (temp_c)
        *temp_c = s->c_t;
    if (press_hpa)
        *press_hpa = s->c_p;
    return true;
}

bool spl07_get_cached(spl07_t *s, float *temp_c, float *press_hpa) {
    if (!s || !s->c_valid)
        return false;
    if (temp_c)
        *temp_c = s->c_t;
    if (press_hpa)
        *press_hpa = s->c_p;
    return true;
}
