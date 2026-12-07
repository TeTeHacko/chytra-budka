/* pump.c — garden pumps + water level. See pump.h. */

#include "pump.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "flat_json.h"
#include "log_throttle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt.h"
#include "pins.h"
#include "power.h"
#include "soil.h"
#include "water_model.h"

static const char *TAG = "pump";

#define LEVEL_SETTLE_MS  20
#define AUTO_CHECK_S     60
#define LEVEL_N          4    /* level.1 … level.4 (pinmap cap) */

extern void mqtt_pub(const char *topic, const char *value);
extern void mqtt_pub_state(const char *topic, const char *value);

typedef struct { int n, s; bool autodose; } req_t;

static bool s_ready;
static int s_slot[PUMP_N + 1];        /* pump.N slot, -1 = not mapped; see any_pump() */
static QueueHandle_t s_q;
static volatile int s_running;        /* 0 = none, else pump number */
static bool s_stop_pending;           /* an OFF write failed: retry */
static wm_pump_t s_wm[PUMP_N + 1];    /* auto-watering state (water_model.c) */

/* level inputs, index = channel (1..LEVEL_N) */
static adc_oneshot_unit_handle_t s_unit;
static struct {
    bool armed, cali_ok;
    int rail;                         /* excitation: pin_<level slot>_pwr */
    adc_channel_t chan;
    adc_cali_handle_t cali;
    int level;                        /* 1 water, 0 empty, -1 unknown */
} s_lvl[LEVEL_N + 1];

static void topic(char *out, size_t cap, const char *suffix) {
    snprintf(out, cap, "%s/%s", mqtt_topic_base(), suffix);
}

static void pub_pump(int n) {
    char t[96], sfx[24];
    snprintf(sfx, sizeof(sfx), "state/pump%d", n);
    topic(t, sizeof(t), sfx);
    mqtt_pub_state(t, s_running == n ? "ON" : "OFF");
    snprintf(sfx, sizeof(sfx), "state/pump%d_lock", n);
    topic(t, sizeof(t), sfx);
    mqtt_pub_state(t, s_wm[n].locked ? "ON" : "OFF");
}

/* level.1 on the historic state/water, level.N on state/waterN. */
static void pub_level(int ch) {
    if (s_lvl[ch].level < 0)
        return;
    char t[96], sfx[16];
    if (ch == 1) snprintf(sfx, sizeof(sfx), "state/water");
    else snprintf(sfx, sizeof(sfx), "state/water%d", ch);
    topic(t, sizeof(t), sfx);
    mqtt_pub_state(t, s_lvl[ch].level ? "ok" : "empty");
}

void pump_publish_state(void) {
    if (!s_ready)
        return;
    for (int n = 1; n <= PUMP_N; n++)
        if (s_slot[n] >= 0) pub_pump(n);
    for (int ch = 1; ch <= LEVEL_N; ch++)
        pub_level(ch);
}

/* Resolve pump.N → slot once. Called before any pin_out: board_init calls
 * pump_safe_off() before pump_init, and a zero-initialised table would
 * mean slot 0 = d0 (whatever is mapped there). */
static bool any_pump(void) {
    static bool done, any;
    if (!done) {
        for (int n = 1; n <= PUMP_N; n++) {
            s_slot[n] = pins_find(PK_PUMP, n);
            any |= s_slot[n] >= 0;
        }
        done = true;
    }
    return any;
}

/* Every mapped pump off. True when every write landed (an expander slot
 * fails until its chip is proven; the pin layer's shadow already says off). */
static bool all_off(void) {
    if (!any_pump()) return true;
    bool ok = true;
    for (int n = 1; n <= PUMP_N; n++)
        if (s_slot[n] >= 0) ok &= pin_out(s_slot[n], false) == ESP_OK;
    return ok;
}

static int read_level(int ch) {
    if (ch < 1 || ch > LEVEL_N || !s_lvl[ch].armed || !app_config_get_bool("level_enabled"))
        return -1;
    int rail = s_lvl[ch].rail;
    if (rail && power_acquire(rail) != ESP_OK)
        return -1;
    vTaskDelay(pdMS_TO_TICKS(LEVEL_SETTLE_MS));
    int acc = 0, k = 0;
    for (int i = 0; i < 8; i++) {
        int raw;
        if (adc_oneshot_read(s_unit, s_lvl[ch].chan, &raw) == ESP_OK) {
            acc += raw;
            k++;
        }
    }
    /* Excitation only while measuring: DC on two wires in water corrodes
     * them (its rail is `demand` in the garden preset). */
    if (rail)
        (void)power_release(rail);
    if (!k)
        return -1;
    int mv;
    if (!s_lvl[ch].cali_ok || adc_cali_raw_to_voltage(s_lvl[ch].cali, acc / k, &mv) != ESP_OK)
        mv = (acc / k) * 3100 / 4095;
    int lvl = mv >= app_config_get_int("level_thr_mv") ? 1 : 0;
    if (lvl != s_lvl[ch].level)
        ESP_LOGI(TAG, "level.%d: %s (%d mV)", ch, lvl ? "water" : "EMPTY", mv);
    s_lvl[ch].level = lvl;
    pub_level(ch);
    return lvl;
}

