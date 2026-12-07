/* sd_storage.c — microSD on XIAO ESP32-S3 Sense expansion.
 *
 * SDIO 1-bit mode using SDMMC peripheral on:
 *   CLK   = GPIO7
 *   CMD   = GPIO9
 *   DAT0  = GPIO8
 *
 * 1-bit (not 4-bit) because XIAO Sense only routes DAT0; DAT1-3 are
 * not bonded to expansion connector. Throughput ~3-4 MB/s, plenty
 * for trail-cam JPEGs.
 */

#include "sd_storage.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "app_config.h"
#include "config.h"
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "esp_vfs_fat.h"
#include "sd_layout.h"
#include "sdmmc_cmd.h"

/* Feed the TWDT only from a subscribed task. Autoprune runs on sd_maint (not
 * subscribed) as well as from capture paths (cam_wrk, subscribed); IDF 6.1
 * logs "task not found" as an error for every unsubscribed reset, which on
 * sd_maint meant one bogus E line per 30 s prune pass (#112). */
static inline void wdt_feed(void) {
    if (esp_task_wdt_status(NULL) == ESP_OK) (void)esp_task_wdt_reset();
}

static const char *TAG = "sd";

#define MOUNT_POINT "/sdcard"

/* Retention pass bounds — keep a single autoprune call cheap so it never
 * stalls the capture task even when the legacy root bucket holds thousands of
 * loose files. Whatever's left is cleared on the next capture. */
#define PRUNE_HYSTERESIS         5    /* free target = min_free_pct + this */
#define PRUNE_MAX_FILES_PER_PASS 300
#define PRUNE_MAX_DIRS_PER_PASS  16
#define PRUNE_BATCH              96   /* names gathered per opendir scan */
#define PRUNE_NAME_MAX           64

static sdmmc_card_t *s_card = NULL;
static bool s_mounted = false;

/* Writers (capture, prune, migrate) vs /debug/sd_format (#65): a format
 * rebuilds the FAT under a running f_open and the writer dereferences freed
 * directory state (LoadProhibited in dir_find). Format holds this for its
 * whole run; writers wait up to FS_WRITE_WAIT_MS and give up rather than
 * stall the capture task into its watchdog. Recursive: write_capture →
 * write_file. Created on the first successful mount. */
#define FS_WRITE_WAIT_MS 10000
static SemaphoreHandle_t s_fs_mtx = NULL;
static StaticSemaphore_t s_fs_mtx_buf;

static void fs_lock_init(void) {
    if (!s_fs_mtx) s_fs_mtx = xSemaphoreCreateRecursiveMutexStatic(&s_fs_mtx_buf);
}

static bool fs_lock(void) {
    return s_fs_mtx && xSemaphoreTakeRecursive(s_fs_mtx, pdMS_TO_TICKS(FS_WRITE_WAIT_MS)) == pdTRUE;
}

static void fs_unlock(void) { xSemaphoreGiveRecursive(s_fs_mtx); }

static atomic_uint_least32_t s_pruned_files = 0;
static atomic_ullong        s_pruned_bytes = 0;
static atomic_uint_least32_t s_listing_gen  = 0;
/* Last day directory we mkdir'd, so we only hit the FS on day rollover. */
static char s_ensured_day[SD_LAYOUT_DAY_LEN] = {0};
/* Last successfully-stored capture (day bucket + leaf filename) so the web UI
 * can deep-link the home preview to /view?d=&f=. Written by the capture task,
 * read by the HTTP task — both short strings copied as a unit under a spinlock
 * (sub-µs hold). Empty until the first stored frame. */
static portMUX_TYPE s_last_photo_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_last_day[SD_LAYOUT_DAY_LEN] = {0};
static char s_last_leaf[SD_LAYOUT_LEAF_MAX] = {0};
/* Legacy migration self-disables once the root has no loose *.jpg left. */
static bool s_migrate_done = false;
/* Loose legacy *.jpg at the root (#184): -1 until the first migration pass
 * has counted them (one full root scan per mount), then kept up to date. */
static atomic_int s_root_files = -1;
/* errno of the last failed day-folder mkdir on the capture path, 0 once one
 * succeeds — so "SD save failed" says why (EACCES = root dir full, #184). */
