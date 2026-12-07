#include "web_token.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "psa/crypto.h"

#define SHA256_LEN   32
#define SHA256_BLOCK 64

/* SHA-256 over a‖b via the public PSA API (the legacy mbedtls_sha256_* is
 * private in mbedtls 4.x hosts). psa_crypto_init() is idempotent. */
static bool sha256_2(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen,
                     uint8_t out[SHA256_LEN]) {
    if (psa_crypto_init() != PSA_SUCCESS) return false;
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    size_t olen = 0;
    bool ok = psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS &&
              (alen == 0 || psa_hash_update(&op, a, alen) == PSA_SUCCESS) &&
              (blen == 0 || psa_hash_update(&op, b, blen) == PSA_SUCCESS) &&
              psa_hash_finish(&op, out, SHA256_LEN, &olen) == PSA_SUCCESS &&
              olen == SHA256_LEN;
    if (!ok) psa_hash_abort(&op);
    return ok;
}

/* RFC 2104 HMAC over SHA-256. */
static bool hmac_sha256(const char *key, const char *msg, uint8_t out[SHA256_LEN]) {
    uint8_t k[SHA256_BLOCK] = {0};
    size_t klen = strlen(key);
    if (klen > SHA256_BLOCK) {
        if (!sha256_2((const uint8_t *)key, klen, NULL, 0, k)) return false;
    } else {
        memcpy(k, key, klen);
    }
    uint8_t ipad[SHA256_BLOCK], opad[SHA256_BLOCK];
    for (int i = 0; i < SHA256_BLOCK; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    uint8_t inner[SHA256_LEN];
    return sha256_2(ipad, sizeof(ipad), (const uint8_t *)msg, strlen(msg), inner) &&
           sha256_2(opad, sizeof(opad), inner, sizeof(inner), out);
}

static bool mac_hex(const char *device_id, const char *key, int64_t exp,
                    char hex[2 * SHA256_LEN + 1]) {
    char msg[128];
    int n = snprintf(msg, sizeof(msg), "cbweb1|%s|%" PRId64, device_id, exp);
    if (n <= 0 || (size_t)n >= sizeof(msg)) return false;
    uint8_t mac[SHA256_LEN];
    if (!hmac_sha256(key, msg, mac)) return false;
    for (int i = 0; i < SHA256_LEN; i++) snprintf(hex + 2 * i, 3, "%02x", mac[i]);
    return true;
}

bool web_token_make(const char *device_id, const char *key, int64_t exp,
                    char *out, size_t out_cap) {
    char hex[2 * SHA256_LEN + 1];
    if (!device_id || !key || !out || !mac_hex(device_id, key, exp, hex)) return false;
    int n = snprintf(out, out_cap, "%" PRId64 ".%s", exp, hex);
    return n > 0 && (size_t)n < out_cap;
}

bool web_token_verify(const char *token, const char *device_id, const char *key,
                      int64_t now, int64_t *exp_out) {
    if (!token || !device_id || !key || !key[0]) return false;
    if (strlen(token) >= WEB_TOKEN_MAX_LEN) return false;
    const char *dot = strchr(token, '.');
    if (!dot || dot == token || dot - token > 12) return false;
    for (const char *p = token; p < dot; p++)
        if (*p < '0' || *p > '9') return false;
    int64_t exp = strtoll(token, NULL, 10);
    if (exp <= now || exp - now > WEB_TOKEN_MAX_TTL_S) return false;

    const char *got = dot + 1;
    if (strlen(got) != 2 * SHA256_LEN) return false;
    char want[2 * SHA256_LEN + 1];
    if (!mac_hex(device_id, key, exp, want)) return false;
    /* Constant-time compare (lower-case hex both sides). */
    uint8_t diff = 0;
    for (int i = 0; i < 2 * SHA256_LEN; i++) diff |= (uint8_t)(got[i] ^ want[i]);
    if (diff) return false;
    if (exp_out) *exp_out = exp;
    return true;
}
