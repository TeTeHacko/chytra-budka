/* pinmap_guard.c — a new pin map is a candidate until it has booted well (#164).
 *
 * A pin map is applied at boot, so a wrong one (bus0 moved off its wires, a
 * half pair) used to leave the board without its sensors until someone fixed
 * it by hand. Now:
 *   - After a boot has run PMG_GOOD_AFTER_S, the current boot-time keys
 *     (app_config_is_boot_key) and the bus0 addresses that answer are stored
 *     in NVS namespace "pmguard" as the last good map. A factory reset
 *     (namespace "cfg") leaves it alone: the hardware didn't change.
 *   - Early in the next boot, if the map differs from the last good one, it is
 *     the candidate. It is rejected when bus0's pins are no longer both mapped,
 *     or when none of the last good addresses answers any more. Then the last
 *     good keys are written back, the reason is stored, and the board reboots.
 *   - Once per candidate: the rejected map's hash is remembered, so a board
 *     whose devices are really gone doesn't loop (it then runs the candidate).
 *   - A rejected candidate goes back to the previous boot's map ("prev": the
 *     map of the last boot that passed this check on its own), not straight
 *     to the last good one, which can be much older — restoring that rewound
 *     sd_enabled and the whole wiring along with the one bad pin (#203). A
 *     config or factory reset forgets "prev" and the once-per-candidate
 *     "tried" hash (pinmap_guard_forget): after a reset, a candidate is
 *     judged afresh. Without that a HIL run on a board that wasn't
 *     erase-flashed met its previous run's "tried" and saw no fallback (#210).
 *   - The outcome goes out retained on diag/pinmap after MQTT connects.
 */
#include "pinmap_guard.h"
#include "pinmap_guard_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "i2c_bus.h"
#include "mqtt.h"
#include "nvs.h"

extern void mqtt_pub_state(const char *topic, const char *value);

static const char *TAG = "pmguard";

#define NS              "pmguard"
#define PMG_GOOD_AFTER_S 120
#define MAP_CAP         2048
#define ADDR_MAX        24

static char s_report[200];   /* diag/pinmap payload of this boot, "" = none */


/* "key=value\n" for every boot-time key, in schema order. */
static size_t current_map(char *out, size_t cap) {
    size_t n = 0;
    out[0] = 0;
    for (size_t i = 0; i < app_config_count(); i++) {
        const char *k = app_config_key_at(i);
        if (!k || !app_config_is_boot_key(k)) continue;
        char v[40];
        if (!app_config_value_str(k, v, sizeof(v))) continue;
        int w = snprintf(out + n, cap - n, "%s=%s\n", k, v);
        if (w < 0 || (size_t)w >= cap - n) return 0;   /* doesn't fit: treat as unknown */
        n += (size_t)w;
    }
    return n;
}


/* ── NVS storage: compact on the way in, full on the way out (#203) ──────── */

static char s_nvs_err[120];   /* this boot's first NVS failure, for diag/pinmap */

static void note_nvs_err(const char *what, esp_err_t e) {
    ESP_LOGE(TAG, "NVS %s: %s", what, esp_err_to_name(e));
    if (!s_nvs_err[0]) snprintf(s_nvs_err, sizeof(s_nvs_err), "%s: %s", what, esp_err_to_name(e));
}

static int nv_set(void *ctx, const char *key, const char *val) {
    return nvs_set_str(*(nvs_handle_t *)ctx, key, val);
}
static int nv_erase(void *ctx, const char *key) {
    return nvs_erase_key(*(nvs_handle_t *)ctx, key);
}
static int nv_commit(void *ctx) { return nvs_commit(*(nvs_handle_t *)ctx); }

/* Erase + commit, every failure reported (a key that wasn't there is fine). */
static void erase_noted(nvs_handle_t h, const char *key) {
    esp_err_t e = nvs_erase_key(h, key);
    if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND) {
        char w[32];
        snprintf(w, sizeof(w), "%s erase", key);
        note_nvs_err(w, e);
        return;
    }
    if ((e = nvs_commit(h)) != ESP_OK) note_nvs_err("commit", e);
}

/* The boot keys in schema order — the order current_map() writes. */
static const char **boot_keys(size_t *n) {
    static const char **keys;
    static size_t nk;
    if (!keys) {
        keys = heap_caps_malloc(app_config_count() * sizeof(char *), MALLOC_CAP_SPIRAM);
        if (!keys) return NULL;
        for (size_t i = 0; i < app_config_count(); i++) {
            const char *k = app_config_key_at(i);
            if (k && app_config_is_boot_key(k)) keys[nk++] = k;
        }
    }
    *n = nk;
    return keys;
}

/* Read `key` (compact or a v0.19.16 full map) back as a full map. */
static bool get_map(nvs_handle_t h, const char *key, char *full, size_t cap) {
    char *raw = heap_caps_malloc(MAP_CAP, MALLOC_CAP_SPIRAM);
    size_t rl = MAP_CAP, nk = 0;
    const char **keys = boot_keys(&nk);
    bool ok = raw && keys && nvs_get_str(h, key, raw, &rl) == ESP_OK &&
              pmg_expand(raw, keys, nk, pmg_ref_default, full, cap) > 0;
    free(raw);
    if (!ok) full[0] = 0;
    return ok;
}

