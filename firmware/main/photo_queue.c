/* photo_queue.c — see photo_queue.h. */

#include "photo_hold.h"
#include "photo_queue.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt.h"
#include "http_server.h"
#include "sd_storage.h"

static const char *TAG = "photoq";

/* Sizing. 4 × 400 KB (+1 drain shadow) = 2.0 MB PSRAM. Header per
 * entry is ~96 B which is negligible.
 *
 * The old 200 KB cap was sized from "UXGA q=12 ~100 KB" — measured
 * wrong on 2026-07-10: a lit indoor UXGA q=12 shot came out at 342 KB
 * and was silently dropped from MQTT ("too big for queue — SD only"),
 * so HA showed stale photos whenever the scene wasn't dark. 400 KB
 * covers the driver's own JPEG framebuffer bound (UXGA w·h/5 ≈ 384 KB
 * in esp32-camera jpeg_mode) — a frame that fits the driver fb fits
 * the slot, so the drop path is now unreachable for real captures.
 * Depth 4 (was 8) keeps the PSRAM budget flat; captures are seconds
 * apart, so the extra depth only ever mattered during long MQTT
 * outages where drop-oldest is the designed behavior anyway.
 * MUST match MQTT_OUT_BUFFER_SIZE in mqtt.c — see the comment there. */
#define RING_N          4
#define ENTRY_CAP_BYTES (400u * 1024u)

#define TRIGGER_MAX     24
#define PATH_MAX_Q      128

typedef struct {
    uint8_t  *jpg;          /* PSRAM-allocated; sized ENTRY_CAP_BYTES */
    size_t    jpg_len;      /* 0 == slot empty */
    char      trigger[TRIGGER_MAX];
    char      path[PATH_MAX_Q];  /* SD path → /photo?f= URL in the event (or "") */
    int64_t   ts_us;
    uint32_t  seq;
    int       agc_gain;
    bool      ir_active;
    int       framesize;
    int       quality;
} photo_entry_t;

static photo_entry_t  s_ring[RING_N];
static size_t         s_head = 0;       /* next slot to write */
static size_t         s_tail = 0;       /* next slot to read */
/* Atomic so photo_queue_depth() readers don't tear with mutex-held
 * increment/decrement on a 32-bit architecture. Writes still occur
 * under s_mtx (the surrounding ring index invariants need it) but
 * the explicit atomic type spells out the cross-thread read contract
 * instead of leaving it implicit. */
static atomic_size_t  s_count = 0;

/* Drain shadow buffer — the JPEG that drain_task is currently publishing
 * is memcpy'd here under the mutex before the publish runs unlocked. The
 * pointer in s_ring[idx].jpg is therefore free to be re-used by enqueue
 * the moment the mutex is released, which closes the race the previous
 * pointer-only-snap design had: esp_mqtt_client_publish for any frame
 * larger than connection->buffer_length re-reads from the source pointer
 * mid-send (mqtt_client.c send-loop's `current_data` walk), so a
 * concurrent enqueue overwrite of the slot would have leaked half-new
 * bytes into the MQTT stream. Today our 160 KB out_size > max JPEG hides
 * this in practice, but the shadow buffer makes correctness explicit
 * regardless of buffer-size config drift. */
static uint8_t       *s_drain_shadow = NULL;
static atomic_uint_fast32_t s_dropped_total = 0;
static atomic_uint_fast32_t s_drained_total = 0;
static atomic_size_t  s_bytes_total = 0;

/* #64 SD backlog: captures taken while the MJPEG stream holds the network
 * are only REFERENCED here (they are on the SD card already) and read back
 * from the card when the stream ends — so a long stream doesn't cut the MQTT
 * delivery down to the RING_N newest shots. ~180 B per entry in PSRAM;
 * drop-oldest when full (the photos themselves stay on SD). */
#define SDQ_N 64
typedef struct {
    char     trigger[TRIGGER_MAX];
    char     path[PATH_MAX_Q];
    int64_t  ts_us;
    uint32_t seq;
    int      agc_gain;
    bool     ir_active;
    int      framesize;
    int      quality;
} sd_ref_t;
static sd_ref_t     *s_sdq = NULL;      /* SDQ_N entries, PSRAM */
static size_t        s_sdq_head = 0, s_sdq_tail = 0;
static atomic_size_t s_sdq_count = 0;

