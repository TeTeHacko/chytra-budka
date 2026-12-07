/* pinmap: slots, parse/format, set-time validation, map resolution and the
 * v1 migration (PINMAP_V2.md §3–§5, §8; the §10 checklist items that need no
 * hardware). */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "pinmap.h"

static int n_checks;
#define CHECK(c) do { assert(c); n_checks++; } while (0)

static pm_fn_t fn(const char *s) {
    pm_fn_t f;
    assert(pm_parse_fn(s, &f));
    return f;
}

static void test_slots(void) {
    const char *names[] = {"d0", "d7", "d10", "x10", "x17", "x47"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        int s = pm_slot_from_name(names[i]);
        char back[PM_SLOT_NAME_MAX];
        CHECK(s >= 0);
        pm_slot_name(s, back);
        CHECK(strcmp(back, names[i]) == 0);
    }
    const char *bad[] = {"d", "d11", "d01", "x00", "x18", "x50", "x1", "y1", ""};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(pm_slot_from_name(bad[i]) == -1);
    CHECK(pm_slot_gpio(pm_slot_from_name("d6")) == 43);
    CHECK(pm_slot_gpio(pm_slot_from_name("d10")) == 9);
    CHECK(pm_slot_xp(pm_slot_from_name("x27")) == 2 && pm_slot_xp_pin(pm_slot_from_name("x27")) == 7);
    /* traits: d6/d7 no RTC/ADC; d8..d10 ADC + RTC + SD; expander = in only */
    unsigned t6 = pm_slot_traits(6), t9 = pm_slot_traits(9), tx = pm_slot_traits(PM_NATIVE_SLOTS);
    CHECK(!(t6 & PM_T_WAKE) && !(t6 & PM_T_ADC) && (t6 & PM_T_PWM));
    CHECK((t9 & PM_T_ADC) && (t9 & PM_T_WAKE) && (t9 & PM_T_SD));
    CHECK(tx == PM_T_IN);
}

static void test_parse(void) {
    char out[PM_FN_MAX];
    pm_format_fn(fn("soil"), out);   CHECK(strcmp(out, "soil.1") == 0);   /* canonical */
    pm_format_fn(fn("pump.3"), out); CHECK(strcmp(out, "pump.3") == 0);
    pm_format_fn(fn("ir_led"), out); CHECK(strcmp(out, "ir_led") == 0);
    pm_format_fn(fn("none"), out);   CHECK(strcmp(out, "none") == 0);
    pm_format_fn(fn("power.8"), out); CHECK(strcmp(out, "power.8") == 0);
    pm_fn_t f;
    CHECK(!pm_parse_fn("ir_led.2", &f));   /* channel on a non-repeatable kind */
    CHECK(!pm_parse_fn("pump.5", &f));     /* over the pump cap (4) */
    CHECK(!pm_parse_fn("power.9", &f));
    CHECK(!pm_parse_fn("pump.0", &f));
    CHECK(!pm_parse_fn("pump.01", &f));
    CHECK(!pm_parse_fn("pump.", &f));
    CHECK(!pm_parse_fn("pumpx", &f));
    CHECK(!pm_parse_fn("oled_pwr", &f));   /* v1 kind, gone in v2 */
}

static pm_ctx_t garden_like(void) {
    pm_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.sd_enabled = true;
    c.xp_type[1] = XP_TCA9534;
    c.xp_addr[1] = 0x20;
    return c;
}

