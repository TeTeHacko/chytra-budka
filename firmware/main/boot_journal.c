#include "boot_journal.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "diag.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mqtt.h"
#include "nvs.h"

static const char *TAG = "bootj";

#define BJ_NS  "bootj"
#define BJ_KEY "ring"
#define BJ_RTC_MAGIC 0xB0071A01U

static bj_ring_t s_ring;
static SemaphoreHandle_t s_mu;
static esp_timer_handle_t s_tick;
static uint32_t s_next_hb_s = 10;

/* Survives panic / WDT / esp_restart, garbage after power loss (magic). */
static RTC_NOINIT_ATTR uint32_t s_rtc_magic;
static RTC_NOINIT_ATTR bj_rtc_t s_rtc;

static uint32_t uptime_s(void) {
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

/* Set by the SNTP sync callback. A plausible-looking time(NULL) is not
 * enough: the S3 keeps its clock across esp_restart, so before this boot's
 * first sync it reads a stale time from the previous one (seen on the bench:
 * boots stamped later than the boot after them). */
static volatile bool s_clock_ok;

void boot_journal_clock_synced(void) {
    s_clock_ok = true;
}

static uint32_t epoch_now(void) {
    return bj_epoch(s_clock_ok, (int64_t)time(NULL));
}

static const char *reset_name(uint8_t r) {
    return diag_reset_name_of((int)r);
}

static void rtc_tick(void *arg) {
    (void)arg;
    s_rtc.up_s = uptime_s();
    s_rtc.t = epoch_now();
}

/* Caller holds s_mu. */
static void save_locked(void) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(BJ_NS, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_blob(h, BJ_KEY, &s_ring, sizeof(s_ring));
        if (e == ESP_OK)
            e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK)
        ESP_LOGW(TAG, "save failed: %s", esp_err_to_name(e));
}

static void heartbeat_locked(bj_rec_t *n) {
    n->up_s = uptime_s();
    uint32_t t = epoch_now();
    if (t)
        n->t = t;
}

void boot_journal_begin(void) {
    s_mu = xSemaphoreCreateMutex();

    size_t len = sizeof(s_ring);
    nvs_handle_t h;
    if (nvs_open(BJ_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, BJ_KEY, &s_ring, &len) != ESP_OK)
            len = 0;
        nvs_close(h);
    } else {
        len = 0;
    }
    bj_sanitize(&s_ring, len);
    if (s_rtc_magic == BJ_RTC_MAGIC)
        bj_merge_rtc(&s_ring, &s_rtc);

    const bj_rec_t *prev = bj_newest(&s_ring);
    if (prev) {
        char st[48];
        st[0] = '\0';
        static const char *const names[] = {"wifi", "ip", "mqtt", "ap", "up"};
        for (unsigned b = 0; b < 5; b++)
            if (prev->stages & (1u << b))
                snprintf(st + strlen(st), sizeof(st) - strlen(st), "%s%s", st[0] ? "," : "",
                         names[b]);
        ESP_LOGI(TAG, "previous boot #%" PRIu32 ": started %s, ran %s%" PRIu32 " s, reached %s, ended %s",
                 prev->seq, reset_name(prev->reset), (prev->flags & BJ_F_EXACT) ? "" : ">=",
                 prev->up_s, st[0] ? st : "nothing", diag_reset_reason_name());
    }

    bj_rec_t *n = bj_push(&s_ring, (uint8_t)esp_reset_reason());
    s_rtc_magic = BJ_RTC_MAGIC;
    s_rtc = (bj_rtc_t){.seq = n->seq};
    save_locked(); /* no other task yet */

    const esp_timer_create_args_t a = {.callback = rtc_tick, .name = "bootj"};
    if (esp_timer_create(&a, &s_tick) == ESP_OK)
        esp_timer_start_periodic(s_tick, 1000000);
}

void boot_journal_stage(uint8_t bits) {
    if (!s_mu)
        return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bj_rec_t *n = bj_newest(&s_ring);
    if (n && (n->stages & bits) != bits) {
        n->stages |= bits;
        s_rtc.stages |= bits;
        heartbeat_locked(n);
        save_locked();
    }
    xSemaphoreGive(s_mu);
}

void boot_journal_tick(void) {
    if (!s_mu || uptime_s() < s_next_hb_s)
        return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bj_rec_t *n = bj_newest(&s_ring);
    if (n) {
        heartbeat_locked(n);
        save_locked();
    }
    xSemaphoreGive(s_mu);
    uint32_t up = uptime_s();
    s_next_hb_s = up < 30 ? 30 : up < 60 ? 60 : up < 120 ? 120 : up < 300 ? 300 : up + 600;
}

_Static_assert(ESP_RST_POWERON == BJ_RESET_POWERON && ESP_RST_BROWNOUT == BJ_RESET_BROWNOUT,
               "bj_power_loop's reset codes");

bool boot_journal_power_loop(void) {
    if (!s_mu)
        return false;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool loop = bj_power_loop(&s_ring);
    xSemaphoreGive(s_mu);
    return loop;
}

void boot_journal_mark_wipe(uint8_t source) {
    if (!s_mu)
        return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bj_rec_t *n = bj_newest(&s_ring);
    if (n) {
        n->wiped = source;
        heartbeat_locked(n);
        save_locked();
    }
    xSemaphoreGive(s_mu);
}

uint32_t boot_journal_seq(void) {
    const bj_rec_t *n = s_mu ? bj_newest(&s_ring) : NULL;
    return n ? n->seq : 0;
}

bool boot_journal_publish(void) {
    if (!s_mu || !mqtt_is_connected())
        return false;
    const size_t cap = 3072; /* full ring at max field widths ~2.4 KB (test_boot_journal) */
    char *buf = malloc(cap);
    if (!buf)
        return false;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bj_rec_t *n = bj_newest(&s_ring);
    if (n) { /* the running boot: show its live uptime, not the last heartbeat */
        n->up_s = uptime_s();
        n->flags |= BJ_F_EXACT;
    }
    int len = bj_to_json(&s_ring, reset_name, buf, cap);
    if (n)
        n->flags &= (uint8_t)~BJ_F_EXACT;
    xSemaphoreGive(s_mu);

    bool ok = false;
    if (len > 0) {
        char topic[80];
        snprintf(topic, sizeof(topic), "%s/diag/boots", mqtt_topic_base());
        ok = mqtt_pub_state_ok(topic, buf);
        if (!ok)
            ESP_LOGW(TAG, "%s publish failed", topic);
    } else {
        ESP_LOGE(TAG, "journal JSON did not fit %u B", (unsigned)cap);
    }
    free(buf);
    return ok;
}
