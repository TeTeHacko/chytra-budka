/* photo_hold.h — how long a live stream may hold back queued photos (#201).
 *
 * #64 holds the ~100–200 KB MQTT photo publishes while /stream.mjpg or the
 * manager push is running: with BLE on they competed with the stream's TLS
 * records for internal DMA RAM and stalled it. But the hold had no end. A
 * manager viewer left open on Live kept the push running all evening, and
 * every photo of three field boards (the owner's Take-photo included) sat in
 * the queue from ~19:00 to 03:40. A photo now waits for a stream at most
 * PHOTO_STREAM_HOLD_MAX_US; after that it goes out alongside it — a stream
 * hiccup beats a photo that never arrives. Header-only so the rule is
 * native-tested. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PHOTO_STREAM_HOLD_MAX_US (10LL * 1000 * 1000)

/* True while the drain should keep holding: a stream is open and the oldest
 * queued photo (captured at oldest_ts_us, esp_timer clock) is younger than
 * the cap. oldest_ts_us < 0 = nothing queued. */
static inline bool photo_stream_hold(bool stream_active, int64_t now_us, int64_t oldest_ts_us) {
    if (!stream_active || oldest_ts_us < 0) return false;
    return now_us - oldest_ts_us < PHOTO_STREAM_HOLD_MAX_US;
}

#ifdef __cplusplus
}
#endif