static atomic_int s_mkdir_errno = 0;
/* Legacy files the migration may still delete to free root entries (#184):
 * ONE per mount. One is all a full root needs (its 4 entries fit the day
 * folder, then every move frees more); the cap keeps a card where mkdir
 * fails with EACCES for some other reason from losing a photo every pass. */
static int s_drop_budget = 1;

/* Provably-bounded string copy. dirent.d_name is char[256], so the compiler
 * (correctly, in the abstract) flags strncpy/snprintf of it into our small
 * bucket-name buffers as a possible truncation — even though classification
 * guarantees these are ≤10-char date dirs / "boot" / "root". An explicit
 * length-clamped memcpy is provably in-bounds and silences both
 * -Wstringop-truncation and -Wformat-truncation. */
static void copy_bounded(char *dst, size_t dstsize, const char *src) {
    if (!dst || dstsize == 0) return;
    size_t n = strlen(src);
    if (n >= dstsize) n = dstsize - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static esp_err_t mount_internal(bool format_on_fail) {
    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = format_on_fail,
        .max_files              = 5,
        .allocation_unit_size   = 16 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_1BIT;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;

    sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_cfg.width = 1;
    slot_cfg.clk = SD_CLK_PIN;
    slot_cfg.cmd = SD_CMD_PIN;
    slot_cfg.d0  = SD_DAT0_PIN;
    /* d1..d3 unused in 1-bit mode */
    slot_cfg.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    return esp_vfs_fat_sdmmc_mount(MOUNT_POINT, &host, &slot_cfg,
                                   &mount_cfg, &s_card);
}

/* Run mount_internal() on a throwaway task instead of the caller's.
 *
 * ESP-IDF 6.1 bug: a failed mount tears the SDMMC controller down, and
 * sd_host_del_sdmmc_controller() takes the controller mutex and then deletes
 * it without giving it back. FreeRTOS keeps counting it as held by the
 * calling task, so that task never drops an inherited priority again: after
 * one failed mount (no card) the main loop ran at priority 20 instead of 1
 * for the rest of the boot, above tcpip, and so did the httpd task after a
 * failed /debug/sd_remount. A short-lived task takes the bogus count with it
 * when it is deleted.
 *
 * Its stack lives in PSRAM (#99): at runtime, with BLE on and a stream or two
 * open, internal RAM had no 8 KB block left (bench: 14 KB free, largest
 * 7.7 KB), so xTaskCreate failed and /debug/sd_remount answered
 * ESP_ERR_NO_MEM while the boot mount of the same card worked. A PSRAM stack
 * is safe here because the mount task does no flash operation (SDMMC + FATFS
 * only, no NVS) — the cache-disabled stack assert only hits the task that
 * runs one. */
typedef struct {
    bool format_on_fail;
    esp_err_t ret;
    SemaphoreHandle_t done;
} mount_job_t;

static void mount_task(void *arg) {
    mount_job_t *job = (mount_job_t *)arg;
    job->ret = mount_internal(job->format_on_fail);
    xSemaphoreGive(job->done);
    vTaskDeleteWithCaps(NULL);  /* PSRAM stack (WithCaps) — free it accordingly */
}

static esp_err_t mount_isolated(bool format_on_fail) {
    mount_job_t job = {.format_on_fail = format_on_fail, .ret = ESP_FAIL};
    job.done = xSemaphoreCreateBinary();
    if (!job.done) {
        ESP_LOGE(TAG, "mount_isolated: no RAM for the done semaphore");
        return ESP_ERR_NO_MEM;
    }
    /* Same priority as the caller, so the mount runs as it did inline. 8 KB
     * covers the FATFS format path (its work buffer is heap-allocated). */
    if (xTaskCreatePinnedToCoreWithCaps(mount_task, "sd_mount", 8192, &job,
                                        uxTaskPriorityGet(NULL), NULL,
                                        tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "mount_isolated: no RAM for the mount task — PSRAM "
                      "largest %u, internal free %u largest %u",
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        vSemaphoreDelete(job.done);
        return ESP_ERR_NO_MEM;
    }
    /* No timeout: the mount itself is bounded by the SDMMC command timeouts,
     * and the caller blocked on it the same way when it ran inline. */
    xSemaphoreTake(job.done, portMAX_DELAY);
    vSemaphoreDelete(job.done);
    return job.ret;
}

esp_err_t sd_storage_init(void) {
    if (s_mounted) return ESP_OK;
    /* sd_enabled OFF hands d8..d10 to the pin map: the SDMMC host must not
     * claim GPIO7/8/9 (it did, so a power rail mapped there never reached
     * its pad). */
    if (!app_config_get_bool("sd_enabled")) {
        ESP_LOGI(TAG, "sd_enabled is off — card not mounted, d8..d10 left to the pin map");
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t err = mount_isolated(false);
    if (err != ESP_OK) {
        if (err == ESP_FAIL) {
            ESP_LOGW(TAG, "FATFS mount failed (corrupt or unformatted) — "
                          "run /debug/sd_format?confirm=yes to wipe + format");
        } else if (err == ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "no card detected");
        } else {
            ESP_LOGW(TAG, "sdmmc mount: 0x%x", err);
        }
        return err;
    }

    fs_lock_init();
    s_mounted = true;
    ESP_LOGI(TAG, "mounted %s — %s, %lluMB",
             MOUNT_POINT, s_card->cid.name,
             ((uint64_t)s_card->csd.capacity * s_card->csd.sector_size) /
                 (1024ULL * 1024ULL));
    return ESP_OK;
}

esp_err_t sd_storage_format_unmounted(void) {
    if (s_mounted) return ESP_ERR_INVALID_STATE;
    if (!app_config_get_bool("sd_enabled")) return ESP_ERR_NOT_SUPPORTED;   /* pins are the map's */
    ESP_LOGW(TAG, "formatting unmounted card — all data will be lost");
    esp_err_t err = mount_isolated(true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mount-with-format failed: %s", esp_err_to_name(err));
        return err;
    }
    fs_lock_init();
    s_mounted = true;
    ESP_LOGI(TAG, "format+mount done — %s is fresh FAT32 (%s, %lluMB)",
             MOUNT_POINT, s_card->cid.name,
             ((uint64_t)s_card->csd.capacity * s_card->csd.sector_size) /
                 (1024ULL * 1024ULL));
    return ESP_OK;
}

bool sd_storage_ready(void) { return s_mounted; }

void sd_storage_stats(uint64_t *free_bytes, uint64_t *total_bytes) {
    if (free_bytes) *free_bytes = 0;
    if (total_bytes) *total_bytes = 0;
    if (!s_mounted) return;

    FATFS *fs = NULL;
    DWORD free_clusters = 0;
    if (f_getfree("0:", &free_clusters, &fs) != FR_OK || !fs) return;

    uint64_t cluster_bytes = (uint64_t)fs->csize * 512;
    if (total_bytes) *total_bytes = ((uint64_t)fs->n_fatent - 2) * cluster_bytes;
    if (free_bytes)  *free_bytes  = (uint64_t)free_clusters * cluster_bytes;
}

esp_err_t sd_storage_format(void) {
    if (!s_mounted || !s_card) return ESP_ERR_INVALID_STATE;
    ESP_LOGW(TAG, "reformatting %s — all data will be lost", MOUNT_POINT);
    if (!fs_lock()) return ESP_ERR_TIMEOUT; /* a writer is mid-file; retry */
    esp_err_t e = esp_vfs_fat_sdcard_format(MOUNT_POINT, s_card);
    /* Everything cached about the old tree is gone with it: the day dir we
     * mkdir'd (the next capture would write into a missing directory), the
     * last-photo deep link, the migration verdict, the listing cache. */
    s_ensured_day[0] = '\0';
    s_migrate_done = false;
    atomic_store(&s_root_files, -1);
    atomic_store(&s_mkdir_errno, 0);
    s_drop_budget = 1;
    taskENTER_CRITICAL(&s_last_photo_lock);
    s_last_day[0] = s_last_leaf[0] = '\0';
    taskEXIT_CRITICAL(&s_last_photo_lock);
    atomic_fetch_add(&s_listing_gen, 1);
    fs_unlock();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "format failed: %s", esp_err_to_name(e));
        return e;
    }
    ESP_LOGI(TAG, "format done — %s is fresh FAT32", MOUNT_POINT);
    return ESP_OK;
}

