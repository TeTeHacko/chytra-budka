/* text_util.h text_append — the /sensors page builder (#173). The old
 * `o += snprintf(...)` summed the length snprintf wanted, so a rev4 sensor
 * list longer than the 768 B body made httpd_resp_send() send stack bytes
 * after the text. This renders a rev4-sized list into small buffers and
 * checks the result never runs past them and stays a NUL-terminated string. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "text_util.h"

/* The /sensors rows of a rev4 board (ids, names, channels as in sensors.c). */
static const struct { const char *id, *name; int n; const char *ch[3]; } SL[] = {
    {"shtin", "SHT40 inside", 2, {"in_temp", "in_hum"}},
    {"spl", "SPL07 (board)", 2, {"brd_temp", "brd_press"}},
    {"sht0", "SHT41 outside", 2, {"out_temp", "out_hum"}},
    {"sht1", "SHT41 outside 2", 2, {"out1_temp", "out1_hum"}},
    {"bmp", "BMP3/280", 2, {"bmp_temp", "bmp_press"}},
    {"bmp1", "BMP3/280 (bus1)", 2, {"bmp1_temp", "bmp1_press"}},
    {"bat", "Battery (bus0)", 2, {"bat_soc", "bat_v"}},
    {"ina", "INA226", 3, {"ina_v", "ina_i", "ina_p"}},
    {"ina1", "INA226 (bus1)", 3, {"ina1_v", "ina1_i", "ina1_p"}},
    {"max1", "MAX17048 (bus1)", 2, {"bat_soc", "bat_v"}},
    {"chg", "BQ25798 J1 input", 3, {"j1_v", "j1_i", "j1_p"}},
    {"cbat", "BQ25798 battery", 3, {"bat_i", "sys_v", "chg_temp"}},
};

/* Same shape as sensors_get(); returns strlen of the body. */
static size_t render(char *body, size_t cap) {
    char *p = body;
    size_t left = cap;
    body[0] = '\0';
    for (size_t i = 0; i < sizeof(SL) / sizeof(SL[0]); i++) {
        if (!text_append(&p, &left, "%-4s %-16s bus%d 0x%02x  %s\n", SL[i].id, SL[i].name, 0,
                         0x40, "present"))
            break;
        int stop = 0;
        for (int c = 0; c < SL[i].n; c++)
            if (!text_append(&p, &left, "  %-13s = %.*f %s\n", SL[i].ch[c], 2, 12.345, "V")) {
                stop = 1;
                break;
            }
        if (stop) break;
    }
    return strlen(body);
}

int main(void) {
    /* The bug's size: the full list is well over 768 B. */
    static char big[4096];
    size_t full = render(big, sizeof(big));
    assert(full > 768);

    for (size_t cap = 2; cap <= 1024; cap++) {
        char buf[1100];
        memset(buf, 0xA5, sizeof(buf));
        size_t n = render(buf, cap);
        assert(n < cap);                       /* never past the buffer */
        assert(buf[n] == '\0');                /* a string */
        assert(memcmp(buf, big, n) == 0);      /* a prefix of the full text */
        assert((unsigned char)buf[cap] == 0xA5);   /* nothing written beyond */
    }

    /* text_append itself: truncation stops further appends. */
    char b[8];
    char *p = b;
    size_t left = sizeof(b);
    assert(text_append(&p, &left, "abc"));
    assert(!text_append(&p, &left, "defghij"));
    assert(left == 0 && !text_append(&p, &left, "x"));
    assert(strlen(b) < sizeof(b));

    printf("test_text_append: OK (rev4 list %zu B)\n", full);
    return 0;
}
