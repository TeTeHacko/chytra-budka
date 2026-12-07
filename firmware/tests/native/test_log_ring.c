/* log_ring_core.h — the remote log ring (#177). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "log_ring_core.h"

/* The line-cut cases truncate on purpose. */
#pragma GCC diagnostic ignored "-Wformat-truncation"

static void push(lr_t *r, const char *s) { lr_push(r, s, strlen(s)); }

int main(void) {
    char buf[32], out[64];
    lr_t r;
    lr_init(&r, buf, sizeof(buf));

    /* empty */
    assert(lr_dump(&r, out, sizeof(out)) == 0 && out[0] == '\0');

    /* fits: verbatim, oldest first */
    push(&r, "a1\n");
    push(&r, "b22\n");
    assert(lr_dump(&r, out, sizeof(out)) == 7 && !strcmp(out, "a1\nb22\n"));

    /* wrap: oldest bytes go, and the partial first line is dropped */
    push(&r, "c333333333\n");          /* 11 */
    push(&r, "d4444444444444\n");      /* 15 → 33 bytes > 32: the 'a' goes */
    size_t n = lr_dump(&r, out, sizeof(out));
    /* "1\n" left of "a1\n" is a partial line → dropped */
    assert(!strcmp(out, "b22\nc333333333\nd4444444444444\n") && n == 30);
    /* every dumped line is whole */
    for (size_t i = 0; i < n; i++)
        if (i == 0 || out[i - 1] == '\n') assert(out[i] == 'b' || out[i] == 'c' || out[i] == 'd');

    /* a line longer than the ring keeps its tail, never overruns */
    char big[100];
    memset(big, 'x', sizeof(big) - 2);
    big[98] = '\n';
    big[99] = '\0';
    push(&r, big);
    assert(r.len == r.cap);
    n = lr_dump(&r, out, sizeof(out));
    assert(n < sizeof(out) && strlen(out) == n);

    /* small out: the newest bytes win */
    lr_init(&r, buf, sizeof(buf));
    push(&r, "first\nsecond\n");
    char small[8];
    n = lr_dump(&r, small, sizeof(small));
    assert(n == 7 && !strcmp(small, "second\n"));

    /* ANSI strip, as the IDF prints it */
    char line[] = "\x1b[0;33mW (1234) bq25798: ADC gave no real conversion\x1b[0m\r\n";
    lr_clean(line);
    assert(!strcmp(line, "W (1234) bq25798: ADC gave no real conversion\n"));

    /* level from the format string, with and without colour */
    assert(lr_level_of("\x1b[0;31mE (%lu) %s: x\x1b[0m\n") == 'E');
    assert(lr_level_of("W (%lu) %s: x\n") == 'W');
    assert(lr_level_of("hello\n") == 0);
    assert(lr_keep('E', 1) && !lr_keep('W', 1));
    assert(lr_keep('W', 2) && !lr_keep('I', 2));
    assert(lr_keep('I', 3) && !lr_keep('D', 3) && !lr_keep(0, 3));

    /* lr_line_finish: the 256-byte cut, also through an ANSI escape */
    {
        char lb[16];
        /* fits */
        int n2 = snprintf(lb, sizeof(lb), "W (1) t: hi\n");
        assert(lr_line_finish(lb, sizeof(lb), n2) == 12 && !strcmp(lb, "W (1) t: hi\n"));
        /* over-long, plain: cut, still one line */
        n2 = snprintf(lb, sizeof(lb), "W (1) t: abcdefghijklmnop\n");
        size_t m = lr_line_finish(lb, sizeof(lb), n2);
        assert(m == strlen(lb) && m <= sizeof(lb) - 1 && lb[m - 1] == '\n');
        assert(strchr(lb, '\n') == lb + m - 1);
        /* over-long, coloured, the cut lands inside the reset escape */
        char cl[24];
        n2 = snprintf(cl, sizeof(cl), "\x1b[0;33mW (1) x: abc\x1b[0m\n");
        assert(n2 >= (int)sizeof(cl));
        m = lr_line_finish(cl, sizeof(cl), n2);
        assert(m > 0 && cl[m - 1] == '\n' && !strchr(cl, 0x1b) && m == strlen(cl));
        /* nothing / error */
        assert(lr_line_finish(lb, sizeof(lb), 0) == 0 && lr_line_finish(lb, sizeof(lb), -1) == 0);
        n2 = snprintf(lb, sizeof(lb), "\x1b[0m\n");
        assert(lr_line_finish(lb, sizeof(lb), n2) == 0);   /* colour only: dropped */
    }

    /* lr_rtc_valid: magic, bounds, and only after a crash-type reset */
    assert(lr_rtc_valid(0x106A1B07, 0x106A1B07, 10, 100, 1024, true));
    assert(!lr_rtc_valid(0x106A1B07, 0x106A1B07, 10, 100, 1024, false));   /* power-on */
    assert(!lr_rtc_valid(0xDEADBEEF, 0x106A1B07, 10, 100, 1024, true));    /* garbage magic */
    assert(!lr_rtc_valid(0x106A1B07, 0x106A1B07, 1024, 100, 1024, true));  /* head out of range */
    assert(!lr_rtc_valid(0x106A1B07, 0x106A1B07, 10, 5000, 1024, true));   /* len out of range */
    assert(lr_rtc_valid(0x106A1B07, 0x106A1B07, 1023, 1024, 1024, true));  /* full, at the edge */

    printf("test_log_ring: OK\n");
    return 0;
}