static SemaphoreHandle_t s_mtx = NULL;
static EventGroupHandle_t s_evt = NULL;
#define EVT_KICK_BIT (1u << 0)

static bool s_inited = false;

/* ── ring helpers (must be called with s_mtx held) ────────────────────── */

static void slot_clear(size_t idx) {
    photo_entry_t *e = &s_ring[idx];
    if (e->jpg_len) {
        atomic_fetch_sub(&s_bytes_total, e->jpg_len);
        e->jpg_len = 0;
    }
}

static photo_entry_t *slot_write_init(size_t idx) {
    photo_entry_t *e = &s_ring[idx];
    /* jpg buffer was allocated once at init; reuse. */
    e->jpg_len = 0;
    e->trigger[0] = 0;
    return e;
}

/* ── drain task ───────────────────────────────────────────────────────── */

/* FreeRTOS task that flushes the queue when MQTT is connected. Blocks
 * on EVT_KICK_BIT (set by photo_queue_kick() — called from mqtt.c on
 * MQTT_EVENT_CONNECTED). On wake, walks tail→head, publishing each
 * entry; stops if MQTT drops mid-drain (next reconnect kicks again).
 *
 * Concurrency: enqueue + drain both touch the ring under s_mtx, but
 * the per-entry JPEG bytes pointer is stable for the lifetime of the
 * module (allocated once at init, never freed), so the actual publish
 * runs WITHOUT holding the mutex — that lets a concurrent capture
 * enqueue while we're publishing an older frame. We only retake the
 * mutex briefly to mark the slot empty.
 *
 * Delivery acknowledgement is best-effort: esp_mqtt_client_publish
 * with QoS 1 retries internally if the broker doesn't ACK, but there
 * is no callback we can hook to tell when an individual publish
 * actually landed. We treat "still connected after both publishes
 * returned" as "delivered" — wrong only if the broker disconnects in
 * the millisecond gap, in which case the next reconnect's kick will
 * re-attempt the same frame (best case duplicate retained image, no
 * data loss). */
/* Publish the oldest SD-backlog shot: read it back from the card into the
 * drain shadow (sd_storage_read_file: under the FS lock, open/read), publish
 * event + image, pop the reference. A file that is gone (pruned, card
 * formatted or missing) or unreadable is dropped so it can't block the
 * queue; a card held by a running format is retried on the next pass.
 * Returns false when nothing was done (empty, format running, disconnected).
 * drain_task only. */
static bool drain_sd_one(void) {
    sd_ref_t r;
    if (xSemaphoreTake(s_mtx, portMAX_DELAY) != pdTRUE) return false;
    bool have = s_sdq && atomic_load(&s_sdq_count) > 0;
    if (have) r = s_sdq[s_sdq_tail];
    xSemaphoreGive(s_mtx);
    if (!have) return false;

    size_t len = 0;
    esp_err_t re = sd_storage_read_file(r.path, s_drain_shadow, ENTRY_CAP_BYTES, &len);
    if (re == ESP_ERR_TIMEOUT) return false;  /* /debug/sd_format holds the card */
    if (re == ESP_OK && len > 2 && s_drain_shadow[0] == 0xFF && s_drain_shadow[1] == 0xD8) {
        mqtt_publish_photo_event(s_drain_shadow, len, r.trigger, r.path, r.agc_gain,
                                 r.ir_active, r.framesize, r.quality);
        mqtt_publish_photo_image(s_drain_shadow, len);
        if (!mqtt_is_connected()) return false;  /* retry this one on reconnect */
        atomic_fetch_add(&s_drained_total, 1);
    } else {
        ESP_LOGW(TAG, "SD backlog: %s unreadable (%s) — dropped", r.path, esp_err_to_name(re));
        atomic_fetch_add(&s_dropped_total, 1);
    }

    if (xSemaphoreTake(s_mtx, portMAX_DELAY) == pdTRUE) {
        /* pop only if enqueue didn't drop it (full backlog) meanwhile */
        if (atomic_load(&s_sdq_count) > 0 && s_sdq[s_sdq_tail].seq == r.seq &&
            strcmp(s_sdq[s_sdq_tail].path, r.path) == 0) {
            s_sdq_tail = (s_sdq_tail + 1) % SDQ_N;
            atomic_fetch_sub(&s_sdq_count, 1);
        }
        xSemaphoreGive(s_mtx);
    }
    return true;
}

