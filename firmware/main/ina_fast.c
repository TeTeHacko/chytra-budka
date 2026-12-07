/* ina_fast.c — bench-only fast INA226 capture (debug builds).
 *
 * cmd/ina_fast "<seconds>[,<window_ms>]" switches the INA226 at bus0 0x40 to
 * its fastest conversions (140 µs shunt + 140 µs bus, no averaging), reads it
 * as fast as bus0 allows (~1 kHz at 100 kHz SCL) and publishes min/max/avg of
 * V and I per window on diag/ina_fast (not retained). The default config is
 * restored at the end. Made to catch a powered board's boot loop / brownout
 * from the outside: another board fed through this bench's shunt (#57).
 * Since #235 the window sums raw register LSBs as integers and also publishes
 * iavg_ma (1 µA steps), isum_raw / vsum_raw and shunt_mohm, so a ~7 mA load
 * reads to the µA and windows pool exactly (see ina_fast_core.h).
 * Since #236 a start while one runs replaces it (new seconds/window, t
 * restarts at 0), "0" or "stop" ends it and restores the default config, and
 * every window carries left_s, the seconds until the capture ends.
 * Since #237 "<s>,<win>,int" selects continuous integration (CVRF-paced,
 * ~98 % shunt integration, gapless; see ina_fast_core.h), and every window
 * carries mode, dt_ms and cfg_fix (the config guard against a re-probe).
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "app_config.h"
#include "i2c_xport.h"
#include "ina_fast_core.h"
#include "mqtt.h"

#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS

extern void mqtt_pub(const char *topic, const char *value);

static const char *TAG = "ina_fast";

#define INA_ADDR     0x40
#define REG_CONFIG   0x00
#define REG_SHUNT    0x01
#define REG_BUS      0x02
#define REG_MASK_EN  0x06
#define TMO_MS       20

/* Capture control (#236): one block under a spinlock, shared by the MQTT
 * command handler and the capture task. The task re-reads the deadline, the
 * window and the mode every window and watches gen inside a window, so a
 * start while running replaces the capture and a stop ends it within one
 * sample. */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static inaf_ctl_t s_ctl;

static uint32_t ctl_snap(int64_t *deadline_us, int *window_ms, int *mode) {
    taskENTER_CRITICAL(&s_mux);
    uint32_t gen = s_ctl.gen;
    if (deadline_us) *deadline_us = s_ctl.deadline_us;
    if (window_ms) *window_ms = s_ctl.window_ms;
    if (mode) *mode = s_ctl.mode;
    taskEXIT_CRITICAL(&s_mux);
    return gen;
}

static esp_err_t rd16(i2c_xport_t *x, uint8_t reg, uint16_t *out) {
    uint8_t rx[2];
    esp_err_t e = i2c_xport_txrx(x, &reg, 1, rx, 2, TMO_MS);
    if (e == ESP_OK) *out = (uint16_t)(rx[0] << 8 | rx[1]);
    return e;
}
static esp_err_t wr16(i2c_xport_t *x, uint8_t reg, uint16_t v) {
    uint8_t tx[3] = {reg, (uint8_t)(v >> 8), (uint8_t)v};
    return i2c_xport_tx(x, tx, 3, TMO_MS);
}

/* One sample into w. fast: read the free-running result as fast as bus0
 * allows. int: wait for CVRF (reading MASK_EN clears it), then read the
 * averaged result once -- one sample per 33.5 ms conversion, none twice,
 * none dropped while the task polls every tick (10 ms). */
static void sample(i2c_xport_t *x, inaf_win_t *w, int mode) {
    uint16_t sh, bu;
    if (mode == INAF_MODE_INT) {
        uint16_t m;
        if (rd16(x, REG_MASK_EN, &m) != ESP_OK) {
            w->err++;
            vTaskDelay(1);
            return;
        }
        if (!(m & INAF_MASK_CVRF)) {
            vTaskDelay(1);
            return;
        }
    }
    if (rd16(x, REG_SHUNT, &sh) != ESP_OK || rd16(x, REG_BUS, &bu) != ESP_OK) {
        w->err++;
        return;
    }
    inaf_add(w, sh, bu);
}

