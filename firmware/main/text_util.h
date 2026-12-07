#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Safer alternative to the common `p += snprintf(p, left, ...); left -= w;`
 * chain. That chain underflows `size_t left` to ~4 GB on truncation and the
 * next append scribbles past the buffer end.
 *
 * Writes formatted text into *p with *left bytes available (the count
 * vsnprintf was given, including space for its NUL). On success advances
 * *p and decrements *left. On truncation (or vsnprintf error) sets
 * *left = 0 so subsequent calls become no-ops; the buffer stays
 * NUL-terminated by the just-completed vsnprintf write.
 *
 * Returns true if the format string fit fully, false on truncation/error.
 */
static inline bool text_append(char **p, size_t *left, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static inline bool text_append(char **p, size_t *left, const char *fmt, ...) {
    if (*left == 0) return false;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(*p, *left, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= *left) {
        *left = 0;
        return false;
    }
    *p += (size_t)w;
    *left -= (size_t)w;
    return true;
}

/*
 * Cut a trailing incomplete UTF-8 sequence off a NUL-terminated string, in
 * place. A byte-wise truncation (ours, or the sender's: a BLE "shortened local
 * name" is cut by bytes) can split a multi-byte character, which a page then
 * shows as U+FFFD. Only the tail is checked; a complete string is untouched.
 * Returns the new length.
 */
static inline size_t utf8_trim_partial(char *s) {
    size_t n = 0;
    while (s[n]) n++;
    /* walk back over up to 3 continuation bytes to the lead byte */
    size_t i = n, cont = 0;
    while (i > 0 && cont < 3 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) { i--; cont++; }
    if (i == 0) {                     /* only continuation bytes at the end */
        if (cont) s[n - cont] = '\0';
        return n - cont;
    }
    unsigned char lead = (unsigned char)s[i - 1];
    size_t need = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1
                : (lead & 0xF0) == 0xE0 ? 2 : (lead & 0xF8) == 0xF0 ? 3 : 4;  /* 4 = invalid lead */
    if (lead < 0x80) {                /* ASCII before: stray continuations? */
        if (cont) { s[i] = '\0'; return i; }
        return n;
    }
    if (cont == need) return n;       /* complete */
    s[i - 1] = '\0';                 /* incomplete (or invalid lead): drop it */
    return i - 1;
}

#ifdef __cplusplus
}
#endif
