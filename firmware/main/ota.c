// ota.c — periodic esp_https_ota poller with Basic Auth and MQTT status.

#include "ota.h"
#include "ota_version.h"
#include "ota_diag.h"
#include "app_config.h"
#include "audiofx.h"
#include "battery.h"
#include "config.h"
#include "net_store.h"
#include "nvs_boot.h"
#include "mqtt.h"
#include "dev_auth.h"
#include "status_led.h"
#include "wifi_mgr.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdatomic.h>

static const char *TAG = "ota";

/* Wall-clock cap on a single OTA download. esp_http_client_config_t's
 * timeout_ms covers per-recv socket inactivity (30 s default), but a
 * pathological server that dribbles 1 byte every 25 s keeps the recv
 * timer reset and the download alive forever — TWDT doesn't fire
 * because the outer vTaskDelay(50) yields, so the symptom is
 * "downloading" stuck on the dashboard with nothing in the log.
 * Capping the whole transaction gives us a clean abort + retry on the
 * next poll cycle. 15 minutes is generous for the 1.3 MB image even
 * over a -85 dBm link; healthy downloads finish in <2 min. */
#define OTA_WALLCLOCK_TIMEOUT_US (15LL * 60 * 1000 * 1000)

/* Cadence for the in-progress log line. Mirrors the cadence the
 * dashboard would want — once per 5 s gives ~24 lines for a 2-min
 * download, granular enough to spot a stall, not so chatty that the
 * log floods. */
#define OTA_PROGRESS_LOG_INTERVAL_US (5LL * 1000 * 1000)

/* Set by ota_trigger_now() and consumed by the OTA task. The task
 * polls this between sleeps and runs ota_check_once() immediately
 * when set, then clears it. atomic = avoids a mutex for one flag. */
static atomic_bool s_trigger_now = false;

/* Re-entrancy guard: ota_check_once() runs from the OTA task (periodic +
 * trigger) AND synchronously from cb_ds (hibernate on-wake check). They never
 * normally overlap (the task sleeps for minutes), but this makes a concurrent
 * call a clean no-op instead of two HTTPS sessions fighting over s_ota_pct. */
static atomic_bool s_check_running = false;

/* OTA progress for the bench OLED overlay: -1 = no OTA in flight, else 0..100.
 * Single writer (the OTA task), the OLED task only reads, so a plain int is
 * fine — a torn read at worst shows a stale percent for one 250 ms frame.
 * Set/cleared via ota_set_active() so it stays paired with the status LED on
 * every exit path; updated each download tick in ota_check_once(). */
static int s_ota_pct = -1;

int ota_progress_pct(void) { return s_ota_pct; }

/* Bracket the OTA window: drives the status LED AND the OLED progress state
 * together (on → 0 %, off → cleared). Replaces the bare status_led_ota_active
 * calls so no exit path can leave a stale bar on the panel. */
static void ota_set_active(bool on) {
    status_led_ota_active(on);
    s_ota_pct = on ? 0 : -1;
}

/* Forward decl matches the helper exported by mqtt.c (same pattern used
 * by app_config.c — kept local rather than adding to mqtt.h to keep the
 * header surface tight). Retained so HA sees the last OTA outcome on
 * subscribe instead of waiting for the next poll. */
extern void mqtt_pub_retained(const char *topic, const char *value);

// MQTT topic for OTA status: "checking", "up-to-date", "downloading", "done", "error"
static void publish_ota_status(const char *status) {
    ESP_LOGI(TAG, "status: %s", status);
    if (!mqtt_is_connected()) return;
    char topic[128];
    snprintf(topic, sizeof(topic), "%s/state/ota", mqtt_topic_base());
    mqtt_pub_retained(topic, status);
}

/* #185: what the HTTP client saw during this check — the TLS error of a
 * failed connect and the HTTP status — for diag/ota. Only the OTA task
 * writes them (the client runs its callbacks in the calling task). */
