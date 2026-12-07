/* Short-lived login tokens for the web UI, minted by the manager.
 *
 * The manager knows each board's web-admin password (it set it, random per
 * board, via cmd/auth) and hands the operator links like
 * https://cb-xxxxxx.lan/stream.mjpg?t=<token>. The board checks the token
 * with the same password, then keeps the operator logged in with a cookie —
 * no Basic-auth prompt, and the password never reaches the browser.
 *
 *   token = <exp>.<hex HMAC-SHA256(key = password, "cbweb1|<device_id>|<exp>")>
 *
 * exp is a unix timestamp. A token is valid while now < exp and is never
 * accepted for longer than WEB_TOKEN_MAX_TTL_S ahead (a stale or forged
 * far-future exp is refused). Pure logic — host-unit-tested. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WEB_TOKEN_MAX_TTL_S (7 * 24 * 3600)
/* "<10-digit exp>.<64 hex>" + NUL, with slack. */
#define WEB_TOKEN_MAX_LEN 96

/* Returns true when `token` is a valid, unexpired token for this device and
 * key at time `now`; *exp_out (optional) gets its expiry. `now` must be real
 * wall-clock time — callers refuse tokens before SNTP has synced. */
bool web_token_verify(const char *token, const char *device_id, const char *key,
                      int64_t now, int64_t *exp_out);

/* Mint a token (tests, and parity with the manager). out needs
 * WEB_TOKEN_MAX_LEN bytes. Returns false on overflow. */
bool web_token_make(const char *device_id, const char *key, int64_t exp,
                    char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif
