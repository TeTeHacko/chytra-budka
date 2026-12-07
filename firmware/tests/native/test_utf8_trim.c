/* utf8_trim_partial (text_util.h): a byte-cut UTF-8 tail is dropped, a
 * complete string is untouched (#112 follow-up: BLE shortened names). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "text_util.h"

static int n_checks;
static void t(const char *in, const char *want) {
    char b[64];
    snprintf(b, sizeof(b), "%s", in);
    size_t n = utf8_trim_partial(b);
    if (strcmp(b, want) != 0 || n != strlen(want)) {
        fprintf(stderr, "FAIL: in=%zu B got \"%s\" want \"%s\"\n", strlen(in), b, want);
        assert(0);
    }
    n_checks++;
}

int main(void) {
    t("", "");
    t("Veronika", "Veronika");
    t("Veronika \xc5\xa1", "Veronika \xc5\xa1");          /* š complete */
    t("Veronika \xc5", "Veronika ");                       /* š cut after lead */
    t("ko\xc4\x8d" "ka", "ko\xc4\x8d" "ka");              /* č in the middle */
    t("x\xe2\x82\xac", "x\xe2\x82\xac");                   /* € complete */
    t("x\xe2\x82", "x");                                   /* € cut, 2 of 3 */
    t("x\xe2", "x");                                       /* € cut, 1 of 3 */
    t("x\xf0\x9f\x90\xa6", "x\xf0\x9f\x90\xa6");           /* 🐦 complete */
    t("x\xf0\x9f\x90", "x");                               /* 🐦 cut */
    t("ab\x80", "ab");                                     /* stray continuation */
    t("\x80\x80", "");                                     /* only continuations */
    t("ab\xff", "ab");                                     /* invalid lead */
    printf("test_utf8_trim: %d checks OK\n", n_checks);
    return 0;
}