static void test_set_rules(void) {
    pm_ctx_t c = garden_like();
    int d6 = 6, d8 = 8, x10 = pm_slot_from_name("x10"), x20 = pm_slot_from_name("x20");
    /* RTC guard still refuses a wake source on a native non-RTC pad */
    CHECK(pm_check_set(&c, d6, fn("pir")).verdict == PM_REFUSE);
    CHECK(pm_check_set(&c, d6, fn("button")).verdict == PM_REFUSE);
    /* ... but on an expander it only warns (works awake, won't wake) */
    pm_check_t r = pm_check_set(&c, x10, fn("reed"));
    CHECK(r.verdict == PM_OK && (r.warn & PM_W_WAKE_ON_XP) && (r.warn & PM_W_POLLED) &&
          (r.warn & PM_W_NEEDS_PULLUP));
    c.xp_irq[1] = true;
    CHECK(!(pm_check_set(&c, x10, fn("reed")).warn & PM_W_POLLED));
    /* ADC kind without ADC, native-only kinds on an expander */
    CHECK(pm_check_set(&c, d6, fn("soil")).verdict == PM_REFUSE);
    CHECK(pm_check_set(&c, x10, fn("soil")).verdict == PM_REFUSE);
    CHECK(pm_check_set(&c, x10, fn("i2c0_sda")).verdict == PM_REFUSE);
    CHECK(pm_check_set(&c, x10, fn("ir_led")).verdict == PM_REFUSE);
    CHECK(pm_check_set(&c, x10, fn("irq")).verdict == PM_REFUSE);
    /* level without ADC: digital, warned */
    CHECK(pm_check_set(&c, x10, fn("level")).warn & PM_W_LEVEL_DIGITAL);
    CHECK(pm_check_set(&c, d6, fn("level")).warn & PM_W_LEVEL_DIGITAL);
    /* microSD pins while sd_enabled; free without it */
    CHECK(pm_check_set(&c, d8, fn("pump")).verdict == PM_REFUSE);
    c.sd_enabled = false;
    CHECK(pm_check_set(&c, d8, fn("pump")).verdict == PM_OK);
    /* an unconfigured expander's slot */
    CHECK(pm_check_set(&c, x20, fn("pump")).verdict == PM_REFUSE);
    /* pump/power on d6/d7: boot glitch warning */
    CHECK(pm_check_set(&c, d6, fn("pump")).warn & PM_W_BOOT_GLITCH);
    /* released state: a TCA slot the board declares released = on (rev4 P7) */
    int x17 = pm_slot_from_name("x17");
    c.released_on[x17] = true;
    CHECK(pm_check_set(&c, x17, fn("pump")).verdict == PM_REFUSE);
    pm_check_t pw = pm_check_set(&c, x17, fn("power"));
    CHECK(pw.verdict == PM_OK && (pw.warn & PM_W_RELEASED_ON));
}

static void test_pcf_pump(void) {
    /* §10: "a pump on a PCF8574 slot without inv is refused" */
    pm_ctx_t c = garden_like();
    c.xp_type[2] = XP_PCF8574;
    c.xp_addr[2] = 0x21;
    int x23 = pm_slot_from_name("x23");
    CHECK(pm_check_set(&c, x23, fn("pump.1")).verdict == PM_REFUSE);
    c.inv[x23] = true;   /* active-low relay board: released high = off */
    CHECK(pm_check_set(&c, x23, fn("pump.1")).verdict == PM_OK);
    c.inv[x23] = false;
    CHECK(pm_check_set(&c, x23, fn("power.2")).warn & PM_W_RELEASED_ON);
}

/* #182: the rev4.4 charger gate (TCA P6 → Q6 → /CE). Expander only; never
 * where "released" means ON — released must be "no charging". */
static void test_chg_ce(void) {
    pm_ctx_t c = garden_like();
    int x16 = pm_slot_from_name("x16"), x17 = pm_slot_from_name("x17"), d2 = 2;
    CHECK(pm_kind_is_output(fn("chg_ce").kind) && pm_kind_cap(fn("chg_ce").kind) == 0);
    pm_fn_t f;
    CHECK(!pm_parse_fn("chg_ce.1", &f));                              /* not repeatable */
    CHECK(pm_check_set(&c, x16, fn("chg_ce")).verdict == PM_OK);      /* rev4.4 P6 */
    CHECK(pm_check_set(&c, d2, fn("chg_ce")).verdict == PM_REFUSE);   /* native pad */
    c.released_on[x17] = true;                                        /* rev4 P7 pull-up */
    CHECK(pm_check_set(&c, x17, fn("chg_ce")).verdict == PM_REFUSE);
    c.xp_type[2] = XP_PCF8574;                                        /* powers up high */
    c.xp_addr[2] = 0x21;
    int x23 = pm_slot_from_name("x23");
    CHECK(pm_check_set(&c, x23, fn("chg_ce")).verdict == PM_REFUSE);
}

static void test_xp_config(void) {
    pm_ctx_t c = garden_like();
    CHECK(pm_check_xp(&c, 2, XP_TCA9534, 0x21) == NULL);
    CHECK(pm_check_xp(&c, 2, XP_TCA9534, 0x20) != NULL);   /* expander 1 is there */
    CHECK(pm_check_xp(&c, 2, XP_PCF8574A, 0x3C) != NULL);  /* the OLED */
    CHECK(pm_check_xp(&c, 2, XP_PCF8574A, 0x38) == NULL);
    CHECK(pm_check_xp(&c, 2, XP_PCF8574, 0x38) != NULL);   /* out of range for the type */
    CHECK(pm_check_xp(&c, 1, XP_TCA9534, 0x20) == NULL);   /* itself is not a clash */
    CHECK(pm_check_xp(&c, 5, XP_TCA9534, 0x22) != NULL);
}

static void test_swap_order(void) {
    /* §10: validation independent of write order — swap soil.1/soil.2 between
     * d0 and d1 in two writes. No write is refused; the intermediate map has
     * a duplicate that resolves first-slot-wins; the final map is clean. */
    pm_ctx_t c = garden_like();
    pm_map_t m;
    memset(&m, 0, sizeof(m));
    m.fn[0] = fn("soil.1");
    m.fn[1] = fn("soil.2");
    pm_resolved_t r;
    CHECK(pm_check_set(&c, 0, fn("soil.2")).verdict == PM_OK);   /* write 1 */
    m.fn[0] = fn("soil.2");
    pm_resolve(&c, &m, 1, &r);
    CHECK(r.available[0] && !r.available[1] && (r.warn[1] & PM_W_DUPLICATE));
    CHECK(pm_check_set(&c, 1, fn("soil.1")).verdict == PM_OK);   /* write 2 */
    m.fn[1] = fn("soil.1");
    pm_resolve(&c, &m, 1, &r);
    CHECK(r.available[0] && r.available[1] && !r.warn[0] && !r.warn[1]);
    CHECK(pm_find(&m, &r, PK_SOIL, 1) == 1 && pm_find(&m, &r, PK_SOIL, 2) == 0);
}

static void test_resolve(void) {
    pm_ctx_t c = garden_like();
    pm_map_t m;
    memset(&m, 0, sizeof(m));
    m.fn[6] = fn("i2c0_sda");                         /* half pair: warn */
    m.fn[7] = fn("pir");                              /* legacy wake on non-RTC: unavailable */
    int x14 = pm_slot_from_name("x14"), x15 = pm_slot_from_name("x15");
    m.fn[x14] = fn("pump.1");                         /* no level at all: unguarded */
    m.fn[x15] = fn("pump.2");
    m.fn[0] = fn("soil.1");
    m.pwr[0] = 3;                                     /* rail 3 not mapped */
    pm_resolved_t r;
    pm_resolve(&c, &m, 2, &r);
    CHECK(r.available[6] && (r.warn[6] & PM_W_HALF_PAIR));
    CHECK(!r.available[7]);
    CHECK(r.warn[x14] & PM_W_UNGUARDED);
    CHECK(r.warn[0] & PM_W_DANGLING_PWR);
    CHECK(r.map_warn & PM_W_PUMP_MAX_ON);
    /* level.1 guards every pump that has no level of its own */
    m.fn[4] = fn("level.1");
    pm_resolve(&c, &m, 1, &r);
    CHECK(!(r.warn[x14] & PM_W_UNGUARDED) && !(r.warn[x15] & PM_W_UNGUARDED));
    CHECK(!(r.map_warn & PM_W_PUMP_MAX_ON));
}