static esp_err_t write_file_locked(const char *path, const uint8_t *data, size_t len);

esp_err_t sd_storage_write_file(const char *path, const uint8_t *data,
                                size_t len) {
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    if (!fs_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t e = write_file_locked(path, data, len);
    fs_unlock();
    return e;
}

esp_err_t sd_storage_read_file(const char *path, uint8_t *buf, size_t cap,
                               size_t *out_len) {
    *out_len = 0;
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    if (!fs_lock()) return ESP_ERR_TIMEOUT;
    esp_err_t e = ESP_OK;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fs_unlock();
        return ESP_ERR_NOT_FOUND;
    }
    size_t got = 0;
    for (;;) {
        size_t want = cap - got > 4096 ? 4096 : cap - got;
        if (want == 0) {  /* buffer full: is there more? */
            uint8_t extra;
            if (read(fd, &extra, 1) > 0) e = ESP_ERR_INVALID_SIZE;
            break;
        }
        ssize_t r = read(fd, buf + got, want);
        if (r < 0) {
            if (errno == EINTR) continue;
            e = ESP_FAIL;
            break;
        }
        if (r == 0) break;  /* EOF */
        got += (size_t)r;
    }
    close(fd);
    fs_unlock();
    *out_len = got;
    return e;
}

static esp_err_t write_file_locked(const char *path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return ESP_FAIL;
    size_t wr = fwrite(data, 1, len, f);
    /* ESP-IDF's FATFS port doesn't always commit the directory entry on
     * fclose alone — observed symptom: write returns OK, log says
     * "saved", but readdir() doesn't see the file even seconds later
     * (only after a subsequent unrelated FS operation forces a sync).
     * fflush + fsync forces both the file data and the directory inode
     * out to the SD card before we return. */
    fflush(f);
    int fd = fileno(f);
    if (fd >= 0) fsync(fd);
    fclose(f);
    if (wr != len) {
        /* Card filled mid-write — drop the truncated file so it isn't later
         * listed and served by /photo as a corrupt image (or counted in the
         * /photos.json byte totals). The caller retries after a prune. */
        unlink(path);
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* ── date-tree capture write ─────────────────────────────────────────────── */

/* mkdir /sdcard/<day> unless we already did this day. Idempotent; an
 * already-existing dir (EEXIST) counts as ensured. On any other failure we
 * leave s_ensured_day untouched so the next write retries the mkdir. */
static void ensure_day_dir(const char *day) {
    if (strcmp(day, s_ensured_day) == 0) return;
    char p[32];
    snprintf(p, sizeof(p), "%s/%s", MOUNT_POINT, day);
    if (mkdir(p, 0775) == 0 || errno == EEXIST) {
        strncpy(s_ensured_day, day, sizeof(s_ensured_day) - 1);
        s_ensured_day[sizeof(s_ensured_day) - 1] = '\0';
        atomic_store(&s_mkdir_errno, 0);
    } else {
        int e = errno;
        atomic_store(&s_mkdir_errno, e);
        ESP_LOGW(TAG, "mkdir %s failed (errno=%d%s)", p, e,
                 e == EACCES ? ", root directory full?" : "");
    }
}

esp_err_t sd_storage_write_capture(const struct tm *tm, const char *mac_tag,
                                   const char *trig, uint32_t seq,
                                   const uint8_t *data, size_t len,
                                   char *out_fullpath, size_t cap) {
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    if (!fs_lock()) return ESP_ERR_TIMEOUT;
    char day[SD_LAYOUT_DAY_LEN];
    sd_layout_day_for_time(tm, day, sizeof(day));
    ensure_day_dir(day);
    char leaf[SD_LAYOUT_LEAF_MAX];
    sd_layout_leaf_name(tm, mac_tag, trig, seq, leaf, sizeof(leaf));
    char path[128];
    snprintf(path, sizeof(path), "%s/%s/%s", MOUNT_POINT, day, leaf);
    esp_err_t e = write_file_locked(path, data, len);
    fs_unlock();
    if (e == ESP_OK) {
        atomic_fetch_add(&s_listing_gen, 1);
        taskENTER_CRITICAL(&s_last_photo_lock);
        strncpy(s_last_day, day, sizeof(s_last_day) - 1);
        s_last_day[sizeof(s_last_day) - 1] = '\0';
        strncpy(s_last_leaf, leaf, sizeof(s_last_leaf) - 1);
        s_last_leaf[sizeof(s_last_leaf) - 1] = '\0';
        taskEXIT_CRITICAL(&s_last_photo_lock);
        if (out_fullpath && cap) {
            strncpy(out_fullpath, path, cap - 1);
            out_fullpath[cap - 1] = '\0';
        }
    }
    return e;
}

/* Last stored capture's day bucket + leaf filename for a /view?d=&f= deep
 * link. Returns false (and leaves the buffers untouched) until the first
 * frame has been persisted this boot. Thread-safe vs the capture task. */
bool sd_storage_last_photo(char *day, size_t day_cap, char *leaf, size_t leaf_cap) {
    bool have;
    taskENTER_CRITICAL(&s_last_photo_lock);
    have = (s_last_leaf[0] != '\0');
    if (have) {
        if (day && day_cap) {
            strncpy(day, s_last_day, day_cap - 1);
            day[day_cap - 1] = '\0';
        }
        if (leaf && leaf_cap) {
            strncpy(leaf, s_last_leaf, leaf_cap - 1);
            leaf[leaf_cap - 1] = '\0';
        }
    }
    taskEXIT_CRITICAL(&s_last_photo_lock);
    return have;
}

/* ── retention (autoprune) ───────────────────────────────────────────────── */

void sd_storage_pruned_stats(uint32_t *files, uint64_t *bytes) {
    if (files) *files = atomic_load(&s_pruned_files);
    if (bytes) *bytes = atomic_load(&s_pruned_bytes);
}

uint32_t sd_storage_listing_gen(void) { return atomic_load(&s_listing_gen); }

/* Delete files from one bucket. For "root" (legacy loose files) only *.jpg at
 * the card root are removed and the root dir is never rmdir'd; for a dated day
 * or "boot" every file is removed and the now-empty dir is rmdir'd. Gathers a
 * batch of names first (rather than unlinking mid-readdir) to avoid the FATFS
 * readdir-vs-mutate quirk. Returns true if the bucket was fully drained. */
static bool prune_drain_bucket(const char *bucket, int *budget) {
    bool is_root = (strcmp(bucket, SD_LAYOUT_ROOT) == 0);
    char dirpath[32];
    if (is_root)
        snprintf(dirpath, sizeof(dirpath), "%s", MOUNT_POINT);
    else
        snprintf(dirpath, sizeof(dirpath), "%s/%s", MOUNT_POINT, bucket);

    char (*names)[PRUNE_NAME_MAX] = malloc((size_t)PRUNE_BATCH * PRUNE_NAME_MAX);
    if (!names) return false;
    DIR *d = opendir(dirpath);
    if (!d) {
        free(names);
        return false;
    }
    int n = 0;
    bool more = false;
    int scanned = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        /* readdir itself can stall per-entry on a near-EOL card — the exact
         * failure mode autoprune exists for — so feed the WDT during the scan
         * too, not just the unlink loop. */
        if (++scanned % 32 == 0) wdt_feed();
        const char *nm = e->d_name;
        if (is_root) {
            if (sd_layout_classify(nm) != SD_BUCKET_ROOT_JPG) continue;
        } else {
            if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0')))
                continue;
        }
        if (n >= PRUNE_BATCH) {
            more = true;
            break;
        }
        copy_bounded(names[n], PRUNE_NAME_MAX, nm);
        n++;
    }
    closedir(d);

    int deleted = 0, since_wdt = 0;
    for (int i = 0; i < n && *budget > 0; i++) {
        char fp[160];
        snprintf(fp, sizeof(fp), "%s/%s", dirpath, names[i]);
        struct stat st;
        uint64_t sz = (stat(fp, &st) == 0) ? (uint64_t)st.st_size : 0;
        if (unlink(fp) == 0) {
            atomic_fetch_add(&s_pruned_files, 1);
            atomic_fetch_add(&s_pruned_bytes, sz);
            (*budget)--;
            deleted++;
        }
        /* Reset every 8 stat+unlink pairs: on a degraded card each pair can
         * take >100 ms, and the committed task-WDT timeout is as low as 5 s. */
        if (++since_wdt >= 8) {
            since_wdt = 0;
            wdt_feed();
        }
    }
    free(names);

    bool drained = (!more && deleted == n);
    if (drained && !is_root) rmdir(dirpath);  /* drop the now-empty day/boot dir */
    return drained;
}

/* Scan the card root and return the oldest prunable bucket name into `out`
 * (never `today`). false if only today's bucket remains. */
static bool find_oldest_bucket(const char *today, char *out, size_t cap) {
    DIR *d = opendir(MOUNT_POINT);
    if (!d) return false;
    char best[SD_LAYOUT_DAY_LEN];
    best[0] = '\0';
    bool have = false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        sd_bucket_kind_t k = sd_layout_classify(e->d_name);
        const char *cand = NULL;
        if (k == SD_BUCKET_DATE) {
            if (strcmp(e->d_name, today) == 0) continue;  /* never today */
            cand = e->d_name;
        } else if (k == SD_BUCKET_BOOT) {
            if (strcmp(today, SD_LAYOUT_BOOT_DIR) == 0) continue;  /* pre-sync run */
            cand = SD_LAYOUT_BOOT_DIR;
        } else if (k == SD_BUCKET_ROOT_JPG) {
            cand = SD_LAYOUT_ROOT;
        } else {
            continue;
        }
        if (!have || sd_layout_bucket_cmp_oldest_first(cand, best) < 0) {
            copy_bounded(best, sizeof(best), cand);
            have = true;
        }
    }
    closedir(d);
    if (have && out && cap)
        copy_bounded(out, cap, best);
    return have;
}

