/* OLED status-bar power label (#167). */
#include <stdio.h>
#include <string.h>

#include "oled_power_label.h"

static int fails;
static void expect(oled_pwr_in_t in, const char *want, int want_fill) {
    char t[16];
    int fill = oled_power_label(&in, t, sizeof(t));
    if (strcmp(t, want) != 0 || fill != want_fill) {
        fprintf(stderr, "got '%s' fill=%d, want '%s' fill=%d\n", t, fill, want, want_fill);
        fails++;
    }
}

int main(void) {
    expect((oled_pwr_in_t){.soc = 87}, "87%", 1);                         /* gauge */
    expect((oled_pwr_in_t){.soc = 140}, "100%", 1);                       /* clamp */
    expect((oled_pwr_in_t){.soc = -1}, "--", 0);                          /* nothing known: not "USB" */
    expect((oled_pwr_in_t){.soc = -1, .bq_ok = 1, .bq_input = 1}, "J1", 0); /* board #2 on 12 V */
    expect((oled_pwr_in_t){.soc = -1, .bq_ok = 1, .adc_ok = 1, .vbat_mv = 3921}, "3.9V", 0);
    expect((oled_pwr_in_t){.soc = -1, .bq_ok = 1, .adc_ok = 1, .vbat_mv = 4196}, "4.2V", 0);
    expect((oled_pwr_in_t){.soc = -1, .bq_ok = 1, .adc_ok = 1, .vbat_mv = 2500}, "--", 0); /* no cell */
    expect((oled_pwr_in_t){.soc = -1, .bq_ok = 1, .adc_ok = 0, .vbat_mv = 3900}, "--", 0); /* stale ADC */
    expect((oled_pwr_in_t){.soc = 55, .bq_ok = 1, .bq_input = 1}, "55%", 1); /* gauge wins */
    if (fails) return 1;
    printf("test_oled_power_label: 9 checks OK\n");
    return 0;
}
