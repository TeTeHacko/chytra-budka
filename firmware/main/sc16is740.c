/* sc16is740.c — SC16IS740 I²C→UART bridge. See sc16is740.h.
 *
 * NXP SC16IS740/750/760 datasheet: the I²C sub-address byte is
 * (register << 3) | (channel << 1); channel is 0 on the single-UART part.
 * DLL/DLH sit at 0x00/0x01 while LCR[7] = 1; EFR at 0x02 while LCR = 0xBF. */

#include "sc16is740.h"

#include "cb_time.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i2c_xport.h"
#include "log_throttle.h"

static const char *TAG = "sc16is740";

#define R_RHR_THR  0x00
#define R_IER      0x01
#define R_FCR_IIR  0x02
#define R_LCR      0x03
#define R_MCR      0x04
#define R_LSR      0x05
#define R_SPR      0x07
#define R_TXLVL    0x08
#define R_RXLVL    0x09
#define R_IOCTL    0x0E
#define LCR_8N1    0x03
#define LCR_BREAK  0x40
#define LCR_DLAB   0x80
#define I2C_TMO_MS 50

static i2c_xport_t s_x;
static bool s_open, s_ready;
static SemaphoreHandle_t s_lock;
static uint8_t s_lcr = LCR_8N1;

static uint8_t sub(uint8_t reg) { return (uint8_t)(reg << 3); }

static esp_err_t rd(uint8_t reg, uint8_t *v) {
    uint8_t a = sub(reg);
    return i2c_xport_txrx(&s_x, &a, 1, v, 1, I2C_TMO_MS);
}
static esp_err_t wr(uint8_t reg, uint8_t v) {
    uint8_t b[2] = {sub(reg), v};
    return i2c_xport_tx(&s_x, b, 2, I2C_TMO_MS);
}

esp_err_t sc16is740_init(uint32_t baud) {
    if (!s_lock)
        s_lock = xSemaphoreCreateMutex();
    if (s_ready)
        return ESP_OK;
    if (!s_open) {
        if (i2c_xport_open(&s_x, CB_BUS0, SC16IS740_ADDR, 100000, 0) != ESP_OK)
            return ESP_FAIL;
        s_open = true;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* Identity: no ID register — the scratch-pad register must echo two
     * patterns back. */
    uint8_t a = 0, b = 0;
    esp_err_t e = wr(R_SPR, 0x5A);
    if (e == ESP_OK) e = rd(R_SPR, &a);
    if (e == ESP_OK) e = wr(R_SPR, 0xA5);
    if (e == ESP_OK) e = rd(R_SPR, &b);
    if (e != ESP_OK || a != 0x5A || b != 0xA5) {
        i2c_xport_close(&s_x);   /* absent: don't hold a bus0 device handle */
        s_open = false;
        xSemaphoreGive(s_lock);
        LOG_THROTTLED_I(TAG, 600000, "no SC16IS740 at 0x%02x (%s, spr %02X/%02X)", SC16IS740_ADDR,
                        esp_err_to_name(e), a, b);
        return ESP_ERR_NOT_FOUND;
    }
    /* Software reset (IOControl bit 3). The chip NACKs the write while it
     * resets, so the result is ignored. */
    (void)wr(R_IOCTL, 0x08);
    cb_delay_ms(2);

    uint16_t div = sc16is740_divisor(SC16IS740_XTAL, baud);
    s_lcr = LCR_8N1;
    e = wr(R_LCR, LCR_DLAB);
    if (e == ESP_OK) e = wr(0x00, (uint8_t)div);          /* DLL */
    if (e == ESP_OK) e = wr(0x01, (uint8_t)(div >> 8));   /* DLH */
    if (e == ESP_OK) e = wr(R_LCR, s_lcr);
    if (e == ESP_OK) e = wr(R_FCR_IIR, 0x07);             /* FIFO on, both reset */
    if (e == ESP_OK) e = wr(R_IER, 0x00);
    xSemaphoreGive(s_lock);
    if (e != ESP_OK || div == 0) {
        ESP_LOGW(TAG, "configure failed (%s, divisor %u)", esp_err_to_name(e), div);
        return e != ESP_OK ? e : ESP_ERR_INVALID_ARG;
    }
    s_ready = true;
    ESP_LOGI(TAG, "SC16IS740 ready: %lu baud 8N1 (divisor %u)", (unsigned long)baud, div);
    return ESP_OK;
}

bool sc16is740_ready(void) { return s_ready; }

esp_err_t sc16is740_write(const uint8_t *buf, size_t len) {
    if (!s_ready)
        return ESP_ERR_INVALID_STATE;
    esp_err_t e = ESP_OK;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t off = 0;
    int stalls = 0;
    while (off < len && e == ESP_OK) {
        uint8_t room = 0;
        e = rd(R_TXLVL, &room);
        if (e != ESP_OK)
            break;
        if (room == 0) {
            /* 64 bytes at 115200 drain in ~6 ms; 50 ms of no room means TX
             * is held (break) or the clock is dead. */
            if (++stalls > 10) {
                e = ESP_ERR_TIMEOUT;
                break;
            }
            cb_delay_ms(5);
            continue;
        }
        stalls = 0;
        size_t n = len - off < room ? len - off : room;
        if (n > 32)
            n = 32;
        uint8_t tx[33];
        tx[0] = sub(R_RHR_THR);
        for (size_t i = 0; i < n; i++)
            tx[1 + i] = buf[off + i];
        e = i2c_xport_tx(&s_x, tx, n + 1, I2C_TMO_MS);
        off += n;
    }
    xSemaphoreGive(s_lock);
    return e;
}

esp_err_t sc16is740_read(uint8_t *buf, size_t cap, size_t *got) {
    *got = 0;
    if (!s_ready)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t lvl = 0;
    esp_err_t e = rd(R_RXLVL, &lvl);
    size_t n = lvl < cap ? lvl : cap;
    if (e == ESP_OK && n) {
        uint8_t a = sub(R_RHR_THR);
        e = i2c_xport_txrx(&s_x, &a, 1, buf, n, I2C_TMO_MS);
        if (e == ESP_OK)
            *got = n;
    }
    xSemaphoreGive(s_lock);
    return e;
}

esp_err_t sc16is740_set_break(bool on) {
    if (!s_ready)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_lcr = on ? (s_lcr | LCR_BREAK) : (s_lcr & ~LCR_BREAK);
    esp_err_t e = wr(R_LCR, s_lcr);
    xSemaphoreGive(s_lock);
    return e;
}

void sc16is740_service_irq(void) {
    if (!s_ready)
        return;
    uint8_t iir = 0x01, lsr = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    (void)rd(R_FCR_IIR, &iir);
    (void)rd(R_LSR, &lsr);
    xSemaphoreGive(s_lock);
    if (!(iir & 0x01))   /* bit0 = 0: an interrupt is pending */
        LOG_THROTTLED_W(TAG, 60000, "unexpected bridge IRQ (IIR 0x%02X, LSR 0x%02X)", iir, lsr);
}
