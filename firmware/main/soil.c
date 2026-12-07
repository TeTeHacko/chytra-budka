/* soil.c — Grove Soil Moisture on the "soil" pin function. See soil.h.
 *
 * The probe is a plain resistive divider: SIG voltage rises with
 * moisture (≈0 mV in dry air, ~1.5–2 V in saturated soil at 3V3).
 * There is no presence detection possible on an analog pin — a
 * floating input reads plausible garbage — so soil_enabled doubles as
 * the operator's "it is physically wired" statement, same contract as
 * reed_enabled. (The garden board has a 1 M pull-down per port, so an
 * empty port reads ~0 mV there.) */

#include "soil.h"

#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt.h"
#include "oled.h"
#include "pins.h"
#include "power.h"
#include "water_model.h"

static const char *TAG = "soil";

#define SOIL_AVG_SAMPLES   16
#define SOIL_POLL_S_MIN    1
/* Sampling boost while the OLED ENV page is on-screen — see sonar.c;
 * same contract: the boost feeds the panel, MQTT keeps soil_poll_s. */
#define SOIL_BOOST_POLL_MS 500
/* Switched supply (pin_<slot>_pwr, e.g. a garden Grove port): rail on →
 * reading. The port's 100 nF and the probe settle
 * in well under a millisecond; 50 ms also covers a Grove module with its
 * own regulator. */
#define SOIL_POWER_SETTLE_MS 50

/* Calibration knobs per channel: index ch = soil.(ch+1) (PINMAP_V2 §4.4). */
static const char *const DRY_KEY[SOIL_MAX_CH] = {"soil1_dry", "soil2_dry", "soil3_dry",
                                                 "soil4_dry"};
static const char *const WET_KEY[SOIL_MAX_CH] = {"soil1_wet", "soil2_wet", "soil3_wet",
                                                 "soil4_wet"};
static const char *const V5_KEY[SOIL_MAX_CH] = {"soil1_5v", "soil2_5v", "soil3_5v", "soil4_5v"};

/* ADC plumbing is created once and kept for the process lifetime (a
 * second adc_oneshot_new_unit on the same unit fails, so a disable→
 * enable cycle must not recreate it). The poll task is what starts and
 * stops with the soil_enabled gate. */
static adc_oneshot_unit_handle_t s_unit;
static adc_cali_handle_t         s_cali[SOIL_MAX_CH];
static adc_channel_t             s_chan[SOIL_MAX_CH];
static bool                      s_cali_ok[SOIL_MAX_CH];
static int                       s_pin[SOIL_MAX_CH];
static bool                      s_on[SOIL_MAX_CH];   /* channel armed */
static int                       s_n;                 /* armed channels */
static bool                      s_adc_ready;
static int                       s_rail[SOIL_MAX_CH];   /* pin_<slot>_pwr, 0 = always powered */
static SemaphoreHandle_t         s_lock;       /* one conversion (+ port power) at a time */
static atomic_bool               s_armed = ATOMIC_VAR_INIT(false);
static atomic_bool               s_should_stop = ATOMIC_VAR_INIT(false);

/* Cache for the HTML page / pump logic (poll task writes, others read). */
static _Atomic uint32_t s_last_mv_bits[SOIL_MAX_CH], s_last_pct_bits[SOIL_MAX_CH];
static atomic_bool      s_have_last[SOIL_MAX_CH];

static uint32_t f2bits(float f) { uint32_t b; memcpy(&b, &f, sizeof(b)); return b; }
static float bits2f(uint32_t b) { float f; memcpy(&f, &b, sizeof(f)); return f; }

/* Poll task: one averaged conversion per channel + publish every
 * soil_poll_s (read live, so the operator can speed it up while
 * calibrating). Analog moisture drifts on garden timescales normally, but
 * during dry/wet calibration the operator IS the signal — a telemetry-tick
 * cadence (minutes) made the readout look random; seconds make it live. */
static void soil_task(void *arg) {
    (void)arg;
    int64_t last_pub_us = 0;
    while (true) {
        int32_t period_s = app_config_get_int("soil_poll_s");
        if (period_s < SOIL_POLL_S_MIN)
            period_s = SOIL_POLL_S_MIN;
        /* Cache (OLED/HTML) is fresh every sample; MQTT stays at the
         * soil_poll_s cadence even under the OLED boost. */
        int64_t now = esp_timer_get_time();
        bool pub = now - last_pub_us >= (int64_t)period_s * 1000000LL;
        for (int ch = 0; ch < SOIL_MAX_CH; ch++) {
            float mv, pct;
            if (s_on[ch] && soil_read_ch(ch, &mv, &pct) && pub)
                mqtt_publish_soil_ch(ch, mv, pct);
        }
        if (pub)
            last_pub_us = now;

        /* Sleep: ~2 Hz while the OLED ENV page is up, else the knob
         * period in 1 s slices with an early exit when it comes up. */
        if (oled_env_page_visible()) {
            vTaskDelay(pdMS_TO_TICKS(SOIL_BOOST_POLL_MS));
            if (atomic_load(&s_should_stop))
                goto stop;
        } else {
            for (int32_t sec = 0; sec < period_s; sec++) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                if (atomic_load(&s_should_stop))
                    goto stop;
                if (oled_env_page_visible())
                    break;
            }
        }
        continue;
stop:
        atomic_store(&s_armed, false);
        atomic_store(&s_should_stop, false);
        ESP_LOGI(TAG, "task exiting (soil_enabled=OFF)");
        vTaskDeleteWithCaps(NULL);
        return;
    }
}

