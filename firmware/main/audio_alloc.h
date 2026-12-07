/* audio_alloc.h — when the mic's I²S channel gets (re)allocated (#193).
 *
 * The PDM RX channel needs ~8 KB of internal DMA RAM. With BLE on, a rev4
 * board had none left by the time the mode FSM first called audio_begin():
 * i2s_alloc_dma_desc failed once at boot and the mic stayed dead for the whole
 * uptime. So the channel is allocated once, early (audio_reserve(), before
 * ble_start()), kept across audio_end() (disable, not delete — the active-hours
 * window closes daily), and if an allocation does fail the audio task retries
 * it on its own while audio is wanted. Header-only so the retry rule is
 * native-tested. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Retry a failed allocation this often while audio is wanted. Long enough not
 * to churn the heap, short enough that a board recovers within a minute. */
#define AUDIO_ALLOC_RETRY_MS 30000u

/* True when the audio task should try audio_begin again: audio is wanted, the
 * channel isn't live, the last attempt failed, and AUDIO_ALLOC_RETRY_MS have
 * passed since (wrap-safe on the 32-bit ms clock). */
static inline bool audio_alloc_retry_due(bool want, bool live, bool last_failed,
                                         uint32_t now_ms, uint32_t fail_ms) {
    if (!want || live || !last_failed) return false;
    return (uint32_t)(now_ms - fail_ms) >= AUDIO_ALLOC_RETRY_MS;
}

#ifdef __cplusplus
}
#endif
