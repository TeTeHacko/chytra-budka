/* uc_json.h — the EXIF UserComment object (14b696d). The old chain left n
 * past the 320 B buffer when the battery append didn't fit, skipped the
 * closing brace and passed a too-long length on. Here every cap from tiny to
 * roomy must yield a closed object of whole fields, inside the buffer. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "uc_json.h"

static int build(char *buf, size_t cap) {
    ucj_t j;
    ucj_begin(&j, buf, cap);
    ucj_add(&j, "\"seq\":%u,\"uptime_s\":%u,\"capture_ms\":%u,\"agc\":%d,\"ir\":%d,"
                "\"framesize\":%d,\"quality\":%d,\"rssi\":%d,\"heap\":%u",
            4294967295u, 4294967295u, 4294967295u, 64, 1, 13, 63, -100, 4294967295u);
    ucj_add(&j, ",\"mcu_c\":%.1f", -12.5);
    /* rev4: every registry channel at its widest */
    static const char *ch[] = {"in_temp", "in_hum", "brd_temp", "brd_press", "out_temp",
                               "out_hum", "bmp_temp", "bmp_press", "ina_v", "ina_i",
                               "ina_p", "j1_v", "j1_i", "j1_p", "bat_i", "sys_v", "chg_temp"};
    for (size_t i = 0; i < sizeof(ch) / sizeof(ch[0]); i++)
        ucj_add(&j, ",\"%s\":%.*f", ch[i], 3, -99999.999);
    /* the battery append that overran: max-length values */
    ucj_add(&j, ",\"vbatt\":%.3f,\"soc\":%.1f", -1e9, -1e9);
    return ucj_end(&j);
}

int main(void) {
    for (size_t cap = 3; cap <= 900; cap++) {
        char buf[1000];
        memset(buf, 0xA5, sizeof(buf));
        int n = build(buf, cap);
        assert(n > 0 && (size_t)n < cap);              /* inside the buffer */
        assert((int)strlen(buf) == n);
        assert(buf[0] == '{' && buf[n - 1] == '}');    /* closed */
        assert((unsigned char)buf[cap] == 0xA5);       /* nothing beyond */
        /* whole fields only: the char before '}' ends a value or is '{' */
        char last = n >= 2 ? buf[n - 2] : '{';
        assert(last == '{' || (last >= '0' && last <= '9'));
        /* quotes balanced */
        int q = 0;
        for (int i = 0; i < n; i++) q += buf[i] == '"';
        assert(q % 2 == 0);
    }
    /* the production size holds the base fields */
    char buf[448];
    int n = build(buf, sizeof(buf));
    assert(strstr(buf, "\"heap\":") && buf[n - 1] == '}');
    printf("test_uc_json: OK\n");
    return 0;
}
