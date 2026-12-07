/* test_ram_placement — buffers that must stay out of internal RAM (#200).
 *
 * On a rev4 board with BLE + the mic's DMA, internal RAM ends at a few KB;
 * GlitchTip's 16 × 1 KB queue + 6 KB stack in internal RAM (~22.5 KB) were
 * the difference between a working TLS handshake and an esp-aes OOM. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    b[n] = '\0';
    fclose(f);
    return b;
}

/* `call` occurs and the argument list up to its ';' names MALLOC_CAP_SPIRAM */
static int call_in_psram(const char *src, const char *call) {
    const char *p = strstr(src, call);
    if (!p) return 0;
    const char *end = strchr(p, ';');
    const char *caps = strstr(p, "MALLOC_CAP_SPIRAM");
    return caps && end && caps < end;
}

int main(void) {
    char *g = slurp(FW_MAIN_DIR "/glitchtip.c");
    CHECK(g, "read glitchtip.c");
    if (g) {
        CHECK(call_in_psram(g, "xQueueCreateWithCaps("), "glitchtip queue must be in PSRAM");
        CHECK(call_in_psram(g, "xTaskCreatePinnedToCoreWithCaps(gt_task"), "glitchtip stack must be in PSRAM");
        CHECK(!strstr(g, "xQueueCreate(GT_QUEUE_LEN"), "internal-RAM glitchtip queue is back");
        free(g);
    }
    if (fails) {
        printf("test_ram_placement: %d FAILED\n", fails);
        return 1;
    }
    printf("test_ram_placement: OK\n");
    return 0;
}
