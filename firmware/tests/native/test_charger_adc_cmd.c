/* charger_adc_cmd.h — cmd/charger_adc parsing (#168, review minor 4). */
#include <assert.h>
#include <stdio.h>

#include "charger_adc_cmd.h"

int main(void) {
    charger_adc_cmd_t c = charger_adc_parse("{\"dis0\":\"DF\"}");
    assert(c.dis0 == 0xDF && c.sample == -2 && !c.reset);
    c = charger_adc_parse("{\"dis0\":223,\"sample\":0}");
    assert(c.dis0 == 223 && c.sample == 0 && !c.reset);
    c = charger_adc_parse("{\"reset\":true}");
    assert(c.reset && c.dis0 == -2 && c.sample == -2);
    c = charger_adc_parse("{\"reset\": true}");
    assert(c.reset);
    /* the review case: reset false + clear true must NOT reset */
    c = charger_adc_parse("{\"reset\":false,\"clear\":true}");
    assert(!c.reset && c.dis0 == -1 && c.sample == -1);
    /* clear false clears nothing */
    c = charger_adc_parse("{\"clear\":false,\"sample\":2}");
    assert(c.dis0 == -2 && c.sample == 2);
    /* "true" elsewhere doesn't set reset */
    c = charger_adc_parse("{\"reset\":0,\"note\":\"true\"}");
    assert(!c.reset);
    c = charger_adc_parse("1");
    assert(c.dis0 == -2 && c.sample == -2 && !c.reset);
    /* hw's VINDPM A/B test */
    c = charger_adc_parse("{\"vindpm_mv\":9000}");
    assert(c.vindpm_mv == 9000 && c.dis0 == -2 && c.sample == -2 && !c.reset);
    c = charger_adc_parse("{\"clear\":true}");
    assert(c.vindpm_mv == -1 && c.dis0 == -1 && c.sample == -1);
    c = charger_adc_parse("{\"dis0\":\"DF\"}");
    assert(c.vindpm_mv == -2);
    printf("test_charger_adc_cmd: OK\n");
    return 0;
}