static void autoprune_locked(int min_free_pct, int keep_days, int max_files) {
    if (!s_mounted) return;
    if (min_free_pct < 0) min_free_pct = 0;
    if (min_free_pct > 90) min_free_pct = 90;

    char today[SD_LAYOUT_DAY_LEN];
    struct tm tm_now;
    {
        time_t now = time(NULL);
        localtime_r(&now, &tm_now);
        sd_layout_day_for_time(&tm_now, today, sizeof(today));
    }

    int file_budget = (max_files > 0 && max_files < PRUNE_MAX_FILES_PER_PASS)
                          ? max_files : PRUNE_MAX_FILES_PER_PASS;
    int dirs_done = 0;
    uint32_t files_before = atomic_load(&s_pruned_files);

    /* Age-based pass: gather old dated days, then drain them. Collect names
     * first so we don't rmdir entries out from under the root readdir. */
    if (keep_days > 0) {
        char old[PRUNE_MAX_DIRS_PER_PASS][SD_LAYOUT_DAY_LEN];
        int no = 0;
        DIR *d = opendir(MOUNT_POINT);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL && no < PRUNE_MAX_DIRS_PER_PASS) {
                if (sd_layout_classify(e->d_name) == SD_BUCKET_DATE &&
                    strcmp(e->d_name, today) != 0 &&
                    sd_layout_day_older_than(e->d_name, &tm_now, keep_days)) {
                    copy_bounded(old[no], SD_LAYOUT_DAY_LEN, e->d_name);
                    no++;
                }
            }
            closedir(d);
        }
        for (int i = 0; i < no && file_budget > 0; i++) {
            ESP_LOGW(TAG, "autoprune: dropping aged day %s (keep_days=%d)",
                     old[i], keep_days);
            prune_drain_bucket(old[i], &file_budget);
            dirs_done++;
        }
    }

    /* Space-based pass: drop oldest buckets until free climbs over target. */
    int target = min_free_pct + PRUNE_HYSTERESIS;
    if (target > 95) target = 95;
    while (dirs_done < PRUNE_MAX_DIRS_PER_PASS && file_budget > 0) {
        /* find_oldest_bucket does a full root readdir each iteration; on a huge
         * legacy root that's non-trivial, so feed the WDT between buckets. */
        wdt_feed();
        uint64_t fb = 0, tb = 0;
        sd_storage_stats(&fb, &tb);
        if (tb == 0) break;
        int free_pct = (int)((fb * 100ULL) / tb);
        if (free_pct >= target) break;
        char oldest[SD_LAYOUT_DAY_LEN];
        if (!find_oldest_bucket(today, oldest, sizeof(oldest))) break;  /* only today */
        ESP_LOGW(TAG, "autoprune: free %d%% < target %d%% — dropping oldest bucket %s",
                 free_pct, target, oldest);
        prune_drain_bucket(oldest, &file_budget);
        dirs_done++;
    }

    uint32_t freed = atomic_load(&s_pruned_files) - files_before;
    if (freed) {
        atomic_fetch_add(&s_listing_gen, 1);  /* listing changed */
        ESP_LOGI(TAG, "autoprune: removed %" PRIu32 " file(s) this pass "
                      "(%" PRIu32 " total)", freed, atomic_load(&s_pruned_files));
    }
}