/* Arm the ADC channel for every pad carrying "soil" + spawn the poll
 * task. Idempotent; caller has already checked the soil_enabled gate. */
static esp_err_t soil_start(void) {
    if (atomic_load(&s_armed))
        return ESP_OK;
    if (s_adc_ready)
        goto spawn;   /* re-enable after a live OFF — ADC survives */

    /* Channel N = the pad mapped to soil.N; its index is fixed (N-1), so an
     * unmapped soil.1 doesn't shift soil.2 into channel 1's calibration and
     * topics (#86). Each probe's supply is the rail on its own slot (F2). */
    int slots[SOIL_MAX_CH], pins[SOIL_MAX_CH], any = 0;
    for (int ch = 0; ch < SOIL_MAX_CH; ch++) {
        slots[ch] = pins_find(PK_SOIL, ch + 1);
        pins[ch] = slots[ch] >= 0 ? pm_slot_gpio(slots[ch]) : -1;   /* ADC: native only */
        any |= slots[ch] >= 0;
    }
    if (!any) {
        ESP_LOGI(TAG, "no GPIO mapped to 'soil' in pin map — module idle");
        return ESP_OK;
    }

    s_unit = soil_adc1_unit();
    if (!s_unit)
        return ESP_FAIL;
    esp_err_t err;
    s_lock = xSemaphoreCreateMutex();
    for (int ch = 0; ch < SOIL_MAX_CH; ch++) {
        if (slots[ch] < 0) continue;
        /* GPIO → ADC unit/channel. The pin map refuses non-ADC1 pads for
         * "soil"; an expander slot has no GPIO at all — skip loudly rather
         * than misread. (ADC2 is unusable: arbitrated against WiFi.) */
        adc_unit_t unit;
        adc_channel_t chan;
        err = pins[ch] < 0 ? ESP_ERR_NOT_SUPPORTED : adc_oneshot_io_to_channel(pins[ch], &unit, &chan);
        if (err != ESP_OK || unit != ADC_UNIT_1) {
            ESP_LOGW(TAG, "soil.%d: slot is not an ADC1 pad — map 'soil' to d0..d5 "
                          "(GPIO1..6); channel skipped", ch + 1);
            continue;
        }
        /* 12 dB attenuation ⇒ usable range ~0..3.1 V, covering the
         * probe's full swing at 3V3 supply (and a 5 V port behind its
         * 13/23 divider). */
        adc_oneshot_chan_cfg_t ccfg = {
            .atten    = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        err = adc_oneshot_config_channel(s_unit, chan, &ccfg);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "adc channel config GPIO%d: %s", pins[ch], esp_err_to_name(err));
            continue;
        }
        adc_cali_curve_fitting_config_t cal = {
            .unit_id  = ADC_UNIT_1,
            .chan     = chan,
            .atten    = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        s_cali_ok[ch] = (adc_cali_create_scheme_curve_fitting(&cal, &s_cali[ch]) == ESP_OK);
        if (!s_cali_ok[ch])
            ESP_LOGW(TAG, "no eFuse ADC calibration — falling back to linear mV");
        s_pin[ch] = pins[ch];
        s_chan[ch] = chan;
        s_rail[ch] = pins_slot_rail(slots[ch]);
        s_on[ch] = true;
        s_n++;
    }
    if (s_n == 0)
        return ESP_OK;
    s_adc_ready = true;

spawn:
    /* CPU0 like the other cheap poll tasks; 3 KB covers the esp_mqtt
     * outbox-enqueue path called from the loop. Stack in PSRAM (#113): with
     * BLE on, these 3 KB of internal RAM were what pushed esp-aes's DMA
     * buffer into OOM (HTTPS + broker TLS failing, 30-min soak 0–3/10 vs
     * 10/10 without soil). The task never touches flash (ADC, config cache,
     * MQTT enqueue), so a PSRAM stack is safe. */
    if (xTaskCreatePinnedToCoreWithCaps(soil_task, "soil", 3072, NULL, tskIDLE_PRIORITY + 1,
                                        NULL, /*core*/ 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGW(TAG, "task create failed");
        return ESP_ERR_NO_MEM;
    }
    atomic_store(&s_armed, true);
    for (int ch = 0; ch < SOIL_MAX_CH; ch++) {
        if (!s_on[ch]) continue;
        char sup[12] = "fixed";
        if (s_rail[ch]) snprintf(sup, sizeof(sup), "power.%d", s_rail[ch]);
        ESP_LOGI(TAG, "soil.%d armed on GPIO%d (ADC1_CH%d, %s cal, supply %s)", ch + 1,
                 s_pin[ch], (int)s_chan[ch], s_cali_ok[ch] ? "curve-fit" : "linear", sup);
    }
    ESP_LOGI(TAG, "poll %" PRId32 " s", app_config_get_int("soil_poll_s"));
    /* Seed the cache once so the OLED/HTML show a value right away
     * (the task's first publish may still be waiting for MQTT). */
    float mv, pct;
    for (int ch = 0; ch < SOIL_MAX_CH; ch++)
        if (s_on[ch]) (void)soil_read_ch(ch, &mv, &pct);
    return ESP_OK;
}

esp_err_t soil_init(void) {
    if (!app_config_get_bool("soil_enabled")) {
        ESP_LOGI(TAG, "soil_enabled=OFF — skipping init");
        return ESP_OK;
    }
    return soil_start();
}

void soil_apply_config(void) {
    bool want_on = app_config_get_bool("soil_enabled");
    bool is_on   = atomic_load(&s_armed);
    if (want_on && !is_on) {
        ESP_LOGI(TAG, "soil_enabled flipped ON live — arming");
        (void)soil_start();
    } else if (!want_on && is_on) {
        ESP_LOGI(TAG, "soil_enabled flipped OFF live — requesting task exit");
        atomic_store(&s_should_stop, true);
    }
}

adc_oneshot_unit_handle_t soil_adc1_unit(void) {
    static adc_oneshot_unit_handle_t unit;
    if (!unit) {
        adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };
        esp_err_t err = adc_oneshot_new_unit(&ucfg, &unit);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "adc_oneshot_new_unit: %s", esp_err_to_name(err));
            unit = NULL;
        }
    }
    return unit;
}