static void v1_all_default(pm_v1_t *v) {
    for (int s = 0; s < PM_V1_SLOTS; s++) v->stored[s] = -1;
}

static void expect(const pm_migrated_t *m, const char *const want[PM_V1_SLOTS]) {
    for (int s = 0; s < PM_V1_SLOTS; s++) {
        char got[PM_FN_MAX];
        pm_format_fn(m->map.fn[s], got);
        if (strcmp(got, want[s]) != 0) {
            fprintf(stderr, "d%d: got %s, want %s\n", s, got, want[s]);
            assert(0);
        }
        n_checks++;
    }
}

static void test_migration(void) {
    pm_v1_t v;
    pm_migrated_t o;
    /* 1a. no pin_dN_fn keys at all — the build defaults must still convert */
    v1_all_default(&v);
    pm_migrate_v1(&v, false, &o);
    expect(&o, (const char *const[]){"reed.1", "pir.1", "ir_led", "capture_led", "button",
                                     "buzzer", "i2c0_sda", "i2c0_scl"});
    pm_migrate_v1(&v, true, &o);   /* bench build: bus0 on D4/D5 */
    expect(&o, (const char *const[]){"reed.1", "pir.1", "ir_led", "button", "i2c0_sda",
                                     "i2c0_scl", "buzzer", "capture_led"});
    CHECK(pm_v1_hash(&v, false) != pm_v1_hash(&v, true));
    /* 1b. a field-style map: bus0 on D4/D5 stored, bus1 on D6/D7, the rest
     * default (partial NVS, exactly what the OTA-only field has) */
    v1_all_default(&v);
    v.stored[4] = 5; v.stored[5] = 6; v.stored[6] = 7; v.stored[7] = 8;
    pm_migrate_v1(&v, false, &o);
    expect(&o, (const char *const[]){"reed.1", "pir.1", "ir_led", "capture_led", "i2c0_sda",
                                     "i2c0_scl", "i2c1_sda", "i2c1_scl"});
    CHECK(o.unknown == 0 && o.oled_rail == 0);
    /* 1c. the REAL field input: the field board's retained state/cfg read on
     * 2026-10-31 before the v0.19.0 tag (pm): d0 reed, d1 pir, d2 ir_led,
     * d3 capture_led, d4 i2c0_sda, d5 i2c0_scl, d6 none, d7 none (release
     * build). MQTT shows the effective map; NVS may hold d0–d3 or not (they
     * equal the release defaults), while d4–d7 differ from the defaults and so
     * must be stored. Both NVS shapes have to give the same v2 map. */
    static const char *const FIELD_V2[PM_V1_SLOTS] = {
        "reed.1", "pir.1", "ir_led", "capture_led", "i2c0_sda", "i2c0_scl", "none", "none"};
    v1_all_default(&v);                                   /* d0–d3 absent */
    v.stored[4] = 5; v.stored[5] = 6; v.stored[6] = 0; v.stored[7] = 0;
    pm_migrate_v1(&v, false, &o);
    expect(&o, FIELD_V2);
    CHECK(o.unknown == 0 && o.oled_rail == 0);
    uint32_t h_field = pm_v1_hash(&v, false);
    int32_t field_all[PM_V1_SLOTS] = {1, 2, 3, 4, 5, 6, 0, 0};  /* d0–d3 stored too */
    memcpy(v.stored, field_all, sizeof(field_all));
    pm_migrate_v1(&v, false, &o);
    expect(&o, FIELD_V2);
    CHECK(o.unknown == 0 && o.oled_rail == 0);
    /* same effective map → same marker, so a rollback without edits doesn't
     * re-migrate */
    CHECK(pm_v1_hash(&v, false) == h_field);
    /* d8–d10 (new in v2) stay none, so cap_led_en=OFF etc. keep pairing
     * with d3 as before — the enable knobs are not touched by the migration */
    for (int s = PM_V1_SLOTS; s < PM_SLOTS; s++) CHECK(o.map.fn[s].kind == PK_NONE);
    /* 1c. a fresh / factory-reset board has no v1 key → no migration (the v2
     * schema defaults apply); any one stored key means there is a v1 map */
    v1_all_default(&v);
    CHECK(!pm_v1_any_stored(&v));
    v.stored[7] = 0;   /* "none" is a stored value too */
    CHECK(pm_v1_any_stored(&v));
    /* 2. a rolled-back image edits an old key → the marker differs → the next
     * v2 boot migrates again */
    uint32_t h1 = pm_v1_hash(&v, false);
    v.stored[3] = 16;   /* soil */
    CHECK(pm_v1_hash(&v, false) != h1);
    /* 3. a wake source on a non-RTC pad migrates verbatim (the boot audit
     * only warns; resolve marks it unavailable) */
    v1_all_default(&v);
    v.stored[6] = 2;    /* pir on D6 */
    pm_migrate_v1(&v, false, &o);
    CHECK(o.map.fn[6].kind == PK_PIR && o.map.fn[6].ch == 2);   /* 2nd pir in slot order */
    /* the garden v1 preset: soil on d0/d1/d2/d5 → channels by slot order;
     * irq/level (rev4 branch ordinals 18/19) and oled_pwr → power rail */
    v1_all_default(&v);
    int32_t garden[PM_V1_SLOTS] = {16, 16, 16, 11, 19, 16, 5, 6};
    memcpy(v.stored, garden, sizeof(garden));
    pm_migrate_v1(&v, false, &o);
    expect(&o, (const char *const[]){"soil.1", "soil.2", "soil.3", "button", "level.1",
                                     "soil.4", "i2c0_sda", "i2c0_scl"});
    v.stored[3] = 12;   /* oled_pwr */
    v.stored[4] = 18;   /* irq */
    pm_migrate_v1(&v, false, &o);
    CHECK(o.map.fn[3].kind == PK_POWER && o.map.fn[3].ch == 1 && o.oled_rail == 1);
    CHECK(o.map.fn[4].kind == PK_IRQ);
    /* an unknown ordinal (corrupt NVS) becomes none, counted */
    v.stored[0] = 99;
    pm_migrate_v1(&v, false, &o);
    CHECK(o.map.fn[0].kind == PK_NONE && o.unknown == 1);
}

