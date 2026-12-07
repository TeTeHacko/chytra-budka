/* ota_diag.c — see ota_diag.h (#185). */
#include "ota_diag.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char  *p;
    size_t cap, n;
    int    over;
} jb_t;

static void jb_add(jb_t *b, const char *fmt, ...) {
    if (b->over) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= b->cap - b->n) b->over = 1;
    else b->n += (size_t)w;
}

/* "key":"value" with '"' and '\\' dropped (inputs are identifiers). */
static void jb_str(jb_t *b, const char *key, const char *v) {
    jb_add(b, ",\"%s\":\"", key);
    for (const char *c = v ? v : ""; *c && !b->over; c++)
        if (*c != '"' && *c != '\\' && (unsigned char)*c >= 0x20) jb_add(b, "%c", *c);
    jb_add(b, "\"");
}

int ota_diag_json(char *out, size_t cap, const ota_diag_t *d) {
    if (!out || cap == 0 || !d) return -1;
    jb_t b = {out, cap, 0, 0};
    jb_add(&b, "{\"status\":\"%s\"", d->status ? d->status : "");
    jb_str(&b, "step", d->step);
    if (d->err && *d->err) jb_str(&b, "err", d->err);
    if (d->tls) {
        unsigned mag = (unsigned)(d->tls < 0 ? -(long)d->tls : d->tls);
        jb_add(&b, ",\"tls\":\"%s0x%04X\"", d->tls < 0 ? "-" : "", mag);
    }
    if (d->http) jb_add(&b, ",\"http\":%d", d->http);
    if (d->version && *d->version) jb_str(&b, "ver", d->version);
    if (d->url && *d->url) jb_str(&b, "url", d->url);
    if (d->reboot) jb_add(&b, ",\"reboot\":true");
    jb_add(&b, ",\"int_free\":%lu,\"int_largest\":%lu,\"up\":%lu}",
           (unsigned long)d->int_free, (unsigned long)d->int_largest, (unsigned long)d->uptime_s);
    if (b.over) {
        out[0] = '\0';
        return -1;
    }
    return (int)b.n;
}

int ota_should_reboot_for_ram(const ota_diag_t *d) {
    if (!d || !d->step || strcmp(d->step, "begin") != 0) return 0;
    if (d->tls != OTA_TLS_HANDSHAKE_FAIL && d->tls != OTA_TLS_ALLOC_FAIL) return 0;
    return d->int_largest < OTA_RAM_REBOOT_LARGEST && d->uptime_s >= OTA_RAM_REBOOT_MIN_UP_S;
}
