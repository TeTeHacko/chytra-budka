/* test_ir_level — #186: the ir_level knob (%) → IR LEDC duty.
 *
 * Default 100 % must stay the old fixed full power (255), the clamp keeps the
 * knob from ever switching IR off, and the schema in app_config.c must agree
 * with ir_level.h (range + default). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ir_level.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_duty(void) {
    CHECK(ir_level_duty(IR_LEVEL_DEF) == 255, "default %u != 255", ir_level_duty(IR_LEVEL_DEF));
    CHECK(ir_level_duty(100) == 255, "100 %% → %u", ir_level_duty(100));
    CHECK(ir_level_duty(50) == 128, "50 %% → %u", ir_level_duty(50));
    CHECK(ir_level_duty(1) == 3, "1 %% → %u", ir_level_duty(1));
    /* clamp: never 0 (off is ir_led_enabled's job), never above full */
    CHECK(ir_level_duty(0) == 3, "0 %% → %u", ir_level_duty(0));
    CHECK(ir_level_duty(-40) == 3, "-40 %% → %u", ir_level_duty(-40));
    CHECK(ir_level_duty(101) == 255, "101 %% → %u", ir_level_duty(101));
    CHECK(ir_level_duty(100000) == 255, "100000 %% → %u", ir_level_duty(100000));
    CHECK(ir_level_clamp(40) == 40, "clamp(40) = %d", ir_level_clamp(40));
    /* monotonic over the whole range */
    for (int p = IR_LEVEL_MIN + 1; p <= IR_LEVEL_MAX; p++)
        CHECK(ir_level_duty(p) >= ir_level_duty(p - 1), "not monotonic at %d", p);
}

/* The knob's schema row: { "ir_level", T_INT, <min>, <max>, ... .def = { .i = <def> } } */
static void test_schema_matches_header(void) {
    FILE *f = fopen(FW_MAIN_DIR "/app_config.c", "r");
    CHECK(f, "cannot open app_config.c");
    if (!f) return;
    static char src[1 << 20];
    size_t n = fread(src, 1, sizeof(src) - 1, f);
    fclose(f);
    src[n] = '\0';
    const char *row = strstr(src, "{ \"ir_level\", T_INT,");
    CHECK(row, "no ir_level T_INT row in app_config.c");
    if (!row) return;
    int mn = -1, mx = -1, def = -1;
    CHECK(sscanf(row, "{ \"ir_level\", T_INT, %d, %d,", &mn, &mx) == 2, "row not parseable");
    const char *d = strstr(row, ".def = { .i = ");
    CHECK(d && sscanf(d, ".def = { .i = %d", &def) == 1, "no default in the row");
    CHECK(mn == IR_LEVEL_MIN && mx == IR_LEVEL_MAX, "schema range %d..%d != header", mn, mx);
    CHECK(def == IR_LEVEL_DEF, "schema default %d != IR_LEVEL_DEF", def);
}

int main(void) {
    test_duty();
    test_schema_matches_header();
    printf("test_ir_level: %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