static int  s_diag_tls;
static int  s_diag_http;
static char s_diag_ver[32];
static const char *s_diag_url;   /* this check's ota_url (static net_cfg) */

static esp_err_t ota_http_event(esp_http_client_event_t *evt) {
    if (evt->event_id == HTTP_EVENT_ERROR) {
        int code = 0, flags = 0;
        if (esp_http_client_get_and_clear_last_tls_error(evt->client, &code, &flags) == ESP_OK &&
            code != 0)
            s_diag_tls = code;
    } else if (evt->event_id == HTTP_EVENT_ON_HEADERS_COMPLETE) {
        s_diag_http = esp_http_client_get_status_code(evt->client);
    }
    return ESP_OK;
}

/* A check's terminal outcome: state/ota (the short status everything
 * matches on, unchanged) + retained diag/ota with the detail (#185). `step`
 * is "" for an outcome that isn't a failure. */
static void ota_outcome(const char *status, const char *step, esp_err_t err) {
    publish_ota_status(status);
    ota_diag_t d = {
        .status      = status,
        .step        = step,
        .err         = err != ESP_OK ? esp_err_to_name(err) : NULL,
        .tls         = s_diag_tls,
        .http        = s_diag_http,
        .int_free    = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        .int_largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        .uptime_s    = (uint32_t)(esp_timer_get_time() / 1000000),
        .version     = s_diag_ver,
        .url         = s_diag_url,
    };
    d.reboot = ota_should_reboot_for_ram(&d);
    /* Static: the blocking check runs on the tight supervisor/app_main stack;
     * both callers are serialized by s_check_running. */
    static char json[448];   /* + the URL (NET_STORE_URI_CAP) */
    if (ota_diag_json(json, sizeof(json), &d) < 0) return;
    if (step[0]) ESP_LOGW(TAG, "diag: %s", json);
    if (mqtt_is_connected()) {
        char topic[128];
        snprintf(topic, sizeof(topic), "%s/diag/ota", mqtt_topic_base());
        mqtt_pub_retained(topic, json);
    }
    if (d.reboot) {
        /* Self-repair (#185, ota_diag.h): the check after boot gets the
         * update. Give MQTT a moment to ship state/ota + diag/ota first. */
        ESP_LOGW(TAG, "TLS handshake failed with internal RAM fragmented (largest %lu B, up "
                      "%lu s) — rebooting so the post-boot check can update",
                 (unsigned long)d.int_largest, (unsigned long)d.uptime_s);
        vTaskDelay(pdMS_TO_TICKS(2000));
        esp_restart();
    }
}

/* First release whose nvs_boot reads an encrypted NVS. Anything older calls
 * plain nvs_flash_init(), takes the ciphertext for corrupt entries and drops
 * them: WiFi, TLS key, everything (cb-ex04 auto-downgraded to v0.16.1 and
 * came up in the AP portal, twice). An encrypted board refuses such images. */
#define NVS_ENC_MIN_VERSION 17 /* minor of v0.17.0 */

static bool image_reads_encrypted_nvs(const char *version) {
    int major, minor;
    if (sscanf(version, "v%d.%d.", &major, &minor) != 2) return false;
    return major > 0 || minor >= NVS_ENC_MIN_VERSION;
}

/* Downgrade opt-in (#122). The guard below refuses any image whose version
 * is older than the running one, or that does not parse (fail closed). A
 * rollback has to say so: cmd/ota {"allow_downgrade":true} (ota_rollback.sh)
 * arms a one-shot window, consumed by the next check that gets as far as
 * comparing versions. It expires on its own so a stray opt-in can't sit
 * armed until some later accidental upload. 0 = not armed. Written by the
 * MQTT task, read by the OTA task: atomic. */
#define OTA_DOWNGRADE_WINDOW_US (30LL * 60 * 1000 * 1000)
static _Atomic int64_t s_allow_downgrade_until_us = 0;

