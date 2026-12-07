/* pinmap_guard_core.h — the decision of the #164 pin-map guard, without NVS
 * or the bus (pinmap_guard.c does those). Maps are "key=value\n" lines of the
 * boot-time keys. Header-only: tests/native/test_pinmap_guard.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline uint32_t pmg_fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

/* Some key of the map holds exactly fn. */
static inline bool pmg_map_has(const char *map, const char *fn) {
    char needle[24];
    snprintf(needle, sizeof(needle), "=%s\n", fn);
    return strstr(map, needle) != NULL;
}

/* Why the candidate `cur` must be replaced by the last good map `good`, or
 * NULL to keep it. tried = the hash of a candidate already rejected once (0 =
 * none): that one runs anyway, so a board whose devices are gone doesn't
 * loop. answered = how many of the n_addr known bus0 addresses answered. */
static inline const char *pmg_reject_reason(const char *good, const char *cur, uint32_t tried,
                                            size_t n_addr, size_t answered) {
    if (!good[0] || strcmp(cur, good) == 0)
        return NULL;   /* no last good map yet, or this is it */
    if (tried && tried == pmg_fnv1a(cur))
        return NULL;
    if (pmg_map_has(good, "i2c0_sda") && pmg_map_has(good, "i2c0_scl") &&
        (!pmg_map_has(cur, "i2c0_sda") || !pmg_map_has(cur, "i2c0_scl")))
        return "bus0 pins no longer both mapped";
    if (n_addr && answered == 0)
        return "none of bus0's devices answer";
    return NULL;
}

/* The map a rejected candidate `cur` goes back to (#203): the previous boot's
 * map `prev` when there is one, it isn't the candidate, and it still has
 * bus0's pins. It passed the guard at its own boot, so going back to it undoes
 * only the last change. Otherwise the last good map `good`. That one is older
 * (it is stored after PMG_GOOD_AFTER_S of uptime only), and restoring it
 * rewinds every boot key changed since, sd_enabled and the wiring included. */
static inline const char *pmg_restore_target(const char *good, const char *prev,
                                             const char *cur) {
    if (prev && prev[0] && strcmp(prev, cur) != 0 && !pmg_reject_reason(good, prev, 0, 0, 0))
        return prev;
    return good;
}

/* ── storage format (#203, v0.19.18) ────────────────────────────────────────
 * Decisions above always work on the FULL map, every boot key in schema
 * order ("key=value\n"), as current_map() builds it. What goes to NVS is the
 * COMPACT form: only the keys whose value differs from their default. A full
 * map was ~2 KB, and on a board whose 24 KB NVS was nearly full the store
 * failed (ESP_ERR_NVS_NOT_ENOUGH_SPACE) — silently, so the fallback used a
 * stale previous map (v0.19.17 HIL gate, ex01). pmg_expand turns either
 * form back into the full map: a v0.19.16 full map (every key present)
 * comes back unchanged, a compact one gets its defaults filled in. */

/* The value of `key` in a map, false if absent. */
static inline bool pmg_get(const char *map, const char *key, char *out, size_t cap) {
    size_t kl = strlen(key);
    for (const char *p = map; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        if (ll > kl && p[kl] == '=' && strncmp(p, key, kl) == 0) {
            size_t vl = ll - kl - 1;
            if (vl >= cap) vl = cap - 1;
            memcpy(out, p + kl + 1, vl);
            out[vl] = 0;
            return true;
        }
        p = nl ? nl + 1 : NULL;
    }
    return false;
}

/* The reference value a key is compared against when compacting; false =
 * no reference, the key is always stored. */
typedef bool (*pmg_default_fn)(const char *key, char *out, size_t cap);

/* The guard's own references, FIXED for every build and every version: an
 * unmapped slot is "none", not inverted "OFF", no rail "0"; no expander
 * "none", no irq "OFF". Never the build's compile defaults — those differ
 * between bench/field images and may change between versions, and a map
 * stored by one image is read back by the next one after an OTA. board,
 * sd_enabled, oled_pwr and xpK_addr have no reference: always stored. */
static inline bool pmg_ref_default(const char *key, char *out, size_t cap) {
    size_t kl = strlen(key);
    const char *v = NULL;
    if (strncmp(key, "pin_", 4) == 0) {
        if (kl > 4 && strcmp(key + kl - 4, "_inv") == 0) v = "OFF";
        else if (kl > 4 && strcmp(key + kl - 4, "_pwr") == 0) v = "0";
        else v = "none";
    } else if (key[0] == 'x' && key[1] == 'p' && key[2] >= '1' && key[2] <= '9' && key[3] == '_') {
        if (strcmp(key + 4, "type") == 0) v = "none";
        else if (strcmp(key + 4, "irq") == 0) v = "OFF";
    }
    if (!v || cap == 0) return false;
    snprintf(out, cap, "%s", v);
    return true;
}

/* full → compact. False if it didn't fit (an all-default map is "" and fine). */
static inline bool pmg_compact(const char *full, char *out, size_t cap, pmg_default_fn def) {
    size_t n = 0;
    if (!cap) return false;
    out[0] = 0;
    for (const char *p = full; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        const char *eq = memchr(p, '=', ll);
        if (eq) {
            char key[48], val[48], d[48];
            size_t kl = (size_t)(eq - p), vl = ll - kl - 1;
            if (kl < sizeof(key) && vl < sizeof(val)) {
                memcpy(key, p, kl);
                key[kl] = 0;
                memcpy(val, eq + 1, vl);
                val[vl] = 0;
                if (!(def(key, d, sizeof(d)) && strcmp(d, val) == 0)) {
                    int w = snprintf(out + n, cap - n, "%s=%s\n", key, val);
                    if (w < 0 || (size_t)w >= cap - n) return false;
                    n += (size_t)w;
                }
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    return true;
}

/* stored (compact or full) → full, in the order of keys[0..n-1]; 0 = didn't fit. */
static inline size_t pmg_expand(const char *stored, const char *const *keys, size_t n_keys,
                                pmg_default_fn def, char *out, size_t cap) {
    size_t n = 0;
    out[0] = 0;
    for (size_t i = 0; i < n_keys; i++) {
        char v[48];
        if (!pmg_get(stored, keys[i], v, sizeof(v)) && !def(keys[i], v, sizeof(v))) continue;
        int w = snprintf(out + n, cap - n, "%s=%s\n", keys[i], v);
        if (w < 0 || (size_t)w >= cap - n) return 0;
        n += (size_t)w;
    }
    return n;
}

/* Store `val` under `key`; on any failure the key is ERASED, so no stale
 * value outlives a write that didn't happen. Returns the first error (0 =
 * ok); *cleanup gets the erase/commit error of that cleanup (0 = the old
 * value is gone; anything else = it may still be there, report it too).
 * set/erase/commit follow nvs_* (0 = ESP_OK; not_found = the erase code
 * meaning "nothing to erase", which counts as clean). */
typedef int (*pmg_set_fn)(void *ctx, const char *key, const char *val);
typedef int (*pmg_erase_fn)(void *ctx, const char *key);
typedef int (*pmg_commit_fn)(void *ctx);
static inline int pmg_store(void *ctx, pmg_set_fn set, pmg_erase_fn erase, pmg_commit_fn commit,
                            const char *key, const char *val, int not_found, int *cleanup) {
    *cleanup = 0;
    int e = set(ctx, key, val);
    if (e == 0) e = commit(ctx);
    if (e != 0) {
        int ce = erase(ctx, key);
        if (ce == not_found) ce = 0;
        if (ce == 0) ce = commit(ctx);
        *cleanup = ce;
    }
    return e;
}
