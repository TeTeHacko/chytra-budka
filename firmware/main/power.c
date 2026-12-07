/* power.c — see power.h and PINMAP_V2.md §6. */
#include "power.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "app_main_exports.h"
#include "battery.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mqtt.h"
#include "pinmap.h"
#include "pins.h"

static const char *TAG = "power";


extern void mqtt_pub_state(const char *topic, const char *value);

static pwr_rail_t          s_rail[PWR_RAILS + 1];
static int                 s_slot[PWR_RAILS + 1];   /* -1 = unmapped */
static bool                s_on[PWR_RAILS + 1];
static const power_hooks_t *s_hooks[PWR_RAILS + 1];
static esp_timer_handle_t  s_cycle_t[PWR_RAILS + 1];
static SemaphoreHandle_t   s_lock;
static bool                s_cutoff;                /* last low-battery verdict */
static bool                s_up;
static volatile bool       s_dirty;                 /* state/power behind: tick publishes */

static bool valid(int ch) { return ch >= 1 && ch <= PWR_RAILS; }

static pwr_mode_t mode_cfg(int ch) {
    char key[12];
    snprintf(key, sizeof(key), "pwr%d_mode", ch);
    int m = (int)app_config_get_int(key);
    return (m >= 0 && m < PWR_MODE__COUNT) ? (pwr_mode_t)m : PWR_MODE_OFF;
}

static pwr_env_t env_now(bool hibernate) {
    pwr_env_t e = {hibernate, s_cutoff, battery_ready() || app_board_is_rev4(app_config_board())};
    return e;
}

bool power_boot_level(int ch) {
    if (!valid(ch)) return false;
    pwr_rail_t r = {.mode = mode_cfg(ch), .ovr = PWR_OVR_NONE, .refs = 0};
    /* awake; the cut-off as latched before the last sleep (#183), so a
     * lowbat rail doesn't pulse on at every cut-off wake */
    pwr_env_t e = {false, battery_cutoff_latched(), false};
    return pwr_want(&r, &e);
}

/* Drive one rail to `want`, with its hooks. Caller holds s_lock. */
static void drive(int ch, bool want) {
    if (s_slot[ch] < 0 || s_on[ch] == want) return;
    const power_hooks_t *h = s_hooks[ch];
    if (!want && h && h->pre_off) h->pre_off(ch);
    esp_err_t e = pin_out(s_slot[ch], want);
    if (e != ESP_OK) {
        /* Expander not proven yet: pins.c's shadow already holds the new
         * level and its retry/heal writes it. Track the intent. */
        ESP_LOGW(TAG, "power.%d → %s: %s (applied when the expander answers)", ch,
                 want ? "on" : "off", esp_err_to_name(e));
    }
    s_on[ch] = want;
    s_dirty = true;
    if (want && h && h->post_on) h->post_on(ch);
    ESP_LOG_LEVEL_LOCAL(s_rail[ch].mode == PWR_MODE_DEMAND && s_rail[ch].ovr == PWR_OVR_NONE
                            ? ESP_LOG_DEBUG : ESP_LOG_INFO,
                        TAG, "power.%d %s (%s%s, %u holder%s)", ch, want ? "on" : "off",
             PWR_MODE_LABELS[s_rail[ch].mode],
             s_rail[ch].ovr == PWR_OVR_ON ? ", forced on" : s_rail[ch].ovr == PWR_OVR_OFF ? ", forced off" : "",
             s_rail[ch].refs, s_rail[ch].refs == 1 ? "" : "s");
}

/* Re-evaluate every rail; publish if anything changed. Caller holds s_lock. */
static bool follow_all(bool hibernate) {
    pwr_env_t env = env_now(hibernate);
    bool changed = false;
    for (int ch = 1; ch <= PWR_RAILS; ch++) {
        if (s_slot[ch] < 0) continue;
        bool want = pwr_want(&s_rail[ch], &env);
        if (want != s_on[ch]) {
            drive(ch, want);
            changed = true;
        }
    }
    return changed;
}