void ota_allow_downgrade_once(void) {
    atomic_store(&s_allow_downgrade_until_us, esp_timer_get_time() + OTA_DOWNGRADE_WINDOW_US);
    ESP_LOGW(TAG, "downgrade allowed for the next check (opt-in, %lld min window)",
             OTA_DOWNGRADE_WINDOW_US / 60000000LL);
}

/* Take the opt-in: true if it was armed and not yet expired. Always disarms. */
static bool take_downgrade_optin(void) {
    int64_t until = atomic_exchange(&s_allow_downgrade_until_us, 0);
    return until != 0 && esp_timer_get_time() < until;
}

/* esp_https_ota hook, run once the HTTP client exists: sign the GET for
 * the URL's path (no query) with CB-Sig. nginx asks the manager to check it
 * (auth_request); the download itself is unauthenticated otherwise. */
static esp_err_t ota_sign_request(esp_http_client_handle_t client) {
    char url[NET_STORE_URI_CAP];
    if (esp_http_client_get_url(client, url, sizeof(url)) != ESP_OK) return ESP_FAIL;
    const char *p = strstr(url, "://");
    p = p ? strchr(p + 3, '/') : NULL;
    char path[NET_STORE_URI_CAP];
    snprintf(path, sizeof(path), "%s", p ? p : "/");
    char *q = strchr(path, '?');
    if (q) *q = '\0';

    dev_auth_hdr_t h;
    if (!dev_auth_sign("GET", path, &h)) {
        ESP_LOGW(TAG, "could not sign the download (clock not set yet?)");
        return ESP_FAIL;
    }
    esp_http_client_set_header(client, "Authorization", h.authorization);
    esp_http_client_set_header(client, "X-CB-Cert", h.cert_b64);
    esp_http_client_set_header(client, "X-CB-CA", h.ca_b64);
    return ESP_OK;
}

