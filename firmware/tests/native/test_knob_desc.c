/* test_knob_desc.c — #187: every config knob has a cs + en description that
 * fits meta/cfg/<key> and needs no JSON escaping. */
#include <stdio.h>
#include <string.h>

#include "knob_desc.h"

static int g_checks = 0, g_fail = 0;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_fail++;                                                          \
            fprintf(stderr, "  FAIL %s:%d: %s — ", __FILE__, __LINE__, #cond); \
            fprintf(stderr, __VA_ARGS__);                                      \
            fputc('\n', stderr);                                               \
        }                                                                      \
    } while (0)

/* Literal SCHEMA keys, scraped from app_config.c by the Makefile. */
static const char *const LITERAL[] = {
#include "knob_keys.h"
};

/* The macro-generated families, one instance per member. */
static const char *const FAMILY[] = {
    "soil1_dry", "soil4_wet", "soil2_5v", "pump1_on", "pump4_off", "pwr1_mode", "pwr8_mode",
    "xp1_type", "xp4_addr", "xp2_irq", "pin_d0", "pin_d10", "pin_x10", "pin_x47",
    "pin_d3_inv", "pin_x21_pwr",
};

static void check_text(const char *key, const char *t, const char *lang) {
    CHECK(t && t[0], "%s: empty %s", key, lang);
    if (!t) return;
    size_t n = strlen(t);
    CHECK(n <= KNOB_DESC_MAX, "%s: %s is %zu B > %d", key, lang, n, KNOB_DESC_MAX);
    for (const unsigned char *c = (const unsigned char *)t; *c; c++) {
        CHECK(*c != '"' && *c != '\\' && *c >= 0x20 && *c != '<' && *c != '>' && *c != '&', "%s: %s has a char needing JSON or HTML escape", key,
              lang);
    }
}

int main(void) {
    printf("test_knob_desc:\n");

    /* Pattern semantics. */
    CHECK(knob_desc_match("soil#_dry", "soil1_dry"), "digit wildcard");
    CHECK(knob_desc_match("pwr#_mode", "pwr8_mode"), "digit wildcard 2");
    CHECK(!knob_desc_match("soil#_dry", "soil_dry"), "# needs a digit");
    CHECK(!knob_desc_match("soil#_dry", "soilx_dry"), "# digits only");
    CHECK(knob_desc_match("pin_*", "pin_d10") && knob_desc_match("pin_*", "pin_x47"), "* slot");
    CHECK(!knob_desc_match("pin_*", "pin_d3_inv"), "* stops at _");
    CHECK(knob_desc_match("pin_*_inv", "pin_d3_inv"), "*_inv");
    CHECK(!knob_desc_match("soil_poll_s", "soil_poll_s2"), "exact needs the end");
    /* The family patterns must not swallow the shared knobs next to them. */
    const knob_desc_t *d = knob_desc_for("soil_poll_s");
    CHECK(d && strcmp(d->pat, "soil_poll_s") == 0, "soil_poll_s is its own");
    d = knob_desc_for("pump_max_s");
    CHECK(d && strcmp(d->pat, "pump_max_s") == 0, "pump_max_s is its own");
    d = knob_desc_for("pin_d3_pwr");
    CHECK(d && strcmp(d->pat, "pin_*_pwr") == 0, "pin _pwr resolves to its family");
    CHECK(knob_desc_for("no_such_knob") == NULL, "unknown → NULL");

    /* Coverage: every knob has a text. */
    size_t nl = sizeof(LITERAL) / sizeof(LITERAL[0]);
    CHECK(nl > 60, "scraped only %zu keys — the Makefile grep broke?", nl);
    for (size_t i = 0; i < nl; i++)
        CHECK(knob_desc_for(LITERAL[i]) != NULL, "no description for %s", LITERAL[i]);
    for (size_t i = 0; i < sizeof(FAMILY) / sizeof(FAMILY[0]); i++)
        CHECK(knob_desc_for(FAMILY[i]) != NULL, "no description for %s", FAMILY[i]);

    /* Every text fits and needs no escaping; every entry is reachable (an
     * entry shadowed by an earlier pattern is dead text). */
    for (size_t i = 0; i < knob_desc_count(); i++) {
        const knob_desc_t *e = knob_desc_at(i);
        check_text(e->pat, e->cs, "cs");
        check_text(e->pat, e->en, "en");
        for (size_t j = 0; j < i; j++)
            CHECK(strchr(e->pat, '#') || strchr(e->pat, '*') ||
                      !knob_desc_match(knob_desc_at(j)->pat, e->pat),
                  "%s is shadowed by %s", e->pat, knob_desc_at(j)->pat);
    }

    /* The meta body: two labels (≤ 160 each, app_config.c's cs/en buffers),
     * both texts, and room for the schema fields + the longest option list. */
    CHECK(2 * 160 + 2 * KNOB_DESC_MAX + 512 <= KNOB_META_BODY_CAP, "meta body cap too small");

    if (g_fail) {
        printf("test_knob_desc: FAIL (%d of %d)\n", g_fail, g_checks);
        return 1;
    }
    printf("  ok: %d checks (%zu literal keys)\n", g_checks, nl);
    printf("test_knob_desc: PASS\n");
    return 0;
}