/* #134: the same set as the manager's DANGER_CFG_RE */
static void test_cfg_is_wiring(void) {
    static const char *const yes[] = {
        "pin_d0", "pin_d7_inv", "pin_d10_pwr", "pin_x17", "pin_x27_inv", "pin_x47_pwr",
        "pin_d3_fn", "xp1_type", "xp4_addr", "xp2_irq", "xp_poll_ms", "pwr1_mode",
        "pwr8_mode", "sd_enabled", "oled_pwr", "mc_pwr", "uart_baud", "board",
    };
    static const char *const no[] = {
        "pin_", "pin_d", "pin_dx", "pin_d0_", "pin_d0_invx", "pin_x1_fn", "pin_y1",
        "xp1", "xp_type", "xp1_poll", "pwr_mode", "pwr1", "pwr1_modes", "power_profile",
        "pir_enabled", "boards", "sd_enabled2", "cam_enabled", "", "spkr_tone",
    };
    for (size_t i = 0; i < sizeof(yes) / sizeof(yes[0]); i++) CHECK(pm_cfg_is_wiring(yes[i]));
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) CHECK(!pm_cfg_is_wiring(no[i]));
    CHECK(!pm_cfg_is_wiring(NULL));
}

/* meta/pins (#127): everything the validator knows is in the JSON, the JSON
 * is well formed, it fits PM_META_CAP, and it never comes out cut short. */