static void ota_check_once(void) {
    if (!wifi_mgr_is_connected()) {
        return;
    }

    /* Runtime gate (NVS): bench boards flip ota_enabled=OFF so they
     * stop pulling whatever (possibly stale) build sits on the OTA
     * server — observed downgrading a dirty bench build to a months-old
     * tag and crash-looping it. */
    if (!app_config_get_bool("ota_enabled")) {
        ESP_LOGI(TAG, "skipped (ota_enabled=OFF)");
        /* Publish the live state so a stale retained "error" from a
         * past failed pull doesn't sit on the broker forever. Without
         * this, a board with ota_enabled flipped OFF post-failure
         * shows `state/ota=error` in HA indefinitely (the early-return
         * skips every status update path further down). */
        publish_ota_status("disabled");
        return;
    }

    /* Don't pull a new image while the CURRENT one is still pending-verify
     * (not yet mark-valid'd). Two reasons:
     *   1. Safety: chaining an OTA on top of an unconfirmed image throws away
     *      the rollback safety-net — if the current boot turns out bad we want
     *      the bootloader to roll back to the known-good slot, not have it
     *      overwritten by yet another untested image.
     *   2. It closes a HIL race: a freshly USB-flashed bench image boots
     *      pending-verify and is mark-valid'd only after 180 s + MQTT (see
     *      main.cpp). The first poll used to fire at a fixed 120 s, which on a
     *      slow provision beat the test harness's ota_enabled=OFF pin and let
     *      the bench self-downgrade to a stale server image. Gating on
     *      mark-valid means OFF (set right after MQTT-online) always lands
     *      first. A long-running field image is already VALID, so steady-state
     *      OTA is unaffected. */
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t img_state;
    if (running && esp_ota_get_state_partition(running, &img_state) == ESP_OK &&
        img_state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "skipped (running image pending-verify — waiting for mark-valid)");
        publish_ota_status("pending-verify");
        return;
    }

    /* Battery safety gate: an OTA flash that browns out mid-write can brick or
     * roll back the image. Skip OTA when running on battery below ota_min_soc;
     * BYPASSED on external/USB power (battery_on_external_power(), which also
     * reads true when no fuel gauge is present — the mains/USB field board). 0
     * disables the gate. */
    int min_soc = app_config_get_int("ota_min_soc");
    if (min_soc > 0 && !battery_on_external_power()) {
        float soc = battery_soc();
        if (soc >= 0.0f && soc < (float)min_soc) {
            ESP_LOGW(TAG, "skipped (battery %.0f%% < ota_min_soc %d%%, on battery)",
                     (double)soc, min_soc);
            publish_ota_status("low-battery");
            return;
        }
    }

    // The OTA server takes the board's CB-Sig (#31), not a password from
    // the image: without an enrollment cert there is nothing to sign with.
    // Publish the skip reason to state/ota so an operator looking at HA
    // doesn't see "empty" forever and wonder why OTA isn't running.
    if (!dev_auth_ready()) {
        ESP_LOGW(TAG, "skipped (not enrolled — no CB-Sig key)");
        publish_ota_status("disabled-no-cert");
        return;
    }

    /* Runtime OTA URL (net_store good record; compile OTA_URL floor). Read
     * through on every check — a bad value here is always correctable over
     * MQTT, which is why ota_url needs no candidate ladder. Static: the
     * http client config keeps the pointer for the transfer's lifetime. */
    static net_cfg_t s_net;
    net_store_get_effective(&s_net, NULL);

    ESP_LOGI(TAG, "checking %s", s_net.ota_url);
    ota_set_active(true);
    publish_ota_status("checking");
    s_diag_tls = 0;
    s_diag_http = 0;
    s_diag_ver[0] = '\0';
    s_diag_url = s_net.ota_url;

    esp_http_client_config_t http_cfg = {
        .url = s_net.ota_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        /* The request headers carry the CB-Sig leaf + sub-CA (~2.1 KB of
         * base64); the default 512 B TX buffer silently drops them. */
        .buffer_size_tx = 3072,
        .timeout_ms = 30000,
        .keep_alive_enable = true,
        .event_handler = ota_http_event,
    };
    esp_https_ota_config_t ota_cfg = {
        .http_config = &http_cfg,
        .http_client_init_cb = ota_sign_request,
    };

    esp_https_ota_handle_t h = NULL;
    esp_err_t begin_err = esp_https_ota_begin(&ota_cfg, &h);
    if (begin_err != ESP_OK) {
        ESP_LOGW(TAG, "begin failed: %s", esp_err_to_name(begin_err));
        ota_outcome("error", "begin", begin_err);
        ota_set_active(false);
        return;
    }

    esp_app_desc_t new_desc;
    if (esp_https_ota_get_img_desc(h, &new_desc) == ESP_OK) {
        snprintf(s_diag_ver, sizeof(s_diag_ver), "%s", new_desc.version);
        const esp_app_desc_t *cur = esp_app_get_description();
        if (cur && strncmp(new_desc.version, cur->version, sizeof(new_desc.version)) == 0 &&
            memcmp(new_desc.app_elf_sha256, cur->app_elf_sha256, sizeof(new_desc.app_elf_sha256)) ==
                0) {
            ESP_LOGI(TAG, "no update (running %s)", cur->version);
            esp_https_ota_abort(h);
            ota_outcome("up-to-date", "", ESP_OK);
            ota_set_active(false);
            return;
        }
        /* Downgrade guard (#122). Order by the version string, which the
         * signature covers: semver, then commits ahead of the tag (see
         * ota_version.h). Older, or not parseable on either side, is refused
         * unless the operator armed the opt-in. Equal is allowed — a rebuild
         * of the same describe (equal version+sha was filtered above).
         *
         * The build date/time this used to compare is blank on our
         * reproducible builds, so that guard always failed open: any older
         * signed image installed without a word (cb-ex03, 2026-11-03). */
        int vc = 0;
        bool known = cur && ota_version_cmp(new_desc.version, cur->version, &vc);
        bool optin = take_downgrade_optin();
        if (!known || vc < 0) {
            if (!optin) {
                ESP_LOGW(TAG, "rejecting %s: running %s — %s; send cmd/ota "
                              "{\"allow_downgrade\":true} to install it anyway",
                         new_desc.version, cur ? cur->version : "?",
                         known ? "older image" : "version not comparable");
                esp_https_ota_abort(h);
                ota_outcome(known ? "downgrade-blocked" : "blocked-unknown-version", "", ESP_OK);
                ota_set_active(false);
                return;
            }
            ESP_LOGW(TAG, "installing older/unknown %s over %s (allow_downgrade opt-in)",
                     new_desc.version, cur ? cur->version : "?");
        }
        if (strcmp(nvs_boot_state(), "encrypted") == 0 &&
            !image_reads_encrypted_nvs(new_desc.version)) {
            ESP_LOGE(TAG, "rejecting %s: NVS is encrypted and that image can't read it "
                          "(needs >= v0.%d.0) — it would wipe the board's config",
                     new_desc.version, NVS_ENC_MIN_VERSION);
            esp_https_ota_abort(h);
            ota_outcome("blocked-nvs-encrypted", "", ESP_OK);
            ota_set_active(false);
            return;
        }
        ESP_LOGW(TAG, "update available: %s -> %s", cur ? cur->version : "?", new_desc.version);
    }

    publish_ota_status("downloading");
    audiofx_ota_start();

    /* Each perform() iteration pulls one HTTPS chunk. If the server
     * goes quiet between chunks, the TLS layer eventually times out
     * (http_cfg.timeout_ms = 30 s above) and we exit the loop. The
     * vTaskDelay yields each tick so we don't busy-loop, and resets
     * the TWDT we subscribed to in ota_task so a making-progress
     * download doesn't trigger a panic even on slow links. The
     * wall-clock cap (see OTA_WALLCLOCK_TIMEOUT_US) catches the
     * 1-byte-every-25-s dribble case that no per-recv timeout would
     * notice. */
    int64_t ota_start_us  = esp_timer_get_time();
    int64_t last_log_us   = ota_start_us;
    int     last_bytes    = 0;
    int     total_bytes   = esp_https_ota_get_image_size(h);
    esp_err_t err;
    while ((err = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(50));

        /* Update the OLED progress percent every tick (cheap: just reads a
         * counter off the handle). The OLED overlay polls s_ota_pct at 250 ms,
         * so a per-50 ms update keeps the bar smooth without extra bus work. */
        if (total_bytes > 0) {
            int pc = (int)((int64_t)esp_https_ota_get_image_len_read(h) * 100 / total_bytes);
            s_ota_pct = pc > 100 ? 100 : pc;
        }

        int64_t now_us = esp_timer_get_time();
        if (now_us - ota_start_us > OTA_WALLCLOCK_TIMEOUT_US) {
            ESP_LOGE(TAG, "wall-clock timeout (%lld s) — aborting",
                     (long long)((now_us - ota_start_us) / 1000000));
            esp_https_ota_abort(h);
            ota_outcome("error", "timeout", ESP_ERR_TIMEOUT);
            audiofx_ota_fail();
            ota_set_active(false);
            return;
        }
        if (now_us - last_log_us > OTA_PROGRESS_LOG_INTERVAL_US) {
            int got = esp_https_ota_get_image_len_read(h);
            int dt_ms = (int)((now_us - last_log_us) / 1000);
            int rate_kbps = dt_ms > 0 ? ((got - last_bytes) * 8 / dt_ms) : 0;
            if (total_bytes > 0) {
                ESP_LOGI(TAG, "downloading %d / %d B (%d%%, %d kbps)",
                         got, total_bytes, (got * 100) / total_bytes, rate_kbps);
            } else {
                ESP_LOGI(TAG, "downloading %d B (%d kbps, total unknown)",
                         got, rate_kbps);
            }
            last_log_us = now_us;
            last_bytes  = got;
        }
    }

    if (err == ESP_OK && esp_https_ota_is_complete_data_received(h)) {
        esp_err_t fin = esp_https_ota_finish(h);
        if (fin == ESP_OK) {
            ESP_LOGW(TAG, "update applied, restarting");
            ota_outcome("done", "", ESP_OK);
            audiofx_ota_done();
            vTaskDelay(pdMS_TO_TICKS(1500));   /* let the success fanfare finish */
            esp_restart();
        } else {
            ESP_LOGE(TAG, "finish failed (image invalid?): %s", esp_err_to_name(fin));
            ota_outcome("error", "finish", fin);
            audiofx_ota_fail();
            ota_set_active(false);
        }
    } else {
        ESP_LOGE(TAG, "perform failed: %s", esp_err_to_name(err));
        esp_https_ota_abort(h);
        ota_outcome("error", "download", err == ESP_OK ? ESP_ERR_INVALID_SIZE : err);
        audiofx_ota_fail();
        ota_set_active(false);
    }
}

