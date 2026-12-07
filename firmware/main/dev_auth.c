/* dev_auth.c — see dev_auth.h. */

#include "dev_auth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "mbedtls/base64.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#include "tls_store.h"

static const char *TAG = "dev_auth";

/* Anything before this is an unset clock (SNTP not done yet): a signature
 * with it would be rejected as skewed anyway. 2026-01-01. */
#define CLOCK_SANE_UNIX 1767225600

static bool s_ready;
static psa_key_id_t s_key;
static char *s_cert_b64;
static char *s_ca_b64;

static char *b64(const unsigned char *der, size_t len) {
    size_t olen = 0;
    mbedtls_base64_encode(NULL, 0, &olen, der, len);
    char *out = malloc(olen);
    if (!out) return NULL;
    if (mbedtls_base64_encode((unsigned char *)out, olen, &olen, der, len) != 0) {
        free(out);
        return NULL;
    }
    return out; /* olen includes the NUL */
}

static bool import_key(const tls_store_blob_t *blob) {
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    bool ok = false;
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    if (mbedtls_pk_parse_key(&pk, blob->key_der, blob->key_len, NULL, 0) != 0) {
        ESP_LOGE(TAG, "stored key does not parse");
        goto out;
    }
    if (mbedtls_pk_get_psa_attributes(&pk, PSA_KEY_USAGE_SIGN_MESSAGE, &attr) != 0) {
        ESP_LOGE(TAG, "stored key has no PSA signing form");
        goto out;
    }
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    if (mbedtls_pk_import_into_psa(&pk, &attr, &s_key) != 0) {
        ESP_LOGE(TAG, "PSA import failed");
        goto out;
    }
    ok = true;
out:
    psa_reset_key_attributes(&attr);
    mbedtls_pk_free(&pk);
    return ok;
}

bool dev_auth_init(void) {
    if (s_ready) return true;
    if (!tls_store_has_cert() || !tls_store_cert_has_client_auth()) {
        ESP_LOGW(TAG, "no clientAuth enrollment cert — CB-Sig off until enrolled");
        return false;
    }
    if (psa_crypto_init() != PSA_SUCCESS) return false;

    tls_store_blob_t *blob = calloc(1, sizeof(*blob));
    if (!blob) return false;
    bool ok = false;
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    if (tls_store_load(blob) != ESP_OK ||
        mbedtls_x509_crt_parse(&crt, blob->cert_pem, blob->cert_len) != 0 || !crt.next) {
        ESP_LOGE(TAG, "stored cert bundle unreadable (need leaf + sub-CA)");
        goto out;
    }
    s_cert_b64 = b64(crt.raw.p, crt.raw.len);
    s_ca_b64 = b64(crt.next->raw.p, crt.next->raw.len);
    if (!s_cert_b64 || !s_ca_b64 || !import_key(blob)) goto out;
    ok = true;
    s_ready = true;
    ESP_LOGI(TAG, "CB-Sig ready (leaf %u B, sub-CA %u B)", (unsigned)crt.raw.len,
             (unsigned)crt.next->raw.len);
out:
    if (!ok) {
        free(s_cert_b64);
        free(s_ca_b64);
        s_cert_b64 = s_ca_b64 = NULL;
    }
    mbedtls_x509_crt_free(&crt);
    memset(blob, 0, sizeof(*blob)); /* private key bytes */
    free(blob);
    return ok;
}

bool dev_auth_ready(void) { return s_ready; }

bool dev_auth_sign(const char *method, const char *path, dev_auth_hdr_t *out) {
    if (!s_ready || !method || !path || !out) return false;
    time_t now = time(NULL);
    if (now < CLOCK_SANE_UNIX) return false;

    char msg[192];
    int n = snprintf(msg, sizeof(msg), "CB-Sig-v1\n%s\n%s\n%lld\n", method, path,
                     (long long)now);
    if (n <= 0 || (size_t)n >= sizeof(msg)) return false;

    uint8_t sig[PSA_ECDSA_SIGNATURE_SIZE(256)];
    size_t sig_len = 0;
    psa_status_t st = psa_sign_message(s_key, PSA_ALG_ECDSA(PSA_ALG_SHA_256),
                                       (const uint8_t *)msg, (size_t)n, sig, sizeof(sig),
                                       &sig_len);
    if (st != PSA_SUCCESS) {
        ESP_LOGW(TAG, "sign failed: %d", (int)st);
        return false;
    }
    char sig_b64[96];
    size_t olen = 0;
    if (mbedtls_base64_encode((unsigned char *)sig_b64, sizeof(sig_b64), &olen, sig,
                              sig_len) != 0)
        return false;
    n = snprintf(out->authorization, sizeof(out->authorization), "CB-Sig ts=%lld,sig=%s",
                 (long long)now, sig_b64);
    if (n <= 0 || (size_t)n >= sizeof(out->authorization)) return false;
    out->cert_b64 = s_cert_b64;
    out->ca_b64 = s_ca_b64;
    return true;
}

char *dev_auth_header_lines(const char *method, const char *path) {
    dev_auth_hdr_t h;
    if (!dev_auth_sign(method, path, &h)) return NULL;
    size_t len = strlen(h.authorization) + strlen(h.cert_b64) + strlen(h.ca_b64) + 64;
    char *s = malloc(len);
    if (!s) return NULL;
    snprintf(s, len, "Authorization: %s\r\nX-CB-Cert: %s\r\nX-CB-CA: %s\r\n", h.authorization,
             h.cert_b64, h.ca_b64);
    return s;
}