/* The level that guards pump n: its own level.n, else level.1 (§4.3).
 * 0 = none armed. */
static int guard_of(int n) {
    if (n >= 1 && n <= LEVEL_N && s_lvl[n].armed) return n;
    return s_lvl[1].armed ? 1 : 0;
}

static void event(int n, int s, const char *why, const char *result) {
    char t[96], body[96];
    topic(t, sizeof(t), "event/pump");
    snprintf(body, sizeof(body), "{\"n\":%d,\"s\":%d,\"why\":\"%s\",\"result\":\"%s\"}", n, s, why,
             result);
    mqtt_pub(t, body);
}

/* One run, blocking the pump task for its duration. */
static void run(const req_t *r) {
    const char *why = r->autodose ? "auto" : "cmd";
    if (s_wm[r->n].locked) {
        event(r->n, 0, why, "locked");
        return;
    }
    if (read_level(guard_of(r->n)) == 0) {
        ESP_LOGW(TAG, "pump %d: level.%d empty — not running", r->n, guard_of(r->n));
        event(r->n, 0, why, "empty");
        return;
    }
    int s = r->s;
    int cap = app_config_get_int("pump_max_s");
    if (s > cap)
        s = cap;
    if (s_slot[r->n] < 0) {
        event(r->n, 0, why, "unmapped");
        return;
    }
    if (pin_out(s_slot[r->n], true) != ESP_OK) {
        (void)all_off();
        event(r->n, 0, why, "i2c");
        return;
    }
    s_running = r->n;
    pub_pump(r->n);
    ESP_LOGI(TAG, "pump %d on for %d s (%s)", r->n, s, why);
    int64_t end = esp_timer_get_time() + (int64_t)s * 1000000;
    const char *result = "done";
    while (esp_timer_get_time() < end) {
        req_t q;
        /* n == 0 is a stop; a run request that slipped in before s_running
         * was set is refused — never two pumps at once. */
        if (xQueueReceive(s_q, &q, pdMS_TO_TICKS(200)) == pdTRUE) {
            if (q.n == 0) {
                result = "stopped";
                break;
            }
            event(q.n, 0, "cmd", "busy");
        }
    }
    s_stop_pending = !all_off();
    if (s_stop_pending)
        ESP_LOGE(TAG, "pump %d OFF write FAILED — retrying every second", r->n);
    s_running = 0;
    pub_pump(r->n);
    event(r->n, s, why, result);
}

/* Auto-watering for pump n from soil.n (water_model.c decides). */
static void auto_check(int n) {
    char on_k[12], off_k[12];
    snprintf(on_k, sizeof(on_k), "pump%d_on", n);
    snprintf(off_k, sizeof(off_k), "pump%d_off", n);
    wm_in_t in = {
        .on_pct = (int)app_config_get_int(on_k),
        .off_pct = (int)app_config_get_int(off_k),
        .min_mv = (int)app_config_get_int("soil_min_mv"),
        .now_us = esp_timer_get_time(),
        .gap_us = (int64_t)app_config_get_int("pump_gap_min") * 60 * 1000000,
    };
    if (in.on_pct <= 0 || s_slot[n] < 0)
        return;
    in.have_reading = soil_last_ch(n - 1, &in.mv, &in.pct);
    /* "Written by the operator": the key must exist in NVS; defaults don't
     * count (a wrong dry point waters forever). */
    in.calibrated = app_config_is_set(soil_cal_key(n - 1, false)) &&
                    app_config_is_set(soil_cal_key(n - 1, true));
    switch (wm_decide(&s_wm[n], &in)) {
    case WM_SKIP_UNCAL:
        LOG_THROTTLED_W(TAG, 3600000, "pump %d: soil.%d not calibrated (%s/%s) — no auto-watering",
                        n, n, soil_cal_key(n - 1, false), soil_cal_key(n - 1, true));
        break;
    case WM_SKIP_LOW_MV:
        LOG_THROTTLED_W(TAG, 3600000, "pump %d: soil.%d reads %.0f mV (< soil_min_mv) — "
                                      "unplugged or bone dry, not watering",
                        n, n, (double)in.mv);
        break;
    case WM_LOCKOUT:
        ESP_LOGW(TAG, "pump %d LOCKED OUT: %d doses, moisture stuck at %.0f %% — "
                      "empty bucket or hose off the pot? cmd/pump {\"unlock\":%d}",
                 n, WM_LOCKOUT_DOSES, (double)in.pct, n);
        pub_pump(n);
        event(n, 0, "auto", "lockout");
        break;
    case WM_DOSE: {
        req_t r = {n, (int)app_config_get_int("pump_dose_s"), true};
        ESP_LOGI(TAG, "pump %d: soil.%d at %.0f %% < %d %% — dosing", n, n, (double)in.pct,
                 in.on_pct);
        run(&r);
        break;
    }
    case WM_IDLE:
    default:
        break;
    }
}

