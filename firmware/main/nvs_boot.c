/* nvs_boot.c — see nvs_boot.h. */

#include "nvs_boot.h"

#include <stdlib.h>
#include <string.h>

#include "esp_efuse.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "nvs_boot";

#define PART     NVS_DEFAULT_PART_NAME
#define KEY_BLK  ((esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID))
/* The request flag. Its name doubles as the "this partition is still
 * plaintext" marker: entries of an encrypted partition are ciphertext, so the
 * name is only readable on flash before the migration erased it. */
#define REQ_NS   "nvs_boot"
#define REQ_KEY  "cb_nvs_enc_req"

static const char *s_state = "plain";

static bool key_burned(void) {
    return esp_efuse_get_key_purpose(KEY_BLK) == ESP_EFUSE_KEY_PURPOSE_HMAC_UP;
}

/* Raw scan of the partition for the request flag's name. */
static bool plaintext_flag_on_flash(void) {
    const esp_partition_t *p = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, PART);
    if (!p) return false;
    uint8_t *buf = malloc(4096);
    if (!buf) return false;
    bool found = false;
    for (size_t off = 0; off < p->size && !found; off += 4096) {
        if (esp_partition_read(p, off, buf, 4096) != ESP_OK) break;
        found = memmem(buf, 4096, REQ_KEY, sizeof(REQ_KEY) - 1) != NULL;
    }
    free(buf);
    return found;
}

typedef struct {
    char ns[NVS_NS_NAME_MAX_SIZE];
    char key[NVS_KEY_NAME_MAX_SIZE];
    nvs_type_t type;
    uint64_t num;   /* integer types */
    void *data;     /* STR / BLOB */
    size_t len;
} item_t;

static void free_items(item_t *it, size_t n) {
    for (size_t i = 0; i < n; i++) free(it[i].data);
    free(it);
}