/* ── legacy migration (flat root → day buckets) ──────────────────────────── */

/* VFS ops for sd_layout_migrate_batch (the decisions live there, natively
 * tested against an emulated full FAT root — #184). Each returns 0 or errno. */
static int mig_mkdir(void *ctx, const char *day) {
    (void)ctx;
    char p[32];
    snprintf(p, sizeof(p), "%s/%s", MOUNT_POINT, day);
    return mkdir(p, 0775) == 0 ? 0 : errno;
}

static int mig_move(void *ctx, const char *name, const char *day) {
    (void)ctx;
    char src[160], dst[200];
    snprintf(src, sizeof(src), "%s/%s", MOUNT_POINT, name);
    snprintf(dst, sizeof(dst), "%s/%s/%s", MOUNT_POINT, day, name);
    int r = rename(src, dst) == 0 ? 0 : errno;
    wdt_feed();  /* a rename is two directory writes; slow on a tired card */
    return r;
}

static int mig_drop(void *ctx, const char *name) {
    (void)ctx;
    char p[160];
    snprintf(p, sizeof(p), "%s/%s", MOUNT_POINT, name);
    if (unlink(p) != 0) return errno;
    ESP_LOGW(TAG, "migrate: root directory full — deleted %s to make room "
                  "for its day folder", name);
    return 0;
}

