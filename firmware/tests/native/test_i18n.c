/* Every board-page string exists in every language (#107).
 *
 * tr_l() falls back to English for a NULL cell and to "" for a missing English
 * one, so a forgotten translation shows up as a silently English or blank
 * label on the board's pages. This fails the build instead: no NULL or empty
 * cell, and every language's %-specifiers match English in set and order
 * (i18n.h: picolibc has no positional %N$, a reordered template reads the
 * wrong argument). */
#include "i18n.c"

#include <stdio.h>
#include <string.h>

/* The conversion specifiers of fmt in order, "%%" skipped: "%u%% (%llu)" →
 * "u llu ". Flags/width/precision are dropped; length + conversion kept. */
static void specs(const char *fmt, char *out, size_t n) {
    size_t o = 0;
    out[0] = '\0';
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') continue;
        if (p[1] == '%') { p++; continue; }
        p++;
        while (*p && strchr("-+ #0123456789.*", *p)) p++;
        while (*p && strchr("hlzjtL", *p) && o + 1 < n) out[o++] = *p++;
        if (*p && o + 2 < n) { out[o++] = *p; out[o++] = ' '; }
        out[o] = '\0';
        if (!*p) break;
    }
}

int main(void) {
    int fails = 0;
    for (int l = 0; l < LANG_COUNT; l++)
        for (int i = 0; i < STR_COUNT; i++) {
            const char *s = MSG[l][i], *en = MSG[LANG_EN][i];
            if (!s || !*s) {
                fprintf(stderr, "FAIL: lang=%s id=%d is %s (en: \"%s\")\n",
                        I18N_LANG_NAMES[l], i, s ? "empty" : "missing", en ? en : "?");
                fails++;
                continue;
            }
            if (l == LANG_EN || !en) continue;
            char a[64], b[64];
            specs(en, a, sizeof(a));
            specs(s, b, sizeof(b));
            if (strcmp(a, b)) {
                fprintf(stderr, "FAIL: lang=%s id=%d specifiers \"%s\" != en \"%s\" (\"%s\")\n",
                        I18N_LANG_NAMES[l], i, b, a, s);
                fails++;
            }
        }
    if (fails) return 1;
    printf("test_i18n: %d strings x %d languages, all present, specifiers match\n",
           STR_COUNT, LANG_COUNT);
    return 0;
}
