/* stream_push.h — live video to the manager over WAN (#67).
 *
 * The manager asks with cmd/stream {"on":true,"ttl":N} while someone watches
 * (renewed every N/2 s) and {"on":false} when nobody does. The board then
 * POSTs MJPEG — the same framing as its own /stream.mjpg — to
 *   <stream_url>/<device id>      (stream_url "" → <enroll_url origin>/ingest)
 * signed with CB-Sig, until the TTL lapses: a manager that vanished costs at
 * most one TTL of upload. Shares the camera's stream profile with the local
 * /stream.mjpg, so only one of the two runs at a time.
 *
 * Status (no secrets) on <id>/state/stream:
 *   {"status":"pushing"|"stopped"|"busy"|"no-url"|"no-cert"|"error", …} */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* cmd/stream payload (MQTT task). Never blocks: starts/extends/stops the
 * push task. */
void stream_push_command(const char *json);

/* True while the push task owns the camera stream profile. */
bool stream_push_active(void);

/* The manager's ingest endpoint for another upload (coredump push, #214):
 * same origin as the stream (stream_url, else <enroll origin>/ingest), path
 * <base>/<leaf>. Reads NVS: call it on an internal-RAM stack, never on a
 * PSRAM-stack task (#117). */
typedef struct {
    bool     tls;
    char     host[96];
    uint16_t port;
    char     path[128];
} ingest_target_t;
bool ingest_resolve(ingest_target_t *t, const char *leaf);

#ifdef __cplusplus
}
#endif
