// ota_version.c — see ota_version.h.
#include "ota_version.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    long maj, min, pat;
    char pre[24]; /* "" = release */
    long ahead;   /* commits past the tag, 0 on the tag itself */
} ver_t;

static bool parse_num(const char **p, long *out) {
    if (!isdigit((unsigned char)**p)) return false;
    char *end;
    *out = strtol(*p, &end, 10);
    *p = end;
    return true;
}

/* Is [s, s+n) "g" followed by 4+ hex digits? */
static bool is_hash(const char *s, size_t n) {
    if (n < 5 || s[0] != 'g') return false;
    for (size_t i = 1; i < n; i++)
        if (!isxdigit((unsigned char)s[i])) return false;
    return true;
}

static bool is_digits(const char *s, size_t n) {
    if (n == 0) return false;
    for (size_t i = 0; i < n; i++)
        if (!isdigit((unsigned char)s[i])) return false;
    return true;
}

static bool parse(const char *s, ver_t *v) {
    memset(v, 0, sizeof(*v));
    if (!s || s[0] != 'v') return false;
    const char *p = s + 1;
    if (!parse_num(&p, &v->maj) || *p++ != '.') return false;
    if (!parse_num(&p, &v->min) || *p++ != '.') return false;
    if (!parse_num(&p, &v->pat)) return false;

    /* Dash-separated suffix tokens. */
    while (*p) {
        if (*p != '-') return false;
        const char *tok = ++p;
        size_t n = strcspn(tok, "-");
        if (n == 0) return false;
        const char *next = tok + n;
        if (n == 5 && strncmp(tok, "dirty", 5) == 0) {
            if (*next) return false; /* "-dirty" only ever ends the string */
            p = next;
            continue;
        }
        if (is_digits(tok, n) && *next == '-') {
            const char *h = next + 1;
            size_t hn = strcspn(h, "-");
            if (is_hash(h, hn)) {
                v->ahead = strtol(tok, NULL, 10);
                p = h + hn;
                continue;
            }
        }
        /* Prerelease: only one, only before the describe part, alnum/dots. */
        if (v->pre[0] || v->ahead || n >= sizeof(v->pre)) return false;
        for (size_t i = 0; i < n; i++)
            if (!isalnum((unsigned char)tok[i]) && tok[i] != '.') return false;
        memcpy(v->pre, tok, n);
        v->pre[n] = '\0';
        p = next;
    }
    return true;
}

static int sign(long d) { return (d > 0) - (d < 0); }

/* "rc9" < "rc10": compare the alpha prefix, then the trailing number. */
static int pre_cmp(const char *a, const char *b) {
    size_t la = strcspn(a, "0123456789"), lb = strcspn(b, "0123456789");
    int c = strncmp(a, b, la < lb ? la : lb);
    if (c || la != lb) return c ? sign(c) : sign((long)la - (long)lb);
    long na = strtol(a + la, NULL, 10), nb = strtol(b + lb, NULL, 10);
    if (na != nb) return sign(na - nb);
    return sign(strcmp(a, b));
}

bool ota_version_cmp(const char *a, const char *b, int *cmp) {
    ver_t va, vb;
    if (!parse(a, &va) || !parse(b, &vb)) return false;
    int c = sign(va.maj - vb.maj);
    if (!c) c = sign(va.min - vb.min);
    if (!c) c = sign(va.pat - vb.pat);
    if (!c) {
        bool ra = !va.pre[0], rb = !vb.pre[0];
        if (ra != rb) c = ra ? 1 : -1;
        else if (!ra) c = pre_cmp(va.pre, vb.pre);
    }
    if (!c) c = sign(va.ahead - vb.ahead);
    *cmp = c;
    return true;
}