static esp_err_t read_item(nvs_handle_t h, item_t *it) {
    switch (it->type) {
    case NVS_TYPE_U8:  return nvs_get_u8(h, it->key, (uint8_t *)&it->num);
    case NVS_TYPE_I8:  return nvs_get_i8(h, it->key, (int8_t *)&it->num);
    case NVS_TYPE_U16: return nvs_get_u16(h, it->key, (uint16_t *)&it->num);
    case NVS_TYPE_I16: return nvs_get_i16(h, it->key, (int16_t *)&it->num);
    case NVS_TYPE_U32: return nvs_get_u32(h, it->key, (uint32_t *)&it->num);
    case NVS_TYPE_I32: return nvs_get_i32(h, it->key, (int32_t *)&it->num);
    case NVS_TYPE_U64: return nvs_get_u64(h, it->key, &it->num);
    case NVS_TYPE_I64: return nvs_get_i64(h, it->key, (int64_t *)&it->num);
    case NVS_TYPE_STR:
    case NVS_TYPE_BLOB: {
        bool str = it->type == NVS_TYPE_STR;
        esp_err_t e = str ? nvs_get_str(h, it->key, NULL, &it->len)
                          : nvs_get_blob(h, it->key, NULL, &it->len);
        if (e != ESP_OK) return e;
        it->data = heap_caps_malloc(it->len ? it->len : 1, MALLOC_CAP_SPIRAM);
        if (!it->data) it->data = malloc(it->len ? it->len : 1);
        if (!it->data) return ESP_ERR_NO_MEM;
        return str ? nvs_get_str(h, it->key, it->data, &it->len)
                   : nvs_get_blob(h, it->key, it->data, &it->len);
    }
    default: return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t write_item(nvs_handle_t h, const item_t *it) {
    switch (it->type) {
    case NVS_TYPE_U8:  return nvs_set_u8(h, it->key, (uint8_t)it->num);
    case NVS_TYPE_I8:  return nvs_set_i8(h, it->key, (int8_t)it->num);
    case NVS_TYPE_U16: return nvs_set_u16(h, it->key, (uint16_t)it->num);
    case NVS_TYPE_I16: return nvs_set_i16(h, it->key, (int16_t)it->num);
    case NVS_TYPE_U32: return nvs_set_u32(h, it->key, (uint32_t)it->num);
    case NVS_TYPE_I32: return nvs_set_i32(h, it->key, (int32_t)it->num);
    case NVS_TYPE_U64: return nvs_set_u64(h, it->key, it->num);
    case NVS_TYPE_I64: return nvs_set_i64(h, it->key, (int64_t)it->num);
    case NVS_TYPE_STR: return nvs_set_str(h, it->key, it->data);
    case NVS_TYPE_BLOB: return nvs_set_blob(h, it->key, it->data, it->len);
    default: return ESP_ERR_NOT_SUPPORTED;
    }
}

/* Every entry of the (plaintext, initialised) partition, except the flag. */
static esp_err_t snapshot(item_t **out, size_t *n_out) {
    size_t n = 0;
    nvs_iterator_t it = NULL;
    for (esp_err_t e = nvs_entry_find(PART, NULL, NVS_TYPE_ANY, &it); e == ESP_OK;
         e = nvs_entry_next(&it)) n++;
    nvs_release_iterator(it);

    item_t *items = heap_caps_calloc(n ? n : 1, sizeof(item_t), MALLOC_CAP_SPIRAM);
    if (!items) items = calloc(n ? n : 1, sizeof(item_t));
    if (!items) return ESP_ERR_NO_MEM;

    size_t k = 0;
    esp_err_t err = ESP_OK;
    it = NULL;
    for (esp_err_t e = nvs_entry_find(PART, NULL, NVS_TYPE_ANY, &it);
         e == ESP_OK && k < n && err == ESP_OK; e = nvs_entry_next(&it)) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (strcmp(info.namespace_name, REQ_NS) == 0) continue;
        item_t *x = &items[k];
        strlcpy(x->ns, info.namespace_name, sizeof(x->ns));
        strlcpy(x->key, info.key, sizeof(x->key));
        x->type = info.type;
        nvs_handle_t h;
        err = nvs_open(x->ns, NVS_READONLY, &h);
        if (err == ESP_OK) {
            err = read_item(h, x);
            nvs_close(h);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "snapshot %s/%s (type 0x%02x): %s", x->ns, x->key, x->type,
                     esp_err_to_name(err));
        }
        k++;
    }
    nvs_release_iterator(it);
    if (err != ESP_OK) {
        free_items(items, k);
        return err;
    }
    *out = items;
    *n_out = k;
    return ESP_OK;
}

static esp_err_t restore(const item_t *items, size_t n) {
    esp_err_t first = ESP_OK;
    for (size_t i = 0; i < n; i++) {
        nvs_handle_t h;
        esp_err_t e = nvs_open(items[i].ns, NVS_READWRITE, &h);
        if (e == ESP_OK) {
            e = write_item(h, &items[i]);
            if (e == ESP_OK) e = nvs_commit(h);
            nvs_close(h);
        }
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "restore %s/%s: %s", items[i].ns, items[i].key, esp_err_to_name(e));
            if (first == ESP_OK) first = e;
        }
    }
    return first;
}

static esp_err_t init_plain(void) {
    esp_err_t err = nvs_flash_init_partition(PART);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erase, doing it now");
        nvs_flash_erase_partition(PART);
        err = nvs_flash_init_partition(PART);
    }
    return err;
}

static esp_err_t init_encrypted(nvs_sec_cfg_t *cfg) {
    esp_err_t err = nvs_flash_secure_init_partition(PART, cfg);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGE(TAG, "encrypted NVS init: %s — ERASING the partition", esp_err_to_name(err));
        nvs_flash_erase_partition(PART);
        err = nvs_flash_secure_init_partition(PART, cfg);
    }
    return err;
}

/* One boot line: which path NVS came up on and how full it is. */
static void log_stats(const char *path) {
    nvs_stats_t st = {0};
    nvs_get_stats(PART, &st);
    ESP_LOGI(TAG, "NVS %s: %u entries used, %u free, %u namespaces", path,
             (unsigned)st.used_entries, (unsigned)st.free_entries,
             (unsigned)st.namespace_count);
}

