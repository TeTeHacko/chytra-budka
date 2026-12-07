/* power_model: the rail rules of PINMAP_V2 §6.2 (#85) — every mode against
 * every board state, overrides, refcount, op parsing. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "power_model.h"

static int n_checks;
#define CHECK(c) do { assert(c); n_checks++; } while (0)

static bool want(pwr_mode_t m, pwr_ovr_t o, int refs, bool hib, bool cut, bool batmon) {
    pwr_rail_t r = {.mode = m, .ovr = o, .refs = (uint8_t)refs};
    pwr_env_t e = {hib, cut, batmon};
    return pwr_want(&r, &e);
}

/* 1. The mode table, no override, no consumer. */
static void test_modes(void) {
    for (int hib = 0; hib <= 1; hib++)
        for (int cut = 0; cut <= 1; cut++)
            for (int bm = 0; bm <= 1; bm++) {
                CHECK(want(PWR_MODE_ON, PWR_OVR_NONE, 0, hib, cut, bm) == true);
                CHECK(want(PWR_MODE_OFF, PWR_OVR_NONE, 0, hib, cut, bm) == false);
                CHECK(want(PWR_MODE_AWAKE, PWR_OVR_NONE, 0, hib, cut, bm) == !hib);
                /* lowbat: off only in the cut-off, and only with a monitor */
                CHECK(want(PWR_MODE_LOWBAT, PWR_OVR_NONE, 0, hib, cut, bm) == !(cut && bm));
                CHECK(want(PWR_MODE_DEMAND, PWR_OVR_NONE, 0, hib, cut, bm) == false);
            }
    /* lowbat survives a plain hibernate (it is "like on") */
    CHECK(want(PWR_MODE_LOWBAT, PWR_OVR_NONE, 0, true, false, true) == true);
}

/* 2. Demand follows its holders, never into a hibernate. */
static void test_demand(void) {
    pwr_rail_t r = {.mode = PWR_MODE_DEMAND, .ovr = PWR_OVR_NONE, .refs = 0};
    pwr_env_t awake = {false, false, false}, sleep = {true, false, false};
    CHECK(!pwr_want(&r, &awake));
    CHECK(pwr_acquire(&r));
    CHECK(pwr_want(&r, &awake));
    CHECK(!pwr_want(&r, &sleep));
    CHECK(pwr_acquire(&r));          /* second consumer */
    CHECK(pwr_release(&r));
    CHECK(pwr_want(&r, &awake));     /* still held by one */
    CHECK(pwr_release(&r));
    CHECK(!pwr_want(&r, &awake));
    CHECK(!pwr_release(&r));         /* double release refused, refs stay 0 */
    CHECK(r.refs == 0);
    r.refs = 255;
    CHECK(!pwr_acquire(&r) && r.refs == 255);   /* saturates */
    /* holds don't turn other modes on or off */
    pwr_rail_t off = {.mode = PWR_MODE_OFF, .ovr = PWR_OVR_NONE, .refs = 3};
    CHECK(!pwr_want(&off, &awake));
    pwr_rail_t aw = {.mode = PWR_MODE_AWAKE, .ovr = PWR_OVR_NONE, .refs = 3};
    CHECK(!pwr_want(&aw, &sleep));
}

/* 3. cmd/power overrides beat the mode until the next mode change. */
static void test_override(void) {
    pwr_env_t sleep = {true, true, true};
    CHECK(want(PWR_MODE_OFF, PWR_OVR_ON, 0, false, false, false) == true);
    CHECK(want(PWR_MODE_ON, PWR_OVR_OFF, 0, false, false, false) == false);
    pwr_rail_t r = {.mode = PWR_MODE_AWAKE, .ovr = PWR_OVR_ON, .refs = 0};
    CHECK(pwr_want(&r, &sleep));     /* an explicit "on" holds through sleep */
    pwr_set_mode(&r, PWR_MODE_AWAKE);   /* same mode written again still clears it */
    CHECK(r.ovr == PWR_OVR_NONE && !pwr_want(&r, &sleep));
    pwr_rail_t d = {.mode = PWR_MODE_DEMAND, .ovr = PWR_OVR_OFF, .refs = 2};
    pwr_set_mode(&d, PWR_MODE_DEMAND);
    CHECK(d.refs == 2 && d.ovr == PWR_OVR_NONE);   /* holds survive a mode write */
    pwr_set_mode(&d, (pwr_mode_t)99);
    CHECK(d.mode == PWR_MODE_OFF);   /* garbage → off, never on */
}

/* 4. cmd/power cycle: off, then back to the state before it (#209). It used
 * to end in "no override", so an off-mode rail forced on (the rev4 7-seg
 * rails) stayed off after a cycle. */