/* Capture time of the oldest queued photo (RAM ring or SD backlog), -1 when
 * both are empty. Takes s_mtx. */
static int64_t oldest_ts_us(void) {
    int64_t t = -1;
    if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(200)) != pdTRUE) return -1;
    if (atomic_load(&s_count) > 0) t = s_ring[s_tail].ts_us;
    if (s_sdq && atomic_load(&s_sdq_count) > 0 && (t < 0 || s_sdq[s_sdq_tail].ts_us < t))
        t = s_sdq[s_sdq_tail].ts_us;
    xSemaphoreGive(s_mtx);
    return t;
}

static bool s_hold_logged = false;  /* drain_task only: one warning per stream */

static void drain_task(void *arg) {
    (void)arg;
    /* Subscribe to TWDT — a wedged broker socket can leave the inner
     * publish loop stuck inside esp_mqtt_client_publish for the MQTT
     * task's network timeout (multi-second) and there's nobody else
     * petting for us. The outer wait uses a bounded timeout (well under
     * the 30 s TWDT window) so the idle path also keeps the watchdog
     * happy without needing an external kick. */
    esp_task_wdt_add(NULL);
    for (;;) {
        EventBits_t bits = xEventGroupWaitBits(
            s_evt, EVT_KICK_BIT,
            /*clear*/ pdTRUE, /*wait_all*/ pdFALSE,
            pdMS_TO_TICKS(10000));
        (void)esp_task_wdt_reset();
        /* A heartbeat with frames still queued drains too — the self-heal
         * for a kick that was swallowed (e.g. the stream-end kick below). */
        if (!(bits & EVT_KICK_BIT) && atomic_load(&s_count) == 0 &&
            atomic_load(&s_sdq_count) == 0)
            continue;
        for (;;) {
            if (!mqtt_is_connected()) break;
            /* #64: while /stream.mjpg (or the manager push) is open, the
             * ~100-200 KB MQTT photo sends compete with the stream's TLS
             * records for internal DMA RAM (esp-aes bounce buffers, lwIP)
             * and stall it with BLE on. Hold them — but only for
             * PHOTO_STREAM_HOLD_MAX_US (#201: a push left running held three
             * boards' photos overnight); the stream end kicks, the 10 s
             * heartbeat re-checks the cap. */
            if (http_server_mjpg_is_active()) {
                int64_t now = esp_timer_get_time();
                int64_t oldest = oldest_ts_us();
                if (photo_stream_hold(true, now, oldest)) break;
                if (!s_hold_logged) {
                    s_hold_logged = true;
                    ESP_LOGW(TAG, "photo held %lld s by a live stream — publishing alongside it",
                             (long long)((now - oldest) / 1000000));
                }
            } else {
                s_hold_logged = false;
            }
            /* #116: not into the on-connect discovery/meta burst — the
             * sync kicks the queue when it is done. */
            if (mqtt_sync_busy()) break;

            /* Oldest first across both queues (by capture time), so the
             * last image published — the retained "latest photo" HA shows —
             * is the newest shot, not a stream-time one read from SD. */
            photo_entry_t snap;
            bool have = false, take_sd = false;
            if (xSemaphoreTake(s_mtx, portMAX_DELAY) == pdTRUE) {
                bool ring = atomic_load(&s_count) > 0;
                bool sdq = s_sdq && atomic_load(&s_sdq_count) > 0;
                take_sd = sdq && (!ring || s_sdq[s_sdq_tail].ts_us <= s_ring[s_tail].ts_us);
                if (ring && !take_sd) {
                    /* Copy metadata struct (cheap), then memcpy the
                     * JPEG bytes into the drain shadow so the source
                     * slot is free to be enqueue-overwritten the moment
                     * we release the mutex. See the s_drain_shadow
                     * declaration for the race rationale. */
                    snap = s_ring[s_tail];
                    memcpy(s_drain_shadow, s_ring[s_tail].jpg, snap.jpg_len);
                    snap.jpg = s_drain_shadow;
                    have = true;
                }
                xSemaphoreGive(s_mtx);
            }
            if (!have) {
                /* the SD backlog's shot is the oldest (or the ring is
                 * empty) — one per pass, same yield + WDT pacing */
                if (!take_sd || !drain_sd_one()) break;
                vTaskDelay(pdMS_TO_TICKS(50));
                (void)esp_task_wdt_reset();
                continue;
            }

            mqtt_publish_photo_event(snap.jpg, snap.jpg_len,
                                     snap.trigger,
                                     snap.path[0] ? snap.path : NULL,
                                     snap.agc_gain, snap.ir_active,
                                     snap.framesize, snap.quality);
            mqtt_publish_photo_image(snap.jpg, snap.jpg_len);
            if (!mqtt_is_connected()) break;

            if (xSemaphoreTake(s_mtx, portMAX_DELAY) == pdTRUE) {
                slot_clear(s_tail);
                s_tail = (s_tail + 1) % RING_N;
                if (atomic_load(&s_count) > 0) atomic_fetch_sub(&s_count, 1);
                atomic_fetch_add(&s_drained_total, 1);
                xSemaphoreGive(s_mtx);
            }
            /* Yield so a flood doesn't monopolise the MQTT outbox —
             * each redelivered shot is ~100-200 KB. */
            vTaskDelay(pdMS_TO_TICKS(50));
            (void)esp_task_wdt_reset();
        }
    }
}

