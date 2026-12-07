#include "boot_journal_core.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

void bj_sanitize(bj_ring_t *r, size_t loaded_len) {
    if (loaded_len != sizeof(*r) || r->version != BJ_VERSION || r->count > BJ_N ||
        r->head >= BJ_N || (r->count == 0 && r->head != 0)) {
        memset(r, 0, sizeof(*r));
        r->version = BJ_VERSION;
    }
}

bj_rec_t *bj_newest(bj_ring_t *r) {
    return r->count ? &r->rec[r->head] : NULL;
}

void bj_merge_rtc(bj_ring_t *r, const bj_rtc_t *rtc) {
    bj_rec_t *n = bj_newest(r);
    if (!n || !rtc || rtc->seq != n->seq)
        return;
    if (rtc->up_s >= n->up_s) {
        n->up_s = rtc->up_s;
        n->flags |= BJ_F_EXACT;
        if (rtc->t)
            n->t = rtc->t;
    }
    n->stages |= rtc->stages;
}

bj_rec_t *bj_push(bj_ring_t *r, uint8_t reset) {
    const bj_rec_t *prev = bj_newest(r);
    uint32_t seq = prev ? prev->seq + 1 : 1;
    if (r->count == 0) {
        r->head = 0;
        r->count = 1;
    } else {
        r->head = (uint8_t)((r->head + 1) % BJ_N);
        if (r->count < BJ_N)
            r->count++;
    }
    bj_rec_t *n = &r->rec[r->head];
    memset(n, 0, sizeof(*n));
    n->seq = seq;
    n->reset = reset;
    return n;
}

static void stages_str(uint8_t s, char *out, size_t cap) {
    static const struct {
        uint8_t bit;
        const char *name;
    } k[] = {{BJ_ST_WIFI, "wifi"}, {BJ_ST_IP, "ip"}, {BJ_ST_MQTT, "mqtt"},
             {BJ_ST_AP, "ap"},     {BJ_ST_UP, "up"}};
    size_t o = 0;
    out[0] = '\0';
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (!(s & k[i].bit))
            continue;
        int w = snprintf(out + o, cap - o, "%s%s", o ? "," : "", k[i].name);
        if (w < 0 || (size_t)w >= cap - o)
            return;
        o += (size_t)w;
    }
}

int bj_to_json(const bj_ring_t *r, const char *(*reset_name)(uint8_t), char *buf, size_t cap) {
    size_t o = 0;
#define BJ_PUT(...)                                                   \
    do {                                                              \
        int w_ = snprintf(buf + o, cap - o, __VA_ARGS__);             \
        if (w_ < 0 || (size_t)w_ >= cap - o)                          \
            return -1;                                                \
        o += (size_t)w_;                                              \
    } while (0)
    if (cap == 0)
        return -1;
    BJ_PUT("{\"boots\":[");
    for (uint8_t i = 0; i < r->count; i++) {
        /* oldest first: head - count + 1 + i */
        uint8_t idx = (uint8_t)((r->head + BJ_N - r->count + 1 + i) % BJ_N);
        const bj_rec_t *c = &r->rec[idx];
        char st[40];
        stages_str(c->stages, st, sizeof(st));
        BJ_PUT("%s{\"seq\":%" PRIu32 ",\"start\":\"%s\",\"up_s\":%" PRIu32
               ",\"exact\":%s,\"t\":%" PRIu32 ",\"stages\":\"%s\",\"end\":",
               i ? "," : "", c->seq, reset_name(c->reset), c->up_s,
               (c->flags & BJ_F_EXACT) ? "true" : "false", c->t, st);
        if (i + 1 < r->count) {
            const bj_rec_t *nx = &r->rec[(idx + 1) % BJ_N];
            BJ_PUT("\"%s\"", reset_name(nx->reset));
        } else {
            BJ_PUT("null");
        }
        if (c->wiped)
            BJ_PUT(",\"wiped\":\"%s\"", bj_wipe_name(c->wiped));
        BJ_PUT("}");
    }
    BJ_PUT("]}");
#undef BJ_PUT
    return (int)o;
}

bool bj_power_loop(const bj_ring_t *r) {
    if (r->count < BJ_LOOP_BOOTS)
        return false;
    for (uint8_t i = 0; i < BJ_LOOP_BOOTS; i++) {
        /* i = 0 is this boot (the newest), then older ones */
        const bj_rec_t *c = &r->rec[(r->head + BJ_N - i) % BJ_N];
        if (c->reset != BJ_RESET_POWERON && c->reset != BJ_RESET_BROWNOUT)
            return false;
        if (i > 0 && (c->up_s >= BJ_LOOP_SHORT_S || (c->stages & BJ_ST_UP)))
            return false;
    }
    return true;
}
