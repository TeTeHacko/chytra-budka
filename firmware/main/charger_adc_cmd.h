/* charger_adc_cmd.h — parse cmd/charger_adc (#168), a flat JSON object:
 *   {"dis0":"DF"} (quoted = hex) or {"dis0":223}   {"sample":0..3}
 *   {"vindpm_mv":9000} (REG05 held, hw's A/B test)
 *   {"reset":true}   {"clear":true} (all overrides back to the defaults)
 * dis0/sample: -2 = absent (leave as is), -1 = back to default. Only an
 * exact `true` sets reset/clear: {"reset":false,"clear":true} must not reset
 * (review of 46901e9). Header-only: tests/native/test_charger_adc_cmd.c. */
#pragma once

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int  dis0, sample, vindpm_mv;
    bool reset;
} charger_adc_cmd_t;

static inline long cac_num_after(const char *buf, const char *key) {
    const char *p = strstr(buf, key);
    if (!p) return -2;
    p = strchr(p + strlen(key), ':');
    if (!p) return -2;
    p++;
    while (*p == ' ') p++;
    if (*p == '"') return strtol(p + 1, NULL, 16);
    return strtol(p, NULL, 0);
}

/* "key":true, with or without one space after the colon. */
static inline bool cac_true(const char *buf, const char *key) {
    const char *p = strstr(buf, key);
    if (!p) return false;
    p += strlen(key);
    if (*p++ != ':') return false;
    if (*p == ' ') p++;
    return strncmp(p, "true", 4) == 0;
}

static inline charger_adc_cmd_t charger_adc_parse(const char *buf) {
    charger_adc_cmd_t c;
    c.dis0 = (int)cac_num_after(buf, "\"dis0\"");
    c.sample = (int)cac_num_after(buf, "\"sample\"");
    c.vindpm_mv = (int)cac_num_after(buf, "\"vindpm_mv\"");
    c.reset = cac_true(buf, "\"reset\"");
    if (cac_true(buf, "\"clear\"")) {
        c.dis0 = -1;
        c.sample = -1;
        c.vindpm_mv = -1;
    }
    return c;
}