/* ── public API ───────────────────────────────────────────────────────── */

esp_err_t photo_queue_init(void) {
    if (s_inited) return ESP_OK;

    s_mtx = xSemaphoreCreateMutex();
    s_evt = xEventGroupCreate();
    if (!s_mtx || !s_evt) return ESP_ERR_NO_MEM;

    /* Pre-allocate ENTRY_CAP_BYTES per slot — keeps the hot path of
     * enqueue/drain free of malloc/free, and lets us fail FAST at boot
     * if PSRAM is too tight, rather than at the moment of an outage. */
    for (int i = 0; i < RING_N; i++) {
        s_ring[i].jpg = heap_caps_malloc(ENTRY_CAP_BYTES, MALLOC_CAP_SPIRAM);
        if (!s_ring[i].jpg) {
            ESP_LOGE(TAG, "PSRAM alloc failed at slot %d (need %u B × %d)",
                     i, (unsigned)ENTRY_CAP_BYTES, RING_N);
            for (int j = 0; j < i; j++) {
                free(s_ring[j].jpg);
                s_ring[j].jpg = NULL;
            }
            return ESP_ERR_NO_MEM;
        }
        s_ring[i].jpg_len = 0;
    }

    /* One extra slot-sized buffer that drain_task copies the live JPEG
     * into under the mutex before the publish runs unlocked. Closes the
     * pointer-aliasing race window. */
    s_drain_shadow = heap_caps_malloc(ENTRY_CAP_BYTES, MALLOC_CAP_SPIRAM);
    if (!s_drain_shadow) {
        ESP_LOGE(TAG, "PSRAM alloc failed for drain shadow (need %u B)",
                 (unsigned)ENTRY_CAP_BYTES);
        for (int i = 0; i < RING_N; i++) {
            free(s_ring[i].jpg);
            s_ring[i].jpg = NULL;
        }
        return ESP_ERR_NO_MEM;
    }

    /* #64 SD backlog (references only). Optional: without it a stream just
     * falls back to the RAM ring. */
    s_sdq = heap_caps_calloc(SDQ_N, sizeof(sd_ref_t), MALLOC_CAP_SPIRAM);
    if (!s_sdq) ESP_LOGW(TAG, "no PSRAM for the SD backlog — streams use the RAM ring only");

    /* Drain task: blocks on EVT_KICK_BIT, drains queue while MQTT is
     * connected. Priority 3 keeps it out of the way of the audio +
     * camera tasks but above idle telemetry chatter. */
    /* 6144 (matches cam_wrk): drain_task runs the same mqtt_publish_photo_event
     * (~1 KB of locals — cap[]/ev[]) + mqtt_publish_photo_image, whose esp-mqtt
     * transport write runs inline on this task. 4 KB left little headroom over
     * the TLS write frame. */
    BaseType_t ok = xTaskCreate(drain_task, "photo_queue", 6144, NULL, 3, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "drain task create failed");
        return ESP_ERR_NO_MEM;
    }

    s_inited = true;
    ESP_LOGI(TAG, "queue ready (%d slots + 1 drain shadow × %u KB = %u KB PSRAM)",
             RING_N, (unsigned)(ENTRY_CAP_BYTES / 1024),
             (unsigned)((ENTRY_CAP_BYTES * (RING_N + 1)) / 1024));
    return ESP_OK;
}