static void test_cycle(void) {
    pwr_env_t awake = {false, false, false};
    /* forced on over an off mode → off → on again, still forced */
    pwr_rail_t seg = {.mode = PWR_MODE_OFF, .ovr = PWR_OVR_ON, .refs = 0};
    pwr_cycle_begin(&seg);
    CHECK(!pwr_want(&seg, &awake) && seg.ovr == PWR_OVR_OFF);
    CHECK(pwr_cycle_end(&seg));
    CHECK(pwr_want(&seg, &awake) && seg.ovr == PWR_OVR_ON);
    /* on by its mode → off → back on its mode (no override left behind) */
    pwr_rail_t m = {.mode = PWR_MODE_ON, .ovr = PWR_OVR_NONE, .refs = 0};
    pwr_cycle_begin(&m);
    CHECK(!pwr_want(&m, &awake));
    CHECK(pwr_cycle_end(&m) && m.ovr == PWR_OVR_NONE && pwr_want(&m, &awake));
    /* a demand rail comes back to its holders */
    pwr_rail_t d = {.mode = PWR_MODE_DEMAND, .ovr = PWR_OVR_NONE, .refs = 1};
    pwr_cycle_begin(&d);
    CHECK(!pwr_want(&d, &awake));
    CHECK(pwr_cycle_end(&d) && pwr_want(&d, &awake));
    /* forced off stays off */
    pwr_rail_t f = {.mode = PWR_MODE_ON, .ovr = PWR_OVR_OFF, .refs = 0};
    pwr_cycle_begin(&f);
    CHECK(pwr_cycle_end(&f) && f.ovr == PWR_OVR_OFF && !pwr_want(&f, &awake));
    /* a second cycle in the off phase is refused (#213; it used to restart
     * the wait) and changes nothing: the state from before the first stays */
    pwr_rail_t two = {.mode = PWR_MODE_OFF, .ovr = PWR_OVR_ON, .refs = 0};
    CHECK(pwr_cycle_begin(&two));
    CHECK(!pwr_cycle_begin(&two));
    CHECK(two.cycling && two.pre == PWR_OVR_ON && two.ovr == PWR_OVR_OFF);
    CHECK(pwr_cycle_end(&two) && two.ovr == PWR_OVR_ON);
    CHECK(pwr_cycle_begin(&two));   /* after the end, a new cycle runs */
    CHECK(pwr_cycle_end(&two) && two.ovr == PWR_OVR_ON);
    CHECK(!pwr_cycle_end(&two));   /* one end per cycle; a late timer is a no-op */
    CHECK(two.ovr == PWR_OVR_ON);
    /* on/off during the cycle wins: the cycle's end doesn't undo it */
    pwr_rail_t c = {.mode = PWR_MODE_ON, .ovr = PWR_OVR_NONE, .refs = 0};
    pwr_cycle_begin(&c);
    pwr_set_ovr(&c, PWR_OVR_OFF);
    CHECK(!pwr_cycle_end(&c) && c.ovr == PWR_OVR_OFF);
    /* ... and so does a mode change */
    pwr_rail_t mc = {.mode = PWR_MODE_OFF, .ovr = PWR_OVR_ON, .refs = 0};
    pwr_cycle_begin(&mc);
    pwr_set_mode(&mc, PWR_MODE_AWAKE);
    CHECK(!pwr_cycle_end(&mc) && mc.ovr == PWR_OVR_NONE && pwr_want(&mc, &awake));
    /* no cycle at all: end changes nothing */
    pwr_rail_t n = {.mode = PWR_MODE_DEMAND, .ovr = PWR_OVR_ON, .refs = 0};
    CHECK(!pwr_cycle_end(&n) && n.ovr == PWR_OVR_ON);

    /* off_s (#213): absent = 2 s, clamped to 2..30 and the clamp reported */
    bool cl = true;
    CHECK(pwr_cycle_off_s(0, &cl) == PWR_CYCLE_DEFAULT_S && !cl);
    CHECK(pwr_cycle_off_s(-5, &cl) == PWR_CYCLE_DEFAULT_S && !cl);
    CHECK(pwr_cycle_off_s(5, &cl) == 5 && !cl);
    CHECK(pwr_cycle_off_s(1, &cl) == PWR_CYCLE_MIN_S && cl);
    CHECK(pwr_cycle_off_s(31, &cl) == PWR_CYCLE_MAX_S && cl);
    CHECK(pwr_cycle_off_s(100000, &cl) == PWR_CYCLE_MAX_S && cl);
    CHECK(pwr_cycle_off_s(PWR_CYCLE_MAX_S, &cl) == PWR_CYCLE_MAX_S && !cl);
}

/* 5. Labels and ops. */
static void test_parse(void) {
    CHECK(strcmp(PWR_MODE_LABELS[PWR_MODE_DEMAND], "demand") == 0);
    CHECK(strcmp(PWR_MODE_LABELS[PWR_MODE_LOWBAT], "lowbat") == 0);
    CHECK(pwr_parse_op("on") == 1);
    CHECK(pwr_parse_op("off") == 0);
    CHECK(pwr_parse_op("cycle") == 2);
    CHECK(pwr_parse_op("ON") == -1);
    CHECK(pwr_parse_op("") == -1);
    CHECK(pwr_parse_op(NULL) == -1);
}

int main(void) {
    test_modes();
    test_demand();
    test_override();
    test_cycle();
    test_parse();
    printf("test_power_rail: %d checks OK\n", n_checks);
    return 0;
}
