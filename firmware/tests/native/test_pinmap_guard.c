/* pinmap_guard_core.h — the #164 decision: a changed pin map that lost bus0
 * (pins gone, or none of the known devices answers) is replaced by the last
 * good one, once per candidate. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "pinmap_guard_core.h"
#include "text_util.h"

static const char *GOOD = "board=classic\npin_d4=i2c0_sda\npin_d5=i2c0_scl\npin_d3=button\n";


/* ── storage format (#203, v0.19.18) ── */
static bool defaults(const char *key, char *out, size_t cap) {
    static const char *const D[][2] = {
        {"board", "auto"}, {"sd_enabled", "ON"}, {"oled_pwr", "0"},
        {"pin_d4", "i2c0_sda"}, {"pin_d5", "i2c0_scl"}, {"pin_d6", "none"},
        {"pin_d6_inv", "OFF"}, {"pin_x10", "none"},
    };
    for (size_t i = 0; i < sizeof(D) / sizeof(D[0]); i++)
        if (!strcmp(D[i][0], key)) { snprintf(out, cap, "%s", D[i][1]); return true; }
    return false;
}
static const char *const KEYS[] = {"board", "sd_enabled", "oled_pwr", "pin_d4", "pin_d5",
                                   "pin_d6", "pin_d6_inv", "pin_x10"};
#define NK (sizeof(KEYS) / sizeof(KEYS[0]))

/* a mocked NVS: one key, set can be made to fail */
typedef struct { char key[16], val[512]; int set_err, erase_err, sets, erases; bool has; } mock_t;
static int m_set(void *c, const char *k, const char *v) {
    mock_t *m = c; m->sets++;
    if (m->set_err) return m->set_err;
    snprintf(m->key, sizeof(m->key), "%s", k); snprintf(m->val, sizeof(m->val), "%s", v);
    m->has = true; return 0;
}
static int m_erase(void *c, const char *k) {
    mock_t *m = c; m->erases++; (void)k;
    if (m->erase_err) return m->erase_err;
    if (!m->has) return 0x1102;   /* ESP_ERR_NVS_NOT_FOUND */
    m->has = false; return 0;
}
static int m_commit(void *c) { (void)c; return 0; }
#define NOT_FOUND 0x1102
#define NOT_ENOUGH_SPACE 0x1105

