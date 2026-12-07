/* mc_link.c — one-way telemetry line to a MeshCore sensor node. See mc_link.h. */
#include "mc_link.h"

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "pinmap.h"
#include "ble.h"
#include "ble_store.h"
#include "board.h"
#include "device_id.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "log_throttle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pir.h"
#include "sc16is740.h"
#include "sensors.h"
#include "i2c_bus.h"

static const char *TAG = "mc_link";

#define MC_LINK_UART      UART_NUM_1   /* UART2 belongs to uart_servo */
#define MC_LINK_BAUD      115200
#define MC_LINK_PERIOD_S  30
#define MC_LINK_LINE_MAX  256
/* Snapshot size: ble_snapshot lists the connected meters first, so the
 * connection count covers every meter that can be streaming. */
#if CONFIG_CHYTRA_BUDKA_BLE
#define MC_LINK_SNAP CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#else
#define MC_LINK_SNAP 1
#endif
#define MC_LINK_MAX_METER_NO 9  /* the key suffix is a single digit */

/* Append "key=<fmt>" with a leading space; silently stops when full (the
 * caller checks the final length). */
static size_t put(char *out, size_t sz, size_t n, const char *fmt, ...) {
    if (n >= sz) return n;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(out + n, sz - n, fmt, ap);
    va_end(ap);
    return (w < 0) ? n : n + (size_t)w;
}

static size_t put_chan(char *out, size_t sz, size_t n, const char *key, const char *id,
                       const char *obj, const char *fmt) {
    float v;
    if (!cb_sensor_chan(id, obj, &v) || !isfinite(v)) return n;
    n = put(out, sz, n, " %s=", key);
    return put(out, sz, n, fmt, v);
}

/* 1-based rank of `id` among the saved BLE devices sorted by id; 0 if the
 * device is not saved (the firmware only connects to saved meters anyway). */
static int meter_number(const char *id) {
    if (!ble_store_is_saved(id)) return 0;
    int rank = 1;
    char other[BLE_STORE_ID_CAP], name[BLE_STORE_NAME_CAP];
    for (int i = 0; ble_store_list(i, other, sizeof(other), name, sizeof(name)); i++)
        if (strcmp(other, id) < 0) rank++;
    return rank;
}

size_t mc_link_format(char *out, size_t out_sz) {
    if (!out || out_sz < 16) return 0;
    size_t n = put(out, out_sz, 0, "CB1 id=%s", device_id_suffix());

    n = put_chan(out, out_sz, n, "t", "sht0", "temp", "%.1f");
    n = put_chan(out, out_sz, n, "h", "sht0", "humidity", "%.0f");
    float pv;
    if (cb_sensor_chan("bmp", "pressure", &pv) && isfinite(pv))
        n = put(out, out_sz, n, " p=%.1f", pv);
    else   /* rev4: the on-board SPL07 */
        n = put_chan(out, out_sz, n, "p", "spl", "pressure_spl", "%.1f");

    /* Every streaming UC96. Meter k = the meter's position among the SAVED
     * BLE devices sorted by id (1-based) — the saved set only changes when the
     * operator saves/forgets a device, so a meter keeps its number (and the
     * receiver's channel) while another one drops out or reconnects. */
    ble_dev_view_t devs[MC_LINK_SNAP];
    int nd = ble_snapshot(devs, MC_LINK_SNAP);
    for (int i = 0; i < nd; i++) {
        if (devs[i].kind != BLE_DEV_UC96 || !devs[i].has_uc96) continue;
        if (devs[i].conn_state != BLE_CONN_STREAMING) continue;
        if (devs[i].age_s < 0 || devs[i].age_s > 60) continue;  /* no fresh frame */
        int k = meter_number(devs[i].id);
        if (k < 1 || k > MC_LINK_MAX_METER_NO) continue;
        const ble_uc96_reading_t *r = &devs[i].uc96;
        n = put(out, out_sz, n, " v%d=%.2f i%d=%.3f w%d=%.2f wh%d=%.2f", k, r->voltage_v, k,
                r->current_a, k, r->power_w, k, r->energy_wh);
    }

    if (pir_ready()) n = put(out, out_sz, n, " mot=%lu", (unsigned long)pir_motion_count());
    n = put(out, out_sz, n, " up=%lu", (unsigned long)(esp_timer_get_time() / 1000000));

    /* NMEA-style checksum over everything after the first byte. */
    if (n + 6 > out_sz) return 0;
    uint8_t cs = 0;
    for (size_t k = 1; k < n; k++) cs ^= (uint8_t)out[k];
    n = put(out, out_sz, n, "*%02X\r\n", cs);
    return (n < out_sz) ? n : 0;
}

/* rev4: the line goes out through the SC16IS740 I²C→UART bridge (the
 * XIAO has no pin left for it). */