esp_err_t photo_queue_enqueue(const uint8_t *jpg, size_t jpg_len,
                              const char *trigger, const char *path,
                              int64_t ts_us, uint32_t seq,
                              int agc_gain, bool ir_active,
                              int framesize, int quality) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    if (!jpg || jpg_len == 0) return ESP_ERR_INVALID_ARG;
    if (jpg_len > ENTRY_CAP_BYTES) return ESP_ERR_INVALID_SIZE;

    if (xSemaphoreTake(s_mtx, pdMS_TO_TICKS(200)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    /* #64: during a stream, a shot that is on the SD card is only
     * referenced — sent from the card after the stream (no JPEG copy). */
    if (s_sdq && path && path[0] && http_server_mjpg_is_active()) {
        if (atomic_load(&s_sdq_count) >= SDQ_N) {
            s_sdq_tail = (s_sdq_tail + 1) % SDQ_N;
            atomic_fetch_sub(&s_sdq_count, 1);
            atomic_fetch_add(&s_dropped_total, 1);
        }
        sd_ref_t *r = &s_sdq[s_sdq_head];
        snprintf(r->trigger, sizeof(r->trigger), "%s", trigger ? trigger : "");
        snprintf(r->path, sizeof(r->path), "%s", path);
        r->ts_us = ts_us;
        r->seq = seq;
        r->agc_gain = agc_gain;
        r->ir_active = ir_active;
        r->framesize = framesize;
        r->quality = quality;
        s_sdq_head = (s_sdq_head + 1) % SDQ_N;
        atomic_fetch_add(&s_sdq_count, 1);
        xSemaphoreGive(s_mtx);
        return ESP_OK;
    }

    /* If full, drop OLDEST. Then write into freshly-vacated tail slot's
     * old position by advancing tail (since head will overwrite tail). */
    if (atomic_load(&s_count) >= RING_N) {
        slot_clear(s_tail);
        s_tail = (s_tail + 1) % RING_N;
        atomic_fetch_sub(&s_count, 1);
        atomic_fetch_add(&s_dropped_total, 1);
    }

    photo_entry_t *e = slot_write_init(s_head);
    memcpy(e->jpg, jpg, jpg_len);
    e->jpg_len = jpg_len;
    if (trigger) {
        strncpy(e->trigger, trigger, TRIGGER_MAX - 1);
        e->trigger[TRIGGER_MAX - 1] = 0;
    } else {
        e->trigger[0] = 0;
    }
    if (path) {
        strncpy(e->path, path, PATH_MAX_Q - 1);
        e->path[PATH_MAX_Q - 1] = 0;
    } else {
        e->path[0] = 0;
    }
    e->ts_us = ts_us;
    e->seq = seq;
    e->agc_gain = agc_gain;
    e->ir_active = ir_active;
    e->framesize = framesize;
    e->quality = quality;

    s_head = (s_head + 1) % RING_N;
    atomic_fetch_add(&s_count, 1);
    atomic_fetch_add(&s_bytes_total, jpg_len);

    xSemaphoreGive(s_mtx);

    ESP_LOGI(TAG, "enqueued seq=%" PRIu32 " (%u B), depth=%u",
             seq, (unsigned)jpg_len, (unsigned)photo_queue_depth());
    return ESP_OK;
}

void photo_queue_kick(void) {
    if (!s_inited) return;
    xEventGroupSetBits(s_evt, EVT_KICK_BIT);
}

size_t photo_queue_depth(void) {
    if (!s_inited) return 0;
    return atomic_load(&s_count) + atomic_load(&s_sdq_count);  /* RAM ring + SD backlog */
}

size_t photo_queue_bytes(void) {
    return atomic_load(&s_bytes_total);
}

uint32_t photo_queue_dropped_total(void) {
    return atomic_load(&s_dropped_total);
}

uint32_t photo_queue_drained_total(void) {
    return atomic_load(&s_drained_total);
}