static void task(void *arg) {
    (void)arg;
    int shunt_mohm = (int)app_config_get_int("ina_shunt_mohm");
    if (shunt_mohm <= 0) shunt_mohm = 10;
    char topic[96], buf[INAF_JSON_MAX];
    snprintf(topic, sizeof(topic), "%s/diag/ina_fast", mqtt_topic_base());
    long total = 0;
    for (;;) {   /* once per (re)opened capture; a replace after the deadline loops */
        i2c_xport_t x;
        if (i2c_xport_open(&x, CB_BUS0, INA_ADDR, 100000, 0) != ESP_OK) {
            ESP_LOGW(TAG, "no INA226 at bus0 0x%02x", INA_ADDR);
            break;
        }
        int64_t deadline;
        int win, mode;
        uint32_t gen = ctl_snap(&deadline, &win, &mode);
        uint16_t cfg = inaf_mode_cfg(mode);
        if (wr16(&x, REG_CONFIG, cfg) != ESP_OK) {
            ESP_LOGW(TAG, "no INA226 at bus0 0x%02x", INA_ADDR);
            i2c_xport_close(&x);
            break;
        }
        int64_t t0 = esp_timer_get_time();
        ESP_LOGW(TAG, "capture %d s, %d ms windows, %s", inaf_left_s(t0, deadline), win,
                 inaf_mode_name(mode));
        inaf_win_t w;
        int64_t now;
        while ((now = esp_timer_get_time()) < deadline) {
            const int64_t wstart = now, wend = now + (int64_t)win * 1000;
            inaf_reset(&w);
            w.mode = mode;
            /* Config guard (#237): ina226_probe() (the sensor registry's
             * re-probe) writes the driver's default config; anything that
             * changed ours is undone here, once per window, and counted. */
            uint16_t got;
            if (rd16(&x, REG_CONFIG, &got) == ESP_OK && got != cfg) {
                ESP_LOGW(TAG, "config 0x%04x != 0x%04x, rewriting", got, cfg);
                if (wr16(&x, REG_CONFIG, cfg) == ESP_OK) w.cfg_fix++;
                else w.err++;
            }
            while (esp_timer_get_time() < wend && ctl_snap(NULL, NULL, NULL) == gen)
                sample(&x, &w, mode);
            total += w.n;
            now = esp_timer_get_time();
            w.dt_ms = (int32_t)((now - wstart) / 1000);
            /* A replace/stop cut this window short: it is still published,
             * with the old capture's t and mode and the new left_s (0 after a
             * stop). */
            int new_mode;
            const uint32_t g2 = ctl_snap(&deadline, &win, &new_mode);
            if (inaf_format(buf, sizeof(buf), &w, (int)((now - t0) / 1000), shunt_mohm,
                            inaf_left_s(now, deadline)) >= (int)sizeof(buf))
                ESP_LOGE(TAG, "window JSON truncated");
            mqtt_pub(topic, buf);
            if (g2 != gen) {
                gen = g2;
                if (new_mode != mode && deadline > now) {
                    mode = new_mode;
                    cfg = inaf_mode_cfg(mode);
                    if (wr16(&x, REG_CONFIG, cfg) != ESP_OK)
                        ESP_LOGW(TAG, "mode switch: config write failed (guard retries)");
                }
                t0 = esp_timer_get_time();
                if (deadline > t0)
                    ESP_LOGW(TAG, "capture replaced: %d s, %d ms windows, %s",
                             inaf_left_s(t0, deadline), win, inaf_mode_name(mode));
            }
            vTaskDelay(1);   /* let the rest of the system breathe once per window */
        }
        (void)wr16(&x, REG_CONFIG, INAF_CFG_DEFAULT);
        i2c_xport_close(&x);
        taskENTER_CRITICAL(&s_mux);
        const bool done = inaf_ctl_finish(&s_ctl, esp_timer_get_time());
        taskEXIT_CRITICAL(&s_mux);
        if (done) {
            ESP_LOGW(TAG, "capture done: %ld samples", total);
            vTaskDelete(NULL);
            return;
        }
        /* a start landed between the deadline and the restore: capture again */
    }
    taskENTER_CRITICAL(&s_mux);
    s_ctl.running = false;
    taskEXIT_CRITICAL(&s_mux);
    vTaskDelete(NULL);
}

void ina_fast_cmd(const char *data, int len) {
    char body[32];
    int n = len < (int)sizeof(body) - 1 ? len : (int)sizeof(body) - 1;
    if (n < 0) n = 0;
    memcpy(body, data, n);
    body[n] = 0;
    int sec, win, mode;
    const inaf_cmd_t cmd = inaf_parse(body, &sec, &win, &mode);
    const int64_t now = esp_timer_get_time();
    bool spawn = false, was_running;
    taskENTER_CRITICAL(&s_mux);
    was_running = s_ctl.running;
    if (cmd == INAF_CMD_STOP) (void)inaf_ctl_stop(&s_ctl, now);
    else spawn = inaf_ctl_start(&s_ctl, now, sec, win, mode);
    taskEXIT_CRITICAL(&s_mux);
    if (cmd == INAF_CMD_STOP) {
        ESP_LOGW(TAG, "stop%s", was_running ? "" : ": nothing running");
        return;
    }
    if (!spawn) {
        ESP_LOGW(TAG, "replacing the running capture: %d s, %d ms windows, %s", sec, win,
                 inaf_mode_name(mode));
        return;
    }
    if (xTaskCreatePinnedToCore(task, "ina_fast", 4096, NULL, 3, NULL, 0) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        taskENTER_CRITICAL(&s_mux);
        s_ctl.running = false;
        taskEXIT_CRITICAL(&s_mux);
    }
}

#else
void ina_fast_cmd(const char *data, int len) { (void)data; (void)len; }
#endif