static void test_storage(void) {
    const char *full =
        "board=auto\nsd_enabled=OFF\noled_pwr=0\npin_d4=i2c0_sda\npin_d5=i2c0_scl\n"
        "pin_d6=buzzer\npin_d6_inv=OFF\npin_x10=none\n";
    char c[512], back[512];
    /* compact keeps only what differs from the default */
    assert(pmg_compact(full, c, sizeof(c), defaults));
    assert(!strcmp(c, "sd_enabled=OFF\npin_d6=buzzer\n"));
    /* and expands back to exactly the full map (same order, defaults filled) */
    assert(pmg_expand(c, KEYS, NK, defaults, back, sizeof(back)) == strlen(full));
    assert(!strcmp(back, full));
    /* a v0.19.16 full map (every key stored) expands to itself */
    assert(pmg_expand(full, KEYS, NK, defaults, back, sizeof(back)) && !strcmp(back, full));
    /* an all-default map is "" and still expands to the full defaults */
    char dflt[512] = "";
    assert(pmg_expand("", KEYS, NK, defaults, dflt, sizeof(dflt)) > 0);
    assert(pmg_compact(dflt, c, sizeof(c), defaults) && c[0] == 0);
    /* the bus0 pins are found in the EXPANDED map even when they are the
     * defaults (and so absent from the compact one) — decisions use full maps */
    assert(!pmg_map_has(c, "i2c0_sda") && pmg_map_has(dflt, "i2c0_sda"));
    /* the hash of a map is the same whichever way it was stored */
    assert(pmg_compact(full, c, sizeof(c), defaults));
    pmg_expand(c, KEYS, NK, defaults, back, sizeof(back));
    assert(pmg_fnv1a(back) == pmg_fnv1a(full));
    /* doesn't fit → false, never half a map */
    assert(!pmg_compact(full, c, 10, defaults));
    /* compact is much smaller than full */
    assert(pmg_compact(full, c, sizeof(c), defaults) && strlen(c) * 3 < strlen(full));

    /* the guard's fixed references (never the build's defaults) */
    char r[16];
    assert(pmg_ref_default("pin_d4", r, sizeof(r)) && !strcmp(r, "none"));
    assert(pmg_ref_default("pin_x17", r, sizeof(r)) && !strcmp(r, "none"));
    assert(pmg_ref_default("pin_d4_inv", r, sizeof(r)) && !strcmp(r, "OFF"));
    assert(pmg_ref_default("pin_x17_pwr", r, sizeof(r)) && !strcmp(r, "0"));
    assert(pmg_ref_default("xp1_type", r, sizeof(r)) && !strcmp(r, "none"));
    assert(pmg_ref_default("xp4_irq", r, sizeof(r)) && !strcmp(r, "OFF"));
    assert(!pmg_ref_default("xp1_addr", r, sizeof(r)));   /* always stored */
    assert(!pmg_ref_default("board", r, sizeof(r)));
    assert(!pmg_ref_default("sd_enabled", r, sizeof(r)));
    assert(!pmg_ref_default("oled_pwr", r, sizeof(r)));
    assert(!pmg_ref_default("xp_poll_ms", r, sizeof(r)));
    /* a bench-sized full map (43 slots × 3 keys, a few used) compacts to a
     * fraction and expands back exactly — with bus0 on its pins kept */
    {
        static char bigfull[4096], bigc[4096], bigback[4096];
        static const char *bk[160];
        static char names[160][20];
        size_t nk = 0, n = 0;
        const char *fixed[] = {"board", "sd_enabled", "oled_pwr", "xp1_type", "xp1_addr", "xp1_irq"};
        const char *fv[] = {"auto", "ON", "0", "none", "32", "OFF"};
        for (size_t i = 0; i < 6; i++) {
            bk[nk++] = fixed[i];
            n = text_appendf(bigfull, sizeof(bigfull), n, "%s=%s\n", fixed[i], fv[i]);
        }
        for (int sl = 0; sl < 43; sl++) {
            const char *suf[] = {"", "_inv", "_pwr"};
            for (int k = 0; k < 3; k++) {
                char *nm = names[nk];
                snprintf(nm, 20, "pin_%s%d%s", sl < 11 ? "d" : "x", sl < 11 ? sl : 10 + sl - 11, suf[k]);
                bk[nk++] = nm;
                const char *v = k == 1 ? "OFF" : k == 2 ? "0" : "none";
                if (k == 0 && sl == 4) v = "i2c0_sda";
                if (k == 0 && sl == 5) v = "i2c0_scl";
                if (k == 0 && sl == 6) v = "buzzer";
                n = text_appendf(bigfull, sizeof(bigfull), n, "%s=%s\n", nm, v);
            }
        }
        assert(pmg_compact(bigfull, bigc, sizeof(bigc), pmg_ref_default));
        assert(strlen(bigfull) > 1900 && strlen(bigc) < 200);
        assert(pmg_expand(bigc, bk, nk, pmg_ref_default, bigback, sizeof(bigback)) &&
               !strcmp(bigback, bigfull));
        assert(pmg_map_has(bigback, "i2c0_sda") && pmg_map_has(bigback, "i2c0_scl"));
        /* the v0.19.16 full form reads back the same */
        assert(pmg_expand(bigfull, bk, nk, pmg_ref_default, bigback, sizeof(bigback)) &&
               !strcmp(bigback, bigfull));
    }

    /* store: ok */
    mock_t m = {0};
    int cleanup = -1;
    assert(pmg_store(&m, m_set, m_erase, m_commit, "prev", "x=1\n", NOT_FOUND, &cleanup) == 0);
    assert(m.has && cleanup == 0 && m.erases == 0);
    /* store fails with NOT_ENOUGH_SPACE: reported, and the OLD value is erased
     * (v0.19.17: the stale prev survived the failed write and was restored) */
    m.set_err = NOT_ENOUGH_SPACE;
    assert(pmg_store(&m, m_set, m_erase, m_commit, "prev", "x=2\n", NOT_FOUND, &cleanup) ==
           NOT_ENOUGH_SPACE);
    assert(!m.has && m.erases == 1 && cleanup == 0);
    /* failing again with nothing stored: the erase's NOT_FOUND counts as clean */
    assert(pmg_store(&m, m_set, m_erase, m_commit, "prev", "x=3\n", NOT_FOUND, &cleanup) ==
           NOT_ENOUGH_SPACE);
    assert(cleanup == 0);
    /* and if even the erase fails, that is reported too */
    m.has = true;
    m.erase_err = 0x1101;
    assert(pmg_store(&m, m_set, m_erase, m_commit, "prev", "x=4\n", NOT_FOUND, &cleanup) ==
           NOT_ENOUGH_SPACE);
    assert(cleanup == 0x1101);
}

