/* test_ble_guard — #200: a BLE start that panics the board is skipped once.
 *
 * cb-ex05's BT controller asserted (emi.c 331, exchange-memory malloc) at
 * random boots; five in a row put it in crash-loop safe mode. Checks the
 * skip rule and that ble.c arms the marker before nimble_port_init and
 * clears it in on_sync. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble_guard.h"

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

int main(void) {
    CHECK(ble_guard_skip(BLE_GUARD_STARTING, true), "start in flight + panic: skip");
    CHECK(!ble_guard_skip(BLE_GUARD_STARTING, false), "start in flight + clean restart: start");
    CHECK(!ble_guard_skip(0, true), "no start in flight + panic elsewhere: start");
    CHECK(!ble_guard_skip(0xDEADBEEFu, true), "cold-boot RTC garbage: start");

    char *src = slurp(FW_MAIN_DIR "/ble.c");
    CHECK(src, "read ble.c");
    if (src) {
        const char *start = strstr(src, "void ble_start(void) {");
        CHECK(start, "ble_start found");
        if (start) {
            const char *skip = strstr(start, "ble_guard_skip(");
            const char *arm = strstr(start, "s_rtc_ble_guard = BLE_GUARD_STARTING");
            const char *init = strstr(start, "nimble_port_init()");
            CHECK(skip && arm && init && skip < arm && arm < init,
                  "ble_start must check the guard, then arm it, then nimble_port_init");
        }
        const char *sync = strstr(src, "static void on_sync(void) {");
        CHECK(sync && strstr(sync, "s_rtc_ble_guard = 0") &&
                  strstr(sync, "s_rtc_ble_guard = 0") < strstr(sync, "\n}\n"),
              "on_sync must clear the guard");
        CHECK(strstr(src, "RTC_NOINIT_ATTR uint32_t s_rtc_ble_guard"), "guard must survive the reset (RTC_NOINIT)");
        free(src);
    }
    if (fails) {
        printf("test_ble_guard: %d FAILED\n", fails);
        return 1;
    }
    printf("test_ble_guard: OK\n");
    return 0;
}