static void level_arm(void);

static void pump_task(void *arg) {
    (void)arg;
    /* Safe state first. pump_init tried; until the expander takes the
     * all-off write, keep retrying with backoff (1 s → 30 s) and leave the
     * pumps unavailable. */
    for (int delay_s = 1; !pump_safe_off(); delay_s = delay_s < 30 ? delay_s * 2 : 30) {
        ESP_LOGE(TAG, "expander not answering — pumps forced off not confirmed, retry in %d s",
                 delay_s);
        vTaskDelay(pdMS_TO_TICKS(delay_s * 1000));
    }
    level_arm();
    s_ready = true;
    ESP_LOGI(TAG, "pumps ready, all off (max run %d s)", (int)app_config_get_int("pump_max_s"));
    int64_t next_auto = esp_timer_get_time() + (int64_t)AUTO_CHECK_S * 1000000;
    for (;;) {
        req_t r;
        if (xQueueReceive(s_q, &r, pdMS_TO_TICKS(1000)) == pdTRUE && r.n > 0)
            run(&r);
        if (s_stop_pending) {
            s_stop_pending = !all_off();
            if (!s_stop_pending)
                ESP_LOGW(TAG, "pump OFF write landed after retry");
        }
        int64_t now = esp_timer_get_time();
        if (now >= next_auto) {
            next_auto = now + (int64_t)AUTO_CHECK_S * 1000000;
            for (int ch = 1; ch <= LEVEL_N; ch++)
                (void)read_level(ch);
            for (int n = 1; n <= PUMP_N; n++)
                auto_check(n);
        }
    }
}

static void level_arm(void) {
    for (int ch = 1; ch <= LEVEL_N; ch++) {
        s_lvl[ch].level = -1;
        int slot = pins_find(PK_LEVEL, ch);
        if (slot < 0)
            continue;
        int pin = pm_slot_gpio(slot);   /* ADC: native only */
        adc_unit_t unit;
        s_unit = soil_adc1_unit();
        if (pin < 0 || !s_unit || adc_oneshot_io_to_channel(pin, &unit, &s_lvl[ch].chan) != ESP_OK ||
            unit != ADC_UNIT_1) {
            ESP_LOGW(TAG, "level.%d: slot is not an ADC1 pad — not armed", ch);
            continue;
        }
        adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        if (adc_oneshot_config_channel(s_unit, s_lvl[ch].chan, &ccfg) != ESP_OK)
            continue;
        adc_cali_curve_fitting_config_t cal = {.unit_id = ADC_UNIT_1,
                                               .chan = s_lvl[ch].chan,
                                               .atten = ADC_ATTEN_DB_12,
                                               .bitwidth = ADC_BITWIDTH_DEFAULT};
        s_lvl[ch].cali_ok = adc_cali_create_scheme_curve_fitting(&cal, &s_lvl[ch].cali) == ESP_OK;
        s_lvl[ch].rail = pins_slot_rail(slot);
        s_lvl[ch].armed = true;
        ESP_LOGI(TAG, "level.%d on GPIO%d (excitation %s%d)", ch, pin,
                 s_lvl[ch].rail ? "power." : "fixed, rail ", s_lvl[ch].rail);
    }
    for (int n = 1; n <= PUMP_N; n++)
        if (s_slot[n] >= 0 && !guard_of(n))
            ESP_LOGW(TAG, "pump %d: no level.%d and no level.1 — unguarded", n, n);
}