static void ota_task(void *arg) {
    (void)arg;
    /* Initial 2 min grace period after boot, then poll every
     * OTA_CHECK_PERIOD_MS. Sleep is sliced into 1-second ticks so
     * ota_trigger_now() can wake us up mid-interval. */
    vTaskDelay(pdMS_TO_TICKS(2 * 60 * 1000));

    /* Subscribe to TWDT *after* the grace period so we don't trip
     * during boot. Once subscribed, any code path in this task that
     * stops yielding for > CONFIG_ESP_TASK_WDT_TIMEOUT_S seconds will
     * panic + coredump + reboot. esp_https_ota_perform's inner loop
     * resets the WDT each tick (see ota_check_once), and the sleep
     * loop below resets it every second. */
    if (esp_task_wdt_add(NULL) != ESP_OK) {
        ESP_LOGW(TAG, "task_wdt_add failed — ota task not WDT-protected");
    } else {
        ESP_LOGI(TAG, "ota task subscribed to TWDT (timeout %d s)",
                 CONFIG_ESP_TASK_WDT_TIMEOUT_S);
    }

    while (1) {
        if (!atomic_exchange(&s_check_running, true)) {
            ota_check_once();
            atomic_store(&s_check_running, false);
        }
        for (uint32_t slept = 0; slept < OTA_CHECK_PERIOD_MS; slept += 1000) {
            if (atomic_exchange(&s_trigger_now, false)) break;
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

void ota_init(void) {
    xTaskCreate(ota_task, "ota", 12288, NULL, tskIDLE_PRIORITY + 1, NULL);
}

void ota_trigger_now(void) {
    atomic_store(&s_trigger_now, true);
}

bool ota_img_pending_verify(void) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    return running && esp_ota_get_state_partition(running, &st) == ESP_OK &&
           st == ESP_OTA_IMG_PENDING_VERIFY;
}

void ota_check_now_blocking(void) {
    /* Synchronous on-wake check for hibernate (cb_ds), run on the CALLING task
     * (the supervisor / app_main). That task is TWDT-subscribed with a 30 s
     * timeout, but esp_https_ota_begin()'s TLS handshake is a single blocking
     * call that resets no watchdog and can exceed 30 s on a weak link — which
     * tripped the task WDT and rebooted the unit mid-hibernate (the OTA check
     * runs BEFORE esp_deep_sleep_start(), so it looped). The download loop in
     * ota_check_once() does feed the WDT, but the begin/handshake phase can't.
     * So suspend THIS task's TWDT for the duration; the OTA transaction is
     * already bounded by the HTTP recv timeout (30 s) + the wall-clock cap
     * (15 min). Re-arm after (unless an applied update rebooted us). The
     * background ota_task keeps its own TWDT subscription untouched. */
    if (atomic_exchange(&s_check_running, true)) {
        ESP_LOGW(TAG, "blocking check skipped — a check is already running");
        return;
    }
    bool was_subscribed = (esp_task_wdt_status(NULL) == ESP_OK);
    if (was_subscribed) esp_task_wdt_delete(NULL);
    ota_check_once();
    if (was_subscribed) esp_task_wdt_add(NULL);
    atomic_store(&s_check_running, false);
}