/* Store a full map compact under `key`; a failure erases the key (never a
 * stale one left behind) and is reported. */
static esp_err_t put_map(nvs_handle_t h, const char *key, const char *full) {
    char *c = heap_caps_malloc(MAP_CAP, MALLOC_CAP_SPIRAM);
    if (!c) {
        note_nvs_err(key, ESP_ERR_NO_MEM);
        erase_noted(h, key);
        return ESP_ERR_NO_MEM;
    }
    int cleanup = 0;
    esp_err_t e = pmg_compact(full, c, MAP_CAP, pmg_ref_default)
                      ? (esp_err_t)pmg_store(&h, nv_set, nv_erase, nv_commit, key, c,
                                             ESP_ERR_NVS_NOT_FOUND, &cleanup)
                      : ESP_ERR_INVALID_SIZE;
    if (e == ESP_ERR_INVALID_SIZE) erase_noted(h, key);
    if (e != ESP_OK) note_nvs_err(key, e);
    if (cleanup != 0) {
        char w[32];
        snprintf(w, sizeof(w), "%s erase", key);
        note_nvs_err(w, cleanup);
    }
    else ESP_LOGD(TAG, "%s stored, %u B compact", key, (unsigned)strlen(c));
    free(c);
    return e;
}

static bool load(nvs_handle_t h, char *map, size_t cap, uint8_t *addr, size_t *n_addr) {
    if (!get_map(h, "map", map, cap)) return false;
    *n_addr = ADDR_MAX;
    if (nvs_get_blob(h, "addr", addr, n_addr) != ESP_OK) *n_addr = 0;
    return true;
}

/* Write the last good keys back: `board` first (it rewrites the preset),
 * then the rest, the way the HIL manifest push orders them. */
static void restore(const char *good) {
    for (int pass = 0; pass < 2; pass++) {
        const char *p = good;
        while (*p) {
            const char *nl = strchr(p, '\n');
            if (!nl) break;
            char line[64];
            size_t l = (size_t)(nl - p) < sizeof(line) - 1 ? (size_t)(nl - p) : sizeof(line) - 1;
            memcpy(line, p, l);
            line[l] = 0;
            p = nl + 1;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            bool is_board = strcmp(line, "board") == 0;
            if ((pass == 0) != is_board) continue;
            if (app_config_set_from_string(line, eq + 1) != ESP_OK)
                ESP_LOGW(TAG, "restore %s=%s refused: %s", line, eq + 1,
                         app_config_last_set_error());
        }
    }
}

/* Remember the map of a boot that passed the check, as the way back for the
 * next candidate (#203). Written only when it changed: boot keys change
 * rarely, so this costs no flash wear. The buffer is PSRAM — internal RAM is
 * what a BLE-on rev4 is short of (#200). */
static void store_prev(nvs_handle_t h, const char *cur) {
    char *old = heap_caps_malloc(MAP_CAP, MALLOC_CAP_SPIRAM);
    bool same = old && get_map(h, "prev", old, MAP_CAP) && strcmp(old, cur) == 0;
    free(old);
    if (!same) (void)put_map(h, "prev", cur);
}

void pinmap_guard_forget(void) {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    erase_noted(h, "prev");
    erase_noted(h, "tried");
    nvs_close(h);
}