bool soil_ready(void) { return atomic_load(&s_armed); }

int soil_channels(void) { return atomic_load(&s_armed) ? s_n : 0; }

bool soil_has_ch(int ch) {
    return atomic_load(&s_armed) && ch >= 0 && ch < SOIL_MAX_CH && s_on[ch];
}

bool soil_read_ch(int ch, float *out_mv, float *out_pct) {
    if (!soil_has_ch(ch) || !app_config_get_bool("soil_enabled"))
        return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool powered = s_rail[ch] && power_acquire(s_rail[ch]) == ESP_OK;
    if (s_rail[ch] && !powered) {
        xSemaphoreGive(s_lock);
        return false;   /* supply rail not mapped: an unpowered probe reads 0 = "dry" */
    }
    if (powered)
        vTaskDelay(pdMS_TO_TICKS(SOIL_POWER_SETTLE_MS));
    int acc = 0, n = 0;
    for (int i = 0; i < SOIL_AVG_SAMPLES; i++) {
        int raw;
        if (adc_oneshot_read(s_unit, s_chan[ch], &raw) == ESP_OK) {
            acc += raw;
            n++;
        }
    }
    if (powered)
        (void)power_release(s_rail[ch]);
    xSemaphoreGive(s_lock);
    if (n == 0)
        return false;

    int raw_avg = acc / n;
    int adc_mv;
    if (s_cali_ok[ch]) {
        if (adc_cali_raw_to_voltage(s_cali[ch], raw_avg, &adc_mv) != ESP_OK)
            return false;
    } else {
        adc_mv = raw_avg * 3100 / 4095;  /* uncalibrated linear, 12 dB ≈ 3.1 V FS */
    }
    /* The probe's own mV (a 5 V port is behind its 13/23 divider), then %
     * from the operator's two-point calibration; degenerate knobs (wet ≤
     * dry) ⇒ NAN so the publisher skips it while raw mV still flows. */
    float mv = wm_probe_mv(adc_mv, app_config_get_bool(V5_KEY[ch]));
    float pct = wm_pct(mv, app_config_get_int(DRY_KEY[ch]), app_config_get_int(WET_KEY[ch]));

    *out_mv = mv;
    *out_pct = pct;
    atomic_store(&s_last_mv_bits[ch], f2bits(mv));
    atomic_store(&s_last_pct_bits[ch], f2bits(pct));
    atomic_store(&s_have_last[ch], true);
    return true;
}

bool soil_last_ch(int ch, float *out_mv, float *out_pct) {
    if (ch < 0 || ch >= SOIL_MAX_CH || !atomic_load(&s_have_last[ch]))
        return false;
    *out_mv = bits2f(atomic_load(&s_last_mv_bits[ch]));
    *out_pct = bits2f(atomic_load(&s_last_pct_bits[ch]));
    return true;
}

const char *soil_cal_key(int ch, bool wet) {
    if (ch < 0 || ch >= SOIL_MAX_CH) return NULL;
    return wet ? WET_KEY[ch] : DRY_KEY[ch];
}

bool soil_read(float *out_mv, float *out_pct) { return soil_read_ch(0, out_mv, out_pct); }

bool soil_last(float *out_mv, float *out_pct) { return soil_last_ch(0, out_mv, out_pct); }
