/* log_ring_core.h — a byte ring of log lines (#177), no ESP deps.
 *
 * lr_push() appends text (lines end in '\n'); when full, the oldest bytes go.
 * lr_dump() copies it out oldest-first, dropping a partial first line left
 * by the wrap, so every line in a dump is whole. lr_clean() turns an IDF log
 * line into plain text (ANSI colour codes out). lr_level_of() reads the level
 * letter from an IDF format string ("\033[0;33mW (%lu) %s: ..." → 'W').
 * Header-only: tests/native/test_log_ring.c. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    char  *buf;
    size_t cap;    /* bytes */
    size_t head;   /* next write position */
    size_t len;    /* bytes held, <= cap */
} lr_t;

static inline void lr_init(lr_t *r, char *buf, size_t cap) {
    r->buf = buf;
    r->cap = cap;
    r->head = 0;
    r->len = 0;
}

static inline void lr_push(lr_t *r, const char *s, size_t n) {
    if (!r->cap) return;
    if (n > r->cap) {          /* longer than the whole ring: keep its tail */
        s += n - r->cap;
        n = r->cap;
    }
    size_t first = r->cap - r->head;
    if (first > n) first = n;
    memcpy(r->buf + r->head, s, first);
    memcpy(r->buf, s + first, n - first);
    r->head = (r->head + n) % r->cap;
    r->len = r->len + n > r->cap ? r->cap : r->len + n;
}

/* Oldest-first into out (NUL-terminated); returns the length. A ring that
 * has wrapped starts mid-line: skip to after the first '\n'. */
static inline size_t lr_dump(const lr_t *r, char *out, size_t cap) {
    if (!cap) return 0;
    size_t start = (r->head + r->cap - r->len) % (r->cap ? r->cap : 1);
    size_t skip = 0;
    if (r->len == r->cap && r->cap) {
        while (skip < r->len && r->buf[(start + skip) % r->cap] != '\n') skip++;
        if (skip < r->len) skip++;   /* past the newline */
    }
    size_t n = r->len - skip;
    if (n > cap - 1) {              /* out too small: keep the newest */
        skip += n - (cap - 1);
        n = cap - 1;
    }
    for (size_t i = 0; i < n; i++) out[i] = r->buf[(start + skip + i) % r->cap];
    out[n] = '\0';
    return n;
}

/* In place: drop ANSI escapes (ESC '[' ... letter) and a trailing "\r". */
static inline size_t lr_clean(char *s) {
    size_t o = 0;
    for (size_t i = 0; s[i];) {
        if (s[i] == 0x1b && s[i + 1] == '[') {
            i += 2;
            while (s[i] && !((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z'))) i++;
            if (s[i]) i++;
        } else if (s[i] == '\r') {
            i++;
        } else {
            s[o++] = s[i++];
        }
    }
    s[o] = '\0';
    return o;
}

/* After vsnprintf(buf, cap, …) returned n: cut an over-long line (keeping
 * it a line), strip ANSI — also an escape the cut split — and make it end in
 * exactly one '\n'. Returns the final length (0 = nothing to keep). */
static inline size_t lr_line_finish(char *buf, size_t cap, int n) {
    if (n <= 0 || cap < 3) return 0;
    if ((size_t)n >= cap) buf[cap - 2] = '\n';   /* buf[cap-1] is the NUL */
    size_t m = lr_clean(buf);   /* a split escape eats up to the end, '\n' included */
    while (m && buf[m - 1] == '\n') m--;
    if (!m) return 0;
    if (m > cap - 2) m = cap - 2;
    buf[m++] = '\n';
    buf[m] = '\0';
    return m;
}

/* Is the RTC copy usable? keep_reason: the reset was a panic / watchdog /
 * lockup / software restart (power loss leaves RTC memory as noise even if
 * the magic matches; a deep-sleep wake or USB reset isn't a crash story). */
static inline bool lr_rtc_valid(uint32_t magic, uint32_t want_magic, uint32_t head,
                                uint32_t len, size_t cap, bool keep_reason) {
    return keep_reason && magic == want_magic && head < cap && len <= cap;
}

/* 'E', 'W', 'I', 'D', 'V' from an IDF format string, else 0. */
static inline char lr_level_of(const char *fmt) {
    const char *p = fmt;
    if (*p == 0x1b) {
        while (*p && *p != 'm') p++;
        if (*p == 'm') p++;
    }
    return (*p == 'E' || *p == 'W' || *p == 'I' || *p == 'D' || *p == 'V') ? *p : 0;
}

/* Keep a line at this level? min: 1 = errors, 2 = + warnings, 3 = + info. */
static inline bool lr_keep(char level, int min) {
    switch (level) {
    case 'E': return min >= 1;
    case 'W': return min >= 2;
    case 'I': return min >= 3;
    default: return false;
    }
}
