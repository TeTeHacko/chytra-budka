/* ota_diag.h — why the last OTA check ended the way it did (#185).
 *
 * state/ota stays the short status string HA and the tools match on
 * ("error", "up-to-date", …). Next to it the board publishes retained
 * <id>/diag/ota with the detail a remote diagnosis needs: which step, the
 * esp_err, the TLS error (mbedtls code), the HTTP status and the internal RAM
 * at that moment. a desk board sat on a bare "error" for a day; the real cause
 * was a TLS handshake that no longer fit in fragmented internal RAM.
 *
 * Pure (no IDF): firmware/tests/native checks the JSON. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *status;   /* the state/ota value this outcome published */
    const char *step;     /* "begin" | "download" | "timeout" | "finish" | "" (no failure) */
    const char *err;      /* esp_err_to_name(), or NULL */
    int         tls;      /* last mbedtls error (negative), 0 = none */
    int         http;     /* HTTP status, 0 = none received */
    uint32_t    int_free;     /* heap_caps_get_free_size(MALLOC_CAP_INTERNAL) */
    uint32_t    int_largest;  /* largest internal block */
    uint32_t    uptime_s;
    const char *version;  /* the offered image's version, NULL/"" when unknown */
    const char *url;      /* the ota_url this check used (no secrets in it) */
    int         reboot;   /* 1 = the board reboots to retry (ota_should_reboot_for_ram) */
} ota_diag_t;

/* Build the diag/ota JSON. Returns the length, or -1 when it doesn't fit.
 * Strings are emitted as given; callers pass esp_err names / versions, which
 * hold no character needing JSON escaping (a '"' or '\\' is dropped). */
int ota_diag_json(char *out, size_t cap, const ota_diag_t *d);

/* Self-repair (#185): after hours of uptime with BLE on, internal RAM is
 * too fragmented for a second TLS session and every OTA check fails in the
 * handshake — while the check right after a reboot works. So when begin
 * fails with a TLS handshake/alloc error, the largest internal block is
 * small and the board has been up long enough that this can't loop faster
 * than once per OTA_RAM_REBOOT_MIN_UP_S, reboot once and let the check
 * after boot do the update. Never for DNS / connect / HTTP errors: those
 * aren't fixed by a reboot. */
#define OTA_RAM_REBOOT_LARGEST  8192u
#define OTA_RAM_REBOOT_MIN_UP_S (6u * 3600u)
#define OTA_TLS_HANDSHAKE_FAIL  (-0x6E00)   /* MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE */
#define OTA_TLS_ALLOC_FAIL      (-141)      /* PSA_ERROR_INSUFFICIENT_MEMORY = MBEDTLS_ERR_SSL_ALLOC_FAILED */

int ota_should_reboot_for_ram(const ota_diag_t *d);

#ifdef __cplusplus
}
#endif
