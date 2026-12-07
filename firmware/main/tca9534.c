/* tca9534.c — see tca9534.h. */

#include "tca9534.h"

#include "esp_log.h"
#include "i2c_xport.h"

static const char *TAG = "tca9534";

#define REG_POL    0x02
#define REG_CFG    0x03
#define I2C_TMO_MS 50

esp_err_t tca9534_probe(uint8_t addr) {
    i2c_xport_t x;
    if (i2c_xport_open(&x, CB_BUS0, addr, 100000, 0) != ESP_OK)
        return ESP_FAIL;
    /* Identity: no ID register. Polarity-inversion (0x02) resets to 0x00 and
     * config (0x03) to 0xFF — plausible enough that 0x20 is a TCA9534 and
     * not something else. */
    uint8_t reg = REG_POL, pol = 0xAA, cfg = 0;
    esp_err_t e = i2c_xport_txrx(&x, &reg, 1, &pol, 1, I2C_TMO_MS);
    reg = REG_CFG;
    if (e == ESP_OK)
        e = i2c_xport_txrx(&x, &reg, 1, &cfg, 1, I2C_TMO_MS);
    i2c_xport_close(&x);
    if (e != ESP_OK || pol != 0x00) {
        ESP_LOGI(TAG, "no TCA9534 at 0x%02x (%s)", addr, esp_err_to_name(e));
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "TCA9534 at 0x%02x (config 0x%02X)", addr, cfg);
    return ESP_OK;
}