/* Partition is initialised plaintext on entry. On any failure before the
 * erase it is left plaintext with the data intact. */
static esp_err_t migrate(void) {
    item_t *items = NULL;
    size_t n = 0;
    esp_err_t err = snapshot(&items, &n);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "migration: snapshot failed (%s) — staying plaintext", esp_err_to_name(err));
        return err;
    }
    ESP_LOGW(TAG, "migration: %u entries snapshotted", (unsigned)n);

    nvs_sec_scheme_t *scheme = nvs_flash_get_default_security_scheme();
    nvs_sec_cfg_t cfg = {0};
    if (key_burned()) {
        err = nvs_flash_read_security_cfg_v2(scheme, &cfg);
    } else {
        ESP_LOGW(TAG, "migration: burning HMAC key into eFuse BLOCK_KEY%d (irreversible)",
                 CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID);
        err = nvs_flash_generate_keys_v2(scheme, &cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "migration: key setup failed (%s) — staying plaintext", esp_err_to_name(err));
        free_items(items, n);
        return err;
    }

    nvs_flash_deinit_partition(PART);
    err = nvs_flash_erase_partition(PART);
    if (err == ESP_OK) err = nvs_flash_secure_init_partition(PART, &cfg);
    memset(&cfg, 0, sizeof(cfg));
    if (err == ESP_OK) err = restore(items, n);
    free_items(items, n);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "migration: write-back failed (%s)", esp_err_to_name(err));
        return err;
    }
    ESP_LOGW(TAG, "migration: done, %u entries now encrypted", (unsigned)n);
    return ESP_OK;
}

esp_err_t nvs_boot_init(void) {
    esp_err_t err;
    if (key_burned() && !plaintext_flag_on_flash()) {
        nvs_sec_cfg_t cfg = {0};
        err = nvs_flash_read_security_cfg_v2(nvs_flash_get_default_security_scheme(), &cfg);
        if (err != ESP_OK) ESP_LOGE(TAG, "read_security_cfg: %s", esp_err_to_name(err));
        if (err == ESP_OK) err = init_encrypted(&cfg);
        if (err != ESP_OK) ESP_LOGE(TAG, "encrypted NVS init failed: %s", esp_err_to_name(err));
        log_stats("encrypted");
        memset(&cfg, 0, sizeof(cfg));
        if (err == ESP_OK) s_state = "encrypted";
        return err;
    }

    err = init_plain();
    log_stats(key_burned() ? "plaintext (resuming migration)" : "plaintext");
    if (err != ESP_OK) return err;

    bool requested = false;
    nvs_handle_t h;
    if (nvs_open(REQ_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 0;
        requested = nvs_get_u8(h, REQ_KEY, &v) == ESP_OK && v;
        nvs_close(h);
    }
    if (!requested) return ESP_OK;

    if (migrate() == ESP_OK) {
        s_state = "encrypted";
        return ESP_OK;
    }
    /* Still plaintext (or worse, after the erase: whatever came back).
     * Drop the request so a failing migration doesn't loop every boot. */
    s_state = "error";
    if (nvs_flash_init_partition(PART) == ESP_OK && nvs_open(REQ_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, REQ_KEY);
        nvs_commit(h);
        nvs_close(h);
    }
    return ESP_OK;
}

const char *nvs_boot_state(void) { return s_state; }

int nvs_boot_key_purpose(int i) {
    if (i < 0 || i > 5) return -1;
    return (int)esp_efuse_get_key_purpose((esp_efuse_block_t)(EFUSE_BLK_KEY0 + i));
}

esp_err_t nvs_boot_request_encrypt(void) {
    if (strcmp(s_state, "encrypted") == 0) return ESP_ERR_INVALID_STATE;
    nvs_handle_t h;
    esp_err_t err = nvs_open(REQ_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, REQ_KEY, 1);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