static bool s_bridge;

static void mc_link_task(void *arg) {
    (void)arg;
    char line[MC_LINK_LINE_MAX];
    for (;;) {
        size_t n = mc_link_format(line, sizeof(line));
        if (n && !s_bridge) {
            uart_write_bytes(MC_LINK_UART, line, n);
        } else if (n && !i2c_bus0_quiet()) {   /* #211 debug: bus0 left to the BQ */
            esp_err_t e = sc16is740_write((const uint8_t *)line, n);
            if (e != ESP_OK)
                ESP_LOGW(TAG, "bridge write: %s (radio off / held in break?)", esp_err_to_name(e));
            /* Nothing listens to the radio's TX yet: drain the RX FIFO so it
             * can't overflow. Logged at INFO (once a minute, first bytes
             * printable) so a J10 TX↔RX loopback is visible at bring-up. */
            uint8_t rx[64];
            size_t got;
            while (sc16is740_read(rx, sizeof(rx), &got) == ESP_OK && got) {
                char head[25];
                size_t k = 0;
                for (; k < got && k < sizeof(head) - 1; k++)
                    head[k] = (rx[k] >= 0x20 && rx[k] < 0x7f) ? (char)rx[k] : '.';
                head[k] = '\0';
                LOG_THROTTLED_I(TAG, 60000, "radio said %u B: \"%s\"", (unsigned)got, head);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MC_LINK_PERIOD_S * 1000));
    }
}

static esp_err_t start_task(void) {
    /* Stack in INTERNAL RAM: meter_number() reads the saved-device list from
     * NVS, i.e. flash, and a flash read with a PSRAM stack asserts
     * (esp_task_stack_is_sane_cache_disabled) — that crash-looped the bench. */
    if (xTaskCreatePinnedToCore(mc_link_task, "mc_link", 3584, NULL, 2, NULL, tskNO_AFFINITY) !=
        pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t mc_link_init(void) {
    int pin = app_config_pin_for_first("mc_tx");
    /* Transport (PINMAP_V2 §7): a pad mapped to mc_tx = native UART; else the
     * SC16IS740 bridge at 0x48 — probed only when a radio rail (mc_pwr) or an
     * expander is configured, because ADS1115 / LM75 / INA226 can sit at
     * 0x48 on a classic board and the probe writes registers. No board check. */
    bool bridge_board = app_config_get_int("mc_pwr") > 0;
    for (int k = 1; k <= PM_XP_MAX && !bridge_board; k++) {
        char key[12];
        snprintf(key, sizeof(key), "xp%d_type", k);
        bridge_board = app_config_get_int(key) != XP_NONE;
    }
    if (pin < 0 && bridge_board) {
        esp_err_t e = sc16is740_init(MC_LINK_BAUD);
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "rev4: SC16IS740 bridge not found (%s) — module idle",
                     esp_err_to_name(e));
            return ESP_OK;
        }
        /* The bridge init soft-resets it, which clears a TX break. If the
         * radio's 5 V is off right now (a hibernate wake with the rail off,
         * or any reset), TX would idle high and back-power the nRF through
         * R28 — hold it in break until the rail comes back (REV4_PORT.md §4). */
        if (board_radio_is_off())
            (void)sc16is740_set_break(true);
        s_bridge = true;
        e = start_task();
        if (e == ESP_OK)
            ESP_LOGI(TAG, "MeshCore link via SC16IS740 (%d baud, every %d s)", MC_LINK_BAUD,
                     MC_LINK_PERIOD_S);
        return e;
    }
    if (pin < 0) {
        ESP_LOGI(TAG, "no pad mapped to mc_tx — module idle");
        return ESP_OK;
    }
    const uart_config_t cfg = {
        .baud_rate = MC_LINK_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    /* TX-only: the RX buffer is the driver's mandatory minimum, the TX side
     * is unbuffered (uart_write_bytes blocks until the line is in the FIFO —
     * ~17 ms for a full line at 115200, fine for a 30 s cadence). */
    esp_err_t err = uart_driver_install(MC_LINK_UART, UART_HW_FIFO_LEN(MC_LINK_UART) * 2, 0, 0,
                                        NULL, 0);
    if (err == ESP_OK) err = uart_param_config(MC_LINK_UART, &cfg);
    if (err == ESP_OK)
        err = uart_set_pin(MC_LINK_UART, pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE,
                           UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART1 setup on GPIO%d failed: %s", pin, esp_err_to_name(err));
        return err;
    }
    if (start_task() != ESP_OK)
        return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "MeshCore link on GPIO%d (UART1 TX, %d baud, every %d s)", pin, MC_LINK_BAUD,
             MC_LINK_PERIOD_S);
    return ESP_OK;
}
