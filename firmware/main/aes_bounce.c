// aes_bounce.c — a static bounce buffer for hardware-AES DMA (#120).
//
// mbedTLS keeps its TLS records in PSRAM (CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC).
// GCM encrypts a record with one esp_aes_crypt_ctr() call, in place. The
// output pointer sits a few bytes into the record buffer, so it is not
// cache-line aligned, and IDF's esp_aes_process_dma() then copies the work
// through a bounce buffer it heap-allocates per call: up to 1600 B of internal
// DMA RAM (esp_aes_dma_core.c, esp_aes_process_dma_ext_ram). With BLE on the
// largest internal DMA block is often below that, the allocation fails, the
// output is zeroed and the TLS write breaks ("esp-aes: Failed to allocate
// memory") — which is why /mic.wav streams synchronously with BLE on (#119).
//
// This wraps esp_aes_process_dma (-Wl,--wrap, main/CMakeLists.txt): a call
// that IDF would bounce goes through one static internal buffer instead, in
// chunks, the same way IDF chunks it. The callers hold the AES hardware lock
// (esp_aes_acquire_hardware) for the whole call, so one buffer is enough and
// needs no lock of its own. Consecutive chunks keep the counter/IV in the
// peripheral, exactly as IDF's own chunked path relies on.
//
// What still comes from the heap per call: the DMA descriptors (a few dozen
// bytes). Calls that need no bounce go straight to IDF.

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esp_memory_utils.h"
#include "sdkconfig.h"

typedef struct esp_aes_context esp_aes_context;

#define AES_BLOCK_BYTES 16
/* IDF's chunk size for the same path (AES_MAX_CHUNK_WRITE_SIZE on the S3). */
#define BOUNCE_BYTES 1600
#define DCACHE_LINE CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE

int __real_esp_aes_process_dma(esp_aes_context *ctx, const unsigned char *input,
                               unsigned char *output, size_t len, uint8_t *stream_out);

/* Internal .bss is DMA-capable on the S3; 16-byte alignment for the AES DMA. */
static uint8_t s_bounce[BOUNCE_BYTES] __attribute__((aligned(16)));

static atomic_uint s_bounced; /* calls served from s_bounce */

/* Would IDF bounce this call? Mirrors the S3 checks in esp_aes_process_dma
 * (no flash encryption on our boards): an output in PSRAM that is not
 * cache-line aligned or whose full-block length is not a multiple of the
 * line, or a buffer the DMA cannot reach at all (flash/rodata). */
static bool needs_bounce(const unsigned char *in, const unsigned char *out, size_t len) {
    size_t block_bytes = len - (len % AES_BLOCK_BYTES);
    if (block_bytes == 0) return false;
    if (!esp_ptr_dma_capable(in) && !esp_ptr_external_ram(in)) return true;
    if (!esp_ptr_dma_capable(out) && !esp_ptr_external_ram(out)) return true;
    if (esp_ptr_external_ram(out) &&
        (((uintptr_t)out & (DCACHE_LINE - 1)) || (block_bytes % DCACHE_LINE)))
        return true;
    return false;
}

int __wrap_esp_aes_process_dma(esp_aes_context *ctx, const unsigned char *input,
                               unsigned char *output, size_t len, uint8_t *stream_out) {
    if (!needs_bounce(input, output, len))
        return __real_esp_aes_process_dma(ctx, input, output, len, stream_out);

    if (atomic_fetch_add(&s_bounced, 1) == 0)
        ESP_LOGI("aes_bounce", "first AES DMA bounce served from the static buffer");
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off < BOUNCE_BYTES ? len - off : BOUNCE_BYTES;
        memcpy(s_bounce, input + off, chunk);
        int ret = __real_esp_aes_process_dma(ctx, s_bounce, s_bounce, chunk, stream_out);
        if (ret != 0) {
            memset(output, 0, len); /* same contract as IDF on failure */
            return ret;
        }
        memcpy(output + off, s_bounce, chunk);
        off += chunk;
    }
    return 0;
}
