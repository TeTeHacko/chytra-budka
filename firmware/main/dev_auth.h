/* dev_auth.h — CB-Sig: authenticate HTTP requests with the board's
 * enrollment key instead of a secret compiled into the image (#31).
 *
 * Each request carries
 *   Authorization: CB-Sig ts=<unix seconds>,sig=<base64 r||s>
 *   X-CB-Cert:     <base64 DER leaf>
 *   X-CB-CA:       <base64 DER issuing sub-CA>
 * where sig is ECDSA-P256-SHA256 (raw 64-byte r||s) over
 *   "CB-Sig-v1\n<METHOD>\n<path>\n<ts>\n".
 * The relay (relay/relay.py) and the manager's OTA auth_request
 * (server/manager/budka_manager/devauth.py) check the chain, the clock skew
 * and the signature; the leaf CN is the board's identity.
 *
 * dev_auth_init() loads the stored leaf + key once (main task, roomy stack:
 * the X.509 parse is stack-hungry) into a PSA key and cached base64 certs;
 * dev_auth_sign() then only signs, so it is cheap enough for the audio task.
 * A re-enrollment reboots the board, so the cache never goes stale. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Load the enrollment cert + key. Idempotent; false (and dev_auth_ready()
 * stays false) when the board has no clientAuth-capable cert yet. */
bool dev_auth_init(void);

/* True once dev_auth_init() succeeded. */
bool dev_auth_ready(void);

/* The three header values for one request. cert/ca point into the cache. */
typedef struct {
    char authorization[160];
    const char *cert_b64;
    const char *ca_b64;
} dev_auth_hdr_t;

/* Sign `method` + `path` (no query string) at the current wall-clock time.
 * False if not ready, the clock is not set yet (SNTP) or signing failed. */
bool dev_auth_sign(const char *method, const char *path, dev_auth_hdr_t *out);

/* Convenience for raw HTTP writers: the three headers as "Name: value\r\n"
 * lines in a malloc'd string the caller frees. NULL on failure. */
char *dev_auth_header_lines(const char *method, const char *path);

#ifdef __cplusplus
}
#endif