static void cycle_done(void *arg) {
    int ch = (int)(intptr_t)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* back to the state before the cycle (#209): its override as it was. A
     * cycle used to end in "no override", which left an `off`-mode rail that
     * was forced on (the rev4 7-seg rails) switched off for good. */
    if (pwr_cycle_end(&s_rail[ch])) (void)follow_all(false);
    xSemaphoreGive(s_lock);
    /* esp_timer task: small stack — drive() marked it dirty, and the main
     * loop's power_publish_if_dirty() (10 Hz) sends it within ~100 ms. It used
     * to wait for the 10 s tick, so a cycle's end showed up to 10 s late in
     * the manager (#209). */
}

void power_init(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    bool any_lowbat = false;
    for (int ch = 1; ch <= PWR_RAILS; ch++) {
        s_slot[ch] = pins_find(PK_POWER, ch);
        s_rail[ch] = (pwr_rail_t){.mode = mode_cfg(ch), .ovr = PWR_OVR_NONE};
        /* pins_init() already put the slot at power_boot_level(). */
        s_on[ch] = s_slot[ch] >= 0 && power_boot_level(ch);
        if (s_slot[ch] < 0) continue;
        char name[PM_SLOT_NAME_MAX];
        pm_slot_name(s_slot[ch], name);
        ESP_LOGI(TAG, "power.%d on %s: %s, %s", ch, name, PWR_MODE_LABELS[s_rail[ch].mode],
                 s_on[ch] ? "on" : "off");
        if (s_rail[ch].mode == PWR_MODE_LOWBAT) any_lowbat = true;
        if (s_cycle_t[ch] == NULL) {
            esp_timer_create_args_t a = {.callback = cycle_done, .arg = (void *)(intptr_t)ch,
                                         .name = "pwr_cycle"};
            (void)esp_timer_create(&a, &s_cycle_t[ch]);
        }
    }
    if (any_lowbat && !(battery_ready() || app_board_is_rev4(app_config_board())))
        ESP_LOGW(TAG, "a rail is in `lowbat` mode but this board has no battery monitor — "
                      "it acts as `on`");
    s_up = true;
}

bool power_mapped(int ch) { return s_up && valid(ch) && s_slot[ch] >= 0; }

bool power_is_on(int ch) { return power_mapped(ch) && s_on[ch]; }

esp_err_t power_acquire(int ch) {
    if (!power_mapped(ch)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = pwr_acquire(&s_rail[ch]);
    (void)follow_all(false);
    xSemaphoreGive(s_lock);
    /* No publish here: this runs on the consumer's task (soil: 3 KB stack)
     * and a demand rail toggles on every reading. power_tick publishes. */
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t power_release(int ch) {
    if (!power_mapped(ch)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = pwr_release(&s_rail[ch]);
    (void)follow_all(false);
    xSemaphoreGive(s_lock);
    if (!ok) ESP_LOGE(TAG, "power.%d released more often than acquired", ch);
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t power_register_hooks(int ch, const power_hooks_t *h) {
    if (!valid(ch) || !s_lock) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_hooks[ch] = h;
    bool on = power_is_on(ch);
    xSemaphoreGive(s_lock);
    if (h && h->init) h->init(ch, on);
    return ESP_OK;
}

esp_err_t power_cmd(int ch, int op, long off_s) {
    if (!power_mapped(ch) || op < 0 || op > 2) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (op == 2) {
        bool clamped = false;
        int len = pwr_cycle_off_s(off_s, &clamped);
        if (!pwr_cycle_begin(&s_rail[ch])) {
            xSemaphoreGive(s_lock);
            ESP_LOGW(TAG, "cmd/power: power.%d already cycling — refused, not extended", ch);
            return ESP_ERR_INVALID_STATE;
        }
        if (clamped)
            ESP_LOGW(TAG, "cmd/power: off_s %ld outside %d..%d — %d s", off_s, PWR_CYCLE_MIN_S,
                     PWR_CYCLE_MAX_S, len);
        esp_timer_start_once(s_cycle_t[ch], (uint64_t)len * 1000000ULL);
    } else {
        pwr_set_ovr(&s_rail[ch], op == 1 ? PWR_OVR_ON : PWR_OVR_OFF);
        esp_timer_stop(s_cycle_t[ch]);   /* an explicit on/off ends a cycle */
    }
    (void)follow_all(false);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "cmd/power: power.%d %s", ch, op == 1 ? "on" : op == 0 ? "off" : "cycle");
    power_publish_state();
    return ESP_OK;
}

void power_mode_changed(int ch) {
    if (!power_mapped(ch)) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_timer_stop(s_cycle_t[ch]);
    pwr_set_mode(&s_rail[ch], mode_cfg(ch));
    (void)follow_all(false);
    xSemaphoreGive(s_lock);
    power_publish_state();
}

void power_publish_if_dirty(void) {
    if (s_up && s_dirty) power_publish_state();
}

void power_tick(void) {
    if (!s_up) return;
    power_publish_if_dirty();
    bool any = false;
    for (int ch = 1; ch <= PWR_RAILS; ch++)
        any |= s_slot[ch] >= 0 && s_rail[ch].mode == PWR_MODE_LOWBAT;
    if (!any) return;
    bool cut = battery_low_cutoff();
    if (cut == s_cutoff) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cutoff = cut;
    (void)follow_all(false);
    xSemaphoreGive(s_lock);
    /* published on the next tick */
}

void power_before_sleep(void) {
    if (!s_up) return;
    s_cutoff = battery_low_cutoff();
    /* Bounded: this runs on the way into deep sleep. */
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(500)) != pdTRUE) return;
    (void)follow_all(true);
    for (int ch = 1; ch <= PWR_RAILS; ch++) {
        if (s_slot[ch] < 0 || !pm_slot_is_native(s_slot[ch])) continue;
        gpio_hold_en((gpio_num_t)pm_slot_gpio(s_slot[ch]));   /* keep it through the sleep */
    }
    xSemaphoreGive(s_lock);
}

void power_feeds(int ch, char *out, size_t cap) {
    size_t n = 0;
    out[0] = 0;
    for (int s = 0; s < PM_SLOTS && n < cap; s++) {
        if (pins_slot_rail(s) != ch) continue;
        char fn[PM_FN_MAX];
        pins_slot_fn(s, fn, sizeof(fn));
        if (strcmp(fn, "none") == 0) continue;
        n += (size_t)snprintf(out + n, cap - n, "%s%s", n ? ", " : "", fn);
    }
    if (n < cap && app_config_get_int("oled_pwr") == ch)
        n += (size_t)snprintf(out + n, cap - n, "%soled", n ? ", " : "");
    if (n < cap && app_config_get_int("mc_pwr") == ch)
        (void)snprintf(out + n, cap - n, "%sradio", n ? ", " : "");
}

void power_publish_state(void) {
    if (!s_up || !mqtt_is_connected()) return;
    const size_t cap = 768;   /* 8 rails × ~90 B; heap, never a caller's stack */
    char *buf = malloc(cap);
    if (!buf) return;
    s_dirty = false;
    size_t n = (size_t)snprintf(buf, cap, "{\"rails\":[");
    bool first = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int ch = 1; ch <= PWR_RAILS && n < cap; ch++) {
        if (s_slot[ch] < 0) continue;
        char name[PM_SLOT_NAME_MAX];
        pm_slot_name(s_slot[ch], name);
        const pwr_rail_t *r = &s_rail[ch];
        /* lvl: the pad as read back (native rails), -1 on an expander. */
        int lvl = pm_slot_is_native(s_slot[ch]) ? gpio_get_level((gpio_num_t)pm_slot_gpio(s_slot[ch]))
                                                : -1;
        n += (size_t)snprintf(buf + n, cap - n,
                              "%s{\"ch\":%d,\"s\":\"%s\",\"mode\":\"%s\",\"on\":%s,\"lvl\":%d,"
                              "\"refs\":%u,\"ovr\":\"%s\"}",
                              first ? "" : ",", ch, name, PWR_MODE_LABELS[r->mode],
                              s_on[ch] ? "true" : "false", lvl, r->refs,
                              r->ovr == PWR_OVR_ON ? "on" : r->ovr == PWR_OVR_OFF ? "off" : "none");
        first = false;
    }
    xSemaphoreGive(s_lock);
    if (n < cap) n += (size_t)snprintf(buf + n, cap - n, "]}");
    if (n >= cap) {
        ESP_LOGE(TAG, "state/power: buffer too small");
    } else {
        char topic[96];
        snprintf(topic, sizeof(topic), "%s/state/power", mqtt_topic_base());
        mqtt_pub_state(topic, buf);
    }
    free(buf);
}
