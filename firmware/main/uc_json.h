/* uc_json.h — a flat JSON object built into a fixed buffer that stays valid
 * however much is thrown at it (the EXIF UserComment, jpeg_stamp.c).
 *
 * Each ucj_add() appends one whole `,"key":value` or nothing: once a field
 * doesn't fit, it and everything after is dropped. One byte is reserved for
 * the closing brace, so ucj_end() always yields a closed object. The old
 * `n += snprintf(...)` chain added the length snprintf wanted, left n past
 * the buffer when a field didn't fit, skipped the brace and handed the EXIF
 * writer a length larger than the buffer (fixed in 14b696d by hand; this
 * makes it structural). Header-only: tests/native/test_uc_json.c. */
#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char  *buf, *p;
    size_t left;   /* bytes vsnprintf may use at p, its NUL included */
} ucj_t;

/* Starts "{" in buf; cap >= 3. */
static inline void ucj_begin(ucj_t *j, char *buf, size_t cap) {
    j->buf = buf;
    buf[0] = '{';
    buf[1] = '\0';
    j->p = buf + 1;
    j->left = cap - 2;   /* "{" + the reserved "}" */
}

/* Appends exactly what fmt formats, or nothing (and nothing after). */
static inline bool ucj_add(ucj_t *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static inline bool ucj_add(ucj_t *j, const char *fmt, ...) {
    if (j->left == 0)
        return false;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(j->p, j->left, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= j->left) {
        *j->p = '\0';   /* drop the partial field */
        j->left = 0;
        return false;
    }
    j->p += w;
    j->left -= (size_t)w;
    return true;
}

/* Closes the object; returns its length (always < cap). */
static inline int ucj_end(ucj_t *j) {
    j->p[0] = '}';
    j->p[1] = '\0';
    return (int)(j->p + 1 - j->buf);
}

#ifdef __cplusplus
}
#endif