void pinmap_guard_boot_check(void) {
    static char cur[MAP_CAP], good[MAP_CAP];
    if (!current_map(cur, sizeof(cur))) return;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;

    /* The report of a fallback done on an earlier boot. It stays in NVS until
     * pinmap_guard_publish has sent it: the boot right after a fallback can
     * reboot before MQTT connects (board_detect writing a preset), and
     * erasing it here lost the report (#203). */
    size_t rl = sizeof(s_report);
    if (nvs_get_str(h, "report", s_report, &rl) != ESP_OK) {
        s_report[0] = 0;
    }

    uint8_t addr[ADDR_MAX];
    size_t n_addr = 0;
    if (!load(h, good, sizeof(good), addr, &n_addr) || strcmp(cur, good) == 0) {
        store_prev(h, cur);
        nvs_close(h);
        return;   /* no last good map yet, or this is it */
    }
    uint32_t hash = pmg_fnv1a(cur), tried = 0;
    (void)nvs_get_u32(h, "tried", &tried);
    if (tried && tried == hash) {
        nvs_close(h);
        ESP_LOGW(TAG, "candidate pin map already rejected once — running it anyway");
        return;
    }
    /* Probe only when the pins still form bus0 (the decision is in
     * pinmap_guard_core.h). */
    size_t answered = 0;
    bool pins_ok = !(pmg_map_has(good, "i2c0_sda") && pmg_map_has(good, "i2c0_scl")) ||
                   (pmg_map_has(cur, "i2c0_sda") && pmg_map_has(cur, "i2c0_scl"));
    if (pins_ok)
        for (size_t i = 0; i < n_addr; i++)
            if (i2c_bus0_probe_hits(addr[i]) >= 2) answered++;
    const char *why = pmg_reject_reason(good, cur, tried, n_addr, answered);
    if (!why && n_addr)
        ESP_LOGI(TAG, "candidate pin map: %u of %u known bus0 devices answer — keeping it",
                 (unsigned)answered, (unsigned)n_addr);
    if (!why) {
        store_prev(h, cur);
        nvs_close(h);
        return;
    }

    char *prev = heap_caps_malloc(MAP_CAP, MALLOC_CAP_SPIRAM);
    if (prev) (void)get_map(h, "prev", prev, MAP_CAP);
    const char *back = pmg_restore_target(good, prev, cur);
    ESP_LOGE(TAG, "candidate pin map rejected (%s) — restoring the %s one", why,
             back == good ? "last good" : "previous boot's");
    snprintf(s_report, sizeof(s_report),
             "{\"fallback\":true,\"why\":\"%s\",\"to\":\"%s\",\"candidate_hash\":\"%08lx\"}",
             why, back == good ? "last_good" : "previous_boot", (unsigned long)hash);
    esp_err_t e;
    if ((e = nvs_set_u32(h, "tried", hash)) != ESP_OK) note_nvs_err("tried", e);
    if ((e = nvs_set_str(h, "report", s_report)) != ESP_OK) note_nvs_err("report", e);
    if ((e = nvs_commit(h)) != ESP_OK) note_nvs_err("commit", e);
    nvs_close(h);
    restore(back);
    free(prev);
    esp_restart();
}

static void snapshot_cb(void *arg) {
    (void)arg;
    static char cur[MAP_CAP];
    if (!current_map(cur, sizeof(cur))) return;
    uint8_t addr[ADDR_MAX];
    size_t n = 0;
    /* Only the addresses our drivers use, not a full sweep: sweeping 112
     * addresses has wedged a MAX17048 before (i2c_bus.c). Two of three ACKs:
     * bus0 has single-shot false ACKs. */
    static const uint8_t KNOWN[] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x36,
                                    0x3C, 0x40, 0x41, 0x44, 0x45, 0x46, 0x48, 0x6B, 0x76, 0x77};
    for (size_t i = 0; i < sizeof(KNOWN) && n < ADDR_MAX; i++)
        if (i2c_bus0_probe_hits(KNOWN[i]) >= 2) addr[n++] = KNOWN[i];
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    static char old[MAP_CAP];   /* esp_timer task: small stack */
    uint8_t oa[ADDR_MAX];
    size_t on = sizeof(oa);
    bool same = get_map(h, "map", old, sizeof(old)) && strcmp(old, cur) == 0 &&
                nvs_get_blob(h, "addr", oa, &on) == ESP_OK && on == n && memcmp(oa, addr, n) == 0;
    if (!same) {
        esp_err_t e = put_map(h, "map", cur);
        if (e == ESP_OK && (e = nvs_set_blob(h, "addr", addr, n)) != ESP_OK) {
            note_nvs_err("addr", e);
            erase_noted(h, "map");   /* no last good without its addresses */
        }
        esp_err_t te = nvs_erase_key(h, "tried");
        if (te != ESP_OK && te != ESP_ERR_NVS_NOT_FOUND) note_nvs_err("tried erase", te);
        if ((te = nvs_commit(h)) != ESP_OK) note_nvs_err("commit", te);
        if (e == ESP_OK)
            ESP_LOGI(TAG, "pin map stored as last good (%u bus0 devices)", (unsigned)n);
        if (s_nvs_err[0]) pinmap_guard_publish();   /* show it now, not next boot */
    }
    nvs_close(h);
}

void pinmap_guard_arm(void) {
    static esp_timer_handle_t t;
    if (t) return;
    esp_timer_create_args_t a = {.callback = snapshot_cb, .name = "pmg_good",
                                 .dispatch_method = ESP_TIMER_TASK};
    if (esp_timer_create(&a, &t) == ESP_OK)
        esp_timer_start_once(t, (uint64_t)PMG_GOOD_AFTER_S * 1000000);
}

void pinmap_guard_publish(void) {
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/diag/pinmap", mqtt_topic_base());
    char body[sizeof(s_report) + sizeof(s_nvs_err) + 16];
    const char *base = s_report[0] ? s_report : "{\"fallback\":false}";
    if (s_nvs_err[0])   /* base ends in '}' */
        snprintf(body, sizeof(body), "%.*s,\"nvs_err\":\"%s\"}", (int)strlen(base) - 1, base,
                 s_nvs_err);
    else
        snprintf(body, sizeof(body), "%s", base);
    mqtt_pub_state(topic, body);
    static bool s_erased;
    if (s_report[0] && !s_erased) {   /* sent (retained): it may go now */
        nvs_handle_t h;
        if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
            erase_noted(h, "report");
            nvs_close(h);
        }
        s_erased = true;
    }
}
