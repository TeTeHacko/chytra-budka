/* i2c_inventory_core.h — diag/i2c payload + the absent-slot back-off (#176),
 * no ESP deps. Header-only: tests/native/test_i2c_inventory.c.
 *
 *   {"bus0":{"sda":43,"scl":44,"ack":["20","46","6B","76"],
 *            "chips":[{"id":"shtin","a":"46","n":"SHT40 inside","ok":true},
 *                     {"id":"sht0","a":"44","n":"SHT41 outside","ok":false}, …]},
 *    "bus1":null}
 *
 * "chips" lists every slot the firmware looks for (registry slots and the
 * board chips: OLED, charger, expander, radio bridge) with the address it is
 * bound to or would try first; "ack" is the sorted set of addresses whose
 * chip is identified and up. Built from driver state only — no bus scan (a
 * 112-address sweep once wedged the MAX17048, i2c_bus.c). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "text_util.h"

#define INV_CHIPS_MAX 32

typedef struct {
    const char *id;     /* "sht0", "oled", "bq25798" … */
    const char *name;   /* friendly */
    uint8_t     addr;
    bool        ok;     /* identified and up */
} inv_chip_t;

typedef struct {
    bool       wired;   /* false = "busN":null */
    int        sda, scl;
    size_t     n;
    inv_chip_t chips[INV_CHIPS_MAX];
} inv_bus_t;

/* Seconds between sweeps for absent / not-ready slots: every 10 s for the
 * first 2 min after boot or a rescan (cmd/i2c_rescan, any cfg change), then
 * every 5 min. A chip plugged in later shows within 5 min, or at once on a
 * rescan; nothing pokes empty addresses every 10 s forever. */
static inline int inv_sweep_period_s(int64_t since_rescan_s) {
    return since_rescan_s < 120 ? 10 : 300;
}

static inline void inv_json_bus(char **p, size_t *left, const char *key, const inv_bus_t *b) {
    if (!b || !b->wired) {
        text_append(p, left, "\"%s\":null", key);
        return;
    }
    text_append(p, left, "\"%s\":{\"sda\":%d,\"scl\":%d,\"ack\":[", key, b->sda, b->scl);
    /* sorted unique addresses of the chips that are up */
    int first = 1;
    for (int a = 0; a < 128; a++) {
        bool hit = false;
        for (size_t i = 0; i < b->n && !hit; i++)
            hit = b->chips[i].ok && b->chips[i].addr == a;
        if (hit) {
            text_append(p, left, "%s\"%02X\"", first ? "" : ",", a);
            first = 0;
        }
    }
    text_append(p, left, "],\"chips\":[");
    for (size_t i = 0; i < b->n; i++)
        text_append(p, left, "%s{\"id\":\"%s\",\"a\":\"%02X\",\"n\":\"%s\",\"ok\":%s}",
                    i ? "," : "", b->chips[i].id, b->chips[i].addr,
                    b->chips[i].name ? b->chips[i].name : "", b->chips[i].ok ? "true" : "false");
    text_append(p, left, "]}");
}

/* Length written, or -1 when buf is too small (never a cut JSON). */
static inline int inv_json(const inv_bus_t *b0, const inv_bus_t *b1, char *buf, size_t cap) {
    char *p = buf;
    size_t left = cap;
    text_append(&p, &left, "{");
    inv_json_bus(&p, &left, "bus0", b0);
    text_append(&p, &left, ",");
    inv_json_bus(&p, &left, "bus1", b1);
    if (!text_append(&p, &left, "}"))
        return -1;
    return (int)(p - buf);
}

/* FNV-1a, to publish only on change. */
static inline uint32_t inv_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}