static void test_meta_json(void) {
    static char buf[PM_META_CAP];
    size_t n = pm_meta_json(buf, sizeof(buf));
    CHECK(n > 0 && n < sizeof(buf) && strlen(buf) == n);
    /* balanced, outside strings */
    int brace = 0, brack = 0;
    bool in_str = false;
    for (size_t i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '"') in_str = !in_str;
        if (in_str) continue;
        brace += (c == '{') - (c == '}');
        brack += (c == '[') - (c == ']');
        CHECK(brace >= 0 && brack >= 0);
    }
    CHECK(!in_str && brace == 0 && brack == 0);
    CHECK(strstr(buf, "{\"v\":1,"));
    /* every kind (except none) with its cap, every native slot */
    for (int k = 1; k < PK__COUNT; k++) {
        char want[48];
        snprintf(want, sizeof(want), "{\"n\":\"%s\",\"cap\":%d,", pm_kind_name((pm_kind_t)k),
                 pm_kind_cap((pm_kind_t)k));
        CHECK(strstr(buf, want));
    }
    for (int s = 0; s < PM_NATIVE_SLOTS; s++) {
        char name[PM_SLOT_NAME_MAX], want[48];
        pm_slot_name(s, name);
        snprintf(want, sizeof(want), "{\"s\":\"%s\",\"gpio\":%d,", name, pm_slot_gpio(s));
        CHECK(strstr(buf, want));
    }
    CHECK(strstr(buf, "\"pair\":\"i2c0_scl\""));
    /* #182: chg_ce is expander-only — the manager derives that rule from "xp" */
    CHECK(strstr(buf, "{\"n\":\"chg_ce\",\"cap\":0,\"f\":[\"out\",\"xp\"]}"));
    CHECK(strstr(buf, "{\"s\":\"d8\",\"gpio\":7,\"t\":[\"pwm\",\"adc\",\"wake\",\"in\",\"sd\"]}"));
    /* every warning bit has a name */
    static const unsigned W[] = {PM_W_WAKE_ON_XP, PM_W_POLLED, PM_W_NEEDS_PULLUP, PM_W_LEVEL_DIGITAL,
                                 PM_W_BOOT_GLITCH, PM_W_RELEASED_ON, PM_W_DUPLICATE, PM_W_HALF_PAIR,
                                 PM_W_DANGLING_PWR, PM_W_PUMP_MAX_ON, PM_W_UNGUARDED};
    for (size_t i = 0; i < sizeof(W) / sizeof(W[0]); i++) {
        char want[16];
        snprintf(want, sizeof(want), "\"%u\":\"", W[i]);
        CHECK(strstr(buf, want));
    }
    /* expander rules as pm_check_xp has them */
    CHECK(strstr(buf, "\"tca9534\":{\"min\":32,\"max\":39,\"reserved\":[]}"));
    CHECK(strstr(buf, "\"pcf8574a\":{\"min\":56,\"max\":63,\"reserved\":[60]}"));
    CHECK(strstr(buf, "\"released_on\":{\"rev4\":[\"x17\"],\"rev4.4\":[\"x17\"],\"garden\":[\"d10\"]}"));
    /* too small a buffer: nothing, never half a JSON */
    CHECK(pm_meta_json(buf, n) == 0);
    CHECK(pm_meta_json(buf, 64) == 0);
}

int main(void) {
    test_cfg_is_wiring();
    test_slots();
    test_parse();
    test_set_rules();
    test_pcf_pump();
    test_chg_ce();
    test_xp_config();
    test_swap_order();
    test_resolve();
    test_migration();
    test_meta_json();
    printf("test_pinmap: OK (%d checks)\n", n_checks);
    return 0;
}
