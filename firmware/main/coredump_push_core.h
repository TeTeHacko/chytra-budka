/* coredump_push_core.h — the upload loop of the coredump push (#214), pure.
 * Host-tested in tests/native/test_coredump_push.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CDP_CHUNK 1024

typedef enum { CDP_SENT_ALL = 0, CDP_IO, CDP_TIMEOUT } cdp_result_t;

/* Send buf[0..len) in CDP_CHUNK pieces through send(ctx, p, n) (true = ok),
 * checking now_us() against deadline_us before every chunk. *sent = bytes
 * accepted. One pass, no retry: a weak link costs at most the deadline. */
static inline cdp_result_t cdp_send_all(bool (*send)(void *, const uint8_t *, size_t), void *ctx,
                                        const uint8_t *buf, size_t len, int64_t (*now_us)(void),
                                        int64_t deadline_us, size_t *sent) {
    *sent = 0;
    while (*sent < len) {
        if (now_us() > deadline_us) return CDP_TIMEOUT;
        size_t n = len - *sent < CDP_CHUNK ? len - *sent : CDP_CHUNK;
        if (!send(ctx, buf + *sent, n)) return CDP_IO;
        *sent += n;
    }
    return CDP_SENT_ALL;
}

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The request head for POST <path> with a Content-Length body (the manager
 * takes no chunked upload, #214). auth = "Name: value\r\n" lines (CB-Sig).
 * Returns the length, or -1 if it doesn't fit. */
static inline int cdp_head(char *out, size_t cap, const char *host, const char *path,
                           const char *auth, const char *sha, const char *crc, size_t len) {
    int n = snprintf(out, cap,
                     "POST %s HTTP/1.1\r\nHost: %s\r\n%s"
                     "X-Coredump-Sha: %s\r\n%s%s%s"
                     "Content-Type: application/octet-stream\r\n"
                     "Content-Length: %u\r\nConnection: close\r\n\r\n",
                     path, host, auth ? auth : "", sha, crc && crc[0] ? "X-Coredump-Crc: " : "",
                     crc && crc[0] ? crc : "", crc && crc[0] ? "\r\n" : "", (unsigned)len);
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

/* Room for cdp_head() with these auth lines. CB-Sig carries the device cert
 * and the CA in base64 (several KB), so the head is sized from them — a fixed
 * 640 B buffer failed every signed send on the bench (#214). */
static inline size_t cdp_head_cap(const char *auth) { return (auth ? strlen(auth) : 0) + 512; }

/* "HTTP/1.1 202 Accepted\r\n…" → 202; 0 = no complete status line yet. */
static inline int cdp_status(const char *resp) {
    if (strncmp(resp, "HTTP/1.", 7) != 0 || !strstr(resp, "\r\n")) return 0;
    const char *sp = strchr(resp, ' ');
    int code = sp ? atoi(sp + 1) : 0;
    return (code >= 100 && code <= 599) ? code : 0;
}