/* Held by the debug fill (#184 HIL) so a half-filled root isn't migrated
 * under the test; RAM only — a reboot releases it, like on the field. */
static bool s_migrate_hold = false;

static int migrate_step_locked(int max_files) {
    if (!s_mounted || s_migrate_done || s_migrate_hold || max_files <= 0) return 0;

    int batch = (max_files < PRUNE_BATCH) ? max_files : PRUNE_BATCH;
    char (*names)[PRUNE_NAME_MAX] = malloc((size_t)batch * PRUNE_NAME_MAX);
    const char **ptrs = malloc((size_t)batch * sizeof(*ptrs));
    if (!names || !ptrs) {
        free(names);
        free(ptrs);
        return 0;
    }

    DIR *d = opendir(MOUNT_POINT);
    if (!d) {
        free(names);
        free(ptrs);
        return 0;
    }
    /* The first pass after mount reads the whole root to count the legacy
     * files (diag/selftest sd_root_files); later passes stop at a full batch.
     * Only names the migration can place are batched, so unrecognized loose
     * *.jpg can't fill every batch and stall it. */
    bool count_all = (atomic_load(&s_root_files) < 0);
    int n = 0, scanned = 0, legacy = 0;
    struct dirent *e;
    char tgt[SD_LAYOUT_DAY_LEN];
    while ((e = readdir(d)) != NULL) {
        if (++scanned % 32 == 0) wdt_feed();
        if (sd_layout_classify(e->d_name) != SD_BUCKET_ROOT_JPG) continue;
        legacy++;
        if (n < batch && sd_layout_legacy_target(e->d_name, tgt, sizeof(tgt))) {
            copy_bounded(names[n], PRUNE_NAME_MAX, e->d_name);
            ptrs[n] = names[n];
            n++;
        } else if (n >= batch && !count_all) {
            break;
        }
    }
    closedir(d);
    if (count_all) atomic_store(&s_root_files, legacy);

    sd_migrate_ops_t ops = {mig_mkdir, mig_move, mig_drop, NULL};
    sd_migrate_result_t r = sd_layout_migrate_batch(ptrs, n, &ops, s_drop_budget);
    s_drop_budget -= r.dropped;
    free(names);
    free(ptrs);

    int gone = r.moved + r.dropped;
    if (gone) {
        int left = atomic_load(&s_root_files) - gone;
        atomic_store(&s_root_files, left < 0 ? 0 : left);
        atomic_fetch_add(&s_listing_gen, 1);
        ESP_LOGI(TAG, "migrate: moved %d legacy file(s) into day buckets%s",
                 r.moved, r.dropped ? " (1 deleted: root directory was full)" : "");
    }
    /* Self-disable when there's nothing left to do: no placeable legacy file
     * (n==0), or a pass that made no progress at all — no point rescanning
     * the root every 30 s for the rest of the boot; the next boot retries.
     * Before #184 a full root landed here on the first pass, forever. */
    if (n == 0) {
        s_migrate_done = true;
        ESP_LOGI(TAG, "migrate: root clean — legacy migration complete");
    } else if (gone == 0) {
        s_migrate_done = true;
        ESP_LOGW(TAG, "migrate: no progress (%d failed, last errno=%d) — "
                      "stopped until the next boot", r.failed, r.last_errno);
    }
    return r.moved;
}

#ifdef CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS
/* Fill the root directory for the #184 HIL test, as fast as the card allows:
 *   pad    — 240-char non-*.jpg names, 20 entries each (the bulk; a full
 *            255-char name fails with EINVAL in the VFS/FatFs path handling)
 *   legacy — "20260522-<seq>_00_53_18_hil.jpg", 4 entries, migratable
 *   short  — "P<seq>.PAD", plain 8.3 = 1 entry (tops off the last slots)
 * Empty files. Stops at the first create that fails (EACCES = full) or after
 * budget_ms, so the one httpd task isn't blocked for long — call it again. */
int sd_storage_debug_fill(const char *kind, int budget_ms, int *err) {
    static uint32_t seq = 0;
    if (err) *err = 0;
    if (!s_mounted) {
        if (err) *err = ENODEV;
        return 0;
    }
    if (!fs_lock()) {
        if (err) *err = EBUSY;
        return 0;
    }
    s_migrate_hold = true;
    int64_t until = esp_timer_get_time() + (int64_t)budget_ms * 1000;
    int made = 0;
    char p[sizeof(MOUNT_POINT) + 1 + 240];
    while (esp_timer_get_time() < until) {
        seq++;
        if (strcmp(kind, "pad") == 0) {
            /* The first 6 chars unique: FatFs' numbered short name is
             * base[0..5]+"~1", and a shared base costs ~1..~5 (one full
             * directory scan each) before it falls back to a hash. */
            int n = snprintf(p, sizeof(p), "%s/%06" PRIu32 "_pad_", MOUNT_POINT,
                             seq % 1000000);
            memset(p + n, 'x', sizeof(p) - 1 - (size_t)n);
            p[sizeof(p) - 1] = '\0';  /* leaf = exactly 240 chars */
        } else if (strcmp(kind, "legacy") == 0) {
            snprintf(p, sizeof(p), "%s/20260522-%06" PRIu32 "_00_53_18_hil.jpg",
                     MOUNT_POINT, seq % 1000000);
        } else {
            snprintf(p, sizeof(p), "%s/P%07" PRIu32 ".PAD", MOUNT_POINT, seq % 10000000);
        }
        FILE *f = fopen(p, "wb");
        if (!f) {
            if (err) *err = errno;
            break;
        }
        fclose(f);
        made++;
    }
    if (made) atomic_fetch_add(&s_listing_gen, 1);
    fs_unlock();
    return made;
}
#endif

int sd_storage_root_files(void) { return atomic_load(&s_root_files); }

int sd_storage_mkdir_errno(void) { return atomic_load(&s_mkdir_errno); }

/* Public writers: the FS lock around the work (see s_fs_mtx). A pass that
 * can't get it in time (a format is running) is simply skipped — both run
 * again on the next capture / housekeeping tick. */
void sd_storage_autoprune(int min_free_pct, int keep_days, int max_files) {
    if (!s_mounted || !fs_lock()) return;
    autoprune_locked(min_free_pct, keep_days, max_files);
    fs_unlock();
}

int sd_storage_migrate_step(int max_files) {
    if (!s_mounted || !fs_lock()) return 0;
    int moved = migrate_step_locked(max_files);
    fs_unlock();
    return moved;
}
