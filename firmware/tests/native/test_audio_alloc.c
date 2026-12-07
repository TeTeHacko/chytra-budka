/* test_audio_alloc — #193: the mic's I²S channel must survive BLE-on RAM.
 *
 * cb-ex05 (rev4, BLE on) logged `i2s_alloc_dma_desc: allocate DMA buffer
 * failed` at boot, after BLE had started, and the mic stayed dead for the whole
 * uptime. Two guards, both checked here:
 *   1. the retry rule (audio_alloc.h) — a failed allocation is retried every
 *      AUDIO_ALLOC_RETRY_MS while audio is wanted, and only then;
 *   2. the boot order in main.cpp — audio_reserve() runs before ble_start(),
 *      and audio_end does not delete the channel (audio.cpp). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_alloc.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_retry_rule(void) {
    const uint32_t R = AUDIO_ALLOC_RETRY_MS;
    /* the trigger: wanted, not live, failed, interval passed */
    CHECK(audio_alloc_retry_due(true, false, true, 1000 + R, 1000), "due after the interval");
    CHECK(!audio_alloc_retry_due(true, false, true, 1000 + R - 1, 1000), "not before the interval");
    /* each condition missing on its own */
    CHECK(!audio_alloc_retry_due(false, false, true, 1000 + R, 1000), "audio not wanted");
    CHECK(!audio_alloc_retry_due(true, true, true, 1000 + R, 1000), "already live");
    CHECK(!audio_alloc_retry_due(true, false, false, 1000 + R, 1000), "nothing failed");
    /* the 32-bit ms clock wraps after ~49.7 days of uptime */
    CHECK(audio_alloc_retry_due(true, false, true, R - 10u, 0xFFFFFFF0u), "due across the wrap");
    CHECK(!audio_alloc_retry_due(true, false, true, 5u, 0xFFFFFFF0u), "not yet across the wrap");
    CHECK(R >= 10000u && R <= 60000u, "retry interval %u ms out of 10..60 s", (unsigned)R);
}

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) b[n] = '\0';
    fclose(f);
    return b;
}

static void test_boot_order(void) {
    char *m = slurp(FW_MAIN_DIR "/main.cpp");
    CHECK(m != NULL, "cannot read main.cpp");
    if (!m) return;
    const char *res = strstr(m, "audio_reserve()");
    const char *ble = strstr(m, "ble_start();");
    CHECK(res != NULL, "main.cpp no longer calls audio_reserve()");
    CHECK(ble != NULL, "main.cpp no longer calls ble_start()");
    if (res && ble) CHECK(res < ble, "audio_reserve() must run before ble_start()");
    free(m);

    char *a = slurp(FW_MAIN_DIR "/audio.cpp");
    CHECK(a != NULL, "cannot read audio.cpp");
    if (!a) return;
    /* audio_end_impl must keep the channel: its body has no i2s_del_channel. */
    const char *end = strstr(a, "void audio_end_impl(void) {");
    CHECK(end != NULL, "audio_end_impl not found");
    if (end) {
        const char *close = strstr(end, "\n}\n");
        const char *del = strstr(end, "i2s_del_channel");
        CHECK(close != NULL, "audio_end_impl has no end");
        if (close) CHECK(!del || del > close, "audio_end_impl deletes the channel again");
    }
    free(a);
}

int main(void) {
    test_retry_rule();
    test_boot_order();
    if (fails) {
        printf("test_audio_alloc: %d FAILED\n", fails);
        return 1;
    }
    printf("test_audio_alloc: all passed\n");
    return 0;
}