/* Pumps off. The supplies (Grove ports, level excitation) are demand rails:
 * power_before_sleep() turns them off for a hibernate, and a reading holds
 * one only for its duration. Every path's pump state (#88):
 *   boot       pins_init drives every pump slot off before anything else;
 *              pump_task keeps the pumps unavailable until that is confirmed
 *   hibernate  pins_safe_off (cb_ds.c) + this, via board_before_sleep
 *   restart    pins.c's shutdown handler (expander latches survive a reset)
 *   panic      no handler runs; the next boot's pins_init turns it off
 *   expander   pins.c's readback heal re-applies the shadow (pump off unless
 *    reset     running; a running pump's run() ends it on time either way) */
bool pump_safe_off(void) {
    bool ok = all_off();
    if (ok)
        s_running = 0;
    return ok;
}

void pump_init(void) {
    bool any_level = false;
    for (int ch = 1; ch <= LEVEL_N; ch++) any_level |= pins_find(PK_LEVEL, ch) >= 0;
    if (!any_pump() && !any_level)
        return;
    /* First thing: whatever the last run left on the expander goes off.
     * If the expander doesn't answer now (busy bus, slow power-up), the pump
     * task keeps retrying; pumps stay unavailable until it lands (#88). */
    for (int tries = 0; !pump_safe_off() && tries < 5; tries++)
        vTaskDelay(pdMS_TO_TICKS(100));
    s_q = xQueueCreate(4, sizeof(req_t));
    /* Internal-RAM stack: the task reads NVS-backed config and publishes. */
    if (!s_q || xTaskCreatePinnedToCore(pump_task, "pump", 3584, NULL, 3, NULL, 0) != pdPASS) {
        ESP_LOGE(TAG, "task create failed — pumps disabled");
        return;
    }
}

bool pump_ready(void) { return s_ready; }

esp_err_t pump_run(int n, int seconds) {
    if (!s_ready || n < 1 || n > PUMP_N || seconds < 1)
        return ESP_ERR_INVALID_ARG;
    if (s_running || s_wm[n].locked)
        return ESP_ERR_INVALID_STATE;
    req_t r = {n, seconds, false};
    return xQueueSend(s_q, &r, 0) == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

void pump_stop_all(void) {
    if (!s_ready)
        return;
    req_t r = {0, 0, false};
    (void)xQueueSend(s_q, &r, 0);   /* wakes a running pump's wait loop */
    if (!all_off())
        s_stop_pending = true;
}

esp_err_t pump_unlock(int n) {
    if (n < 1 || n > PUMP_N)
        return ESP_ERR_INVALID_ARG;
    wm_unlock(&s_wm[n]);
    if (s_ready)
        pub_pump(n);
    ESP_LOGI(TAG, "pump %d unlocked", n);
    return ESP_OK;
}

int pump_water_level(void) { return s_lvl[1].level; }

int pump_running(void) { return s_running; }

bool pump_mapped(int n) { return n >= 1 && n <= PUMP_N && any_pump() && s_slot[n] >= 0; }

bool pump_locked(int n) { return n >= 1 && n <= PUMP_N && s_wm[n].locked; }

/* "<key>": <int> in a flat JSON object; false when absent. */
static bool json_int(const char *json, const char *key, int *out) {
    char pat[16];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p)
        return false;
    p = strchr(p + strlen(pat), ':');
    if (!p)
        return false;
    char *end;
    long v = strtol(p + 1, &end, 10);
    if (end == p + 1)
        return false;
    *out = (int)v;
    return true;
}

void pump_handle_cmd(const char *json, int len) {
    char buf[96];
    if (len < 0 || len >= (int)sizeof(buf))
        return;
    memcpy(buf, json, (size_t)len);
    buf[len] = 0;
    int n, s;
    if (fj_bool_true(buf, "stop")) {
        ESP_LOGI(TAG, "cmd/pump: stop");
        pump_stop_all();
    } else if (json_int(buf, "unlock", &n)) {
        (void)pump_unlock(n);
    } else if (json_int(buf, "n", &n) && json_int(buf, "s", &s)) {
        esp_err_t e = pump_run(n, s);
        ESP_LOGI(TAG, "cmd/pump: pump %d for %d s → %s", n, s, esp_err_to_name(e));
        if (e != ESP_OK)
            event(n, 0, "cmd", pump_locked(n) ? "locked" : "refused");
    } else {
        ESP_LOGW(TAG, "cmd/pump: want {\"n\":1,\"s\":10} | {\"stop\":true} | {\"unlock\":1}");
    }
}