int main(void) {
    /* no last good map, or unchanged: keep */
    assert(!pmg_reject_reason("", GOOD, 0, 2, 0));
    assert(!pmg_reject_reason(GOOD, GOOD, 0, 2, 0));
    /* bus0 moved off its pins (half pair) */
    const char *half = "board=classic\npin_d4=i2c0_sda\npin_d5=button\npin_d3=none\n";
    assert(!strcmp(pmg_reject_reason(GOOD, half, 0, 2, 2), "bus0 pins no longer both mapped"));
    /* bus0 moved to other pads where nothing answers */
    const char *moved = "board=classic\npin_d6=i2c0_sda\npin_d7=i2c0_scl\npin_d3=button\n";
    assert(!strcmp(pmg_reject_reason(GOOD, moved, 0, 2, 0), "none of bus0's devices answer"));
    /* moved, and one device answers: keep */
    assert(!pmg_reject_reason(GOOD, moved, 0, 2, 1));
    /* no known addresses recorded: nothing to judge by, keep */
    assert(!pmg_reject_reason(GOOD, moved, 0, 0, 0));
    /* once per candidate: the same map rejected before runs anyway */
    assert(!pmg_reject_reason(GOOD, moved, pmg_fnv1a(moved), 2, 0));
    /* ... but a different candidate is judged again */
    assert(pmg_reject_reason(GOOD, half, pmg_fnv1a(moved), 2, 0));
    /* a last good map without bus0 never trips the pins rule */
    const char *nobus = "board=classic\npin_d3=button\n";
    assert(!pmg_reject_reason(nobus, "board=classic\npin_d3=reed.1\n", 0, 0, 0));
    /* map_has matches whole values only */
    assert(pmg_map_has(GOOD, "i2c0_sda") && !pmg_map_has(GOOD, "i2c0_sd"));
    assert(pmg_fnv1a("") == 2166136261u);

    /* #203: a rejected candidate goes back to the previous boot's map, not to
     * an older last good map. Here the board was re-wired (sd off, rev4) less
     * than PMG_GOOD_AFTER_S ago, so last good is still the factory map; then
     * one pin broke bus0. Going back to last good would also turn sd on and
     * undo the wiring. */
    const char *factory = "board=classic\npin_d4=i2c0_sda\npin_d5=i2c0_scl\nsd_enabled=ON\n";
    const char *wired = "board=rev4\npin_d6=i2c0_sda\npin_d7=i2c0_scl\nsd_enabled=OFF\n";
    const char *broken = "board=rev4\npin_d6=none\npin_d7=i2c0_scl\nsd_enabled=OFF\n";
    assert(pmg_reject_reason(factory, broken, 0, 2, 2));
    assert(pmg_restore_target(factory, wired, broken) == wired);
    /* no previous map (first boot, or wiped by a config reset): last good */
    assert(pmg_restore_target(factory, "", broken) == factory);
    assert(pmg_restore_target(factory, NULL, broken) == factory);
    /* the previous map is the candidate itself: last good */
    assert(pmg_restore_target(factory, broken, broken) == factory);
    /* a previous map that lost bus0 too is no way back: last good */
    const char *also_broken = "board=rev4\npin_d6=i2c0_sda\npin_d7=none\nsd_enabled=OFF\n";
    assert(pmg_restore_target(factory, also_broken, broken) == factory);
    test_storage();
    printf("test_pinmap_guard: OK\n");
    return 0;
}
