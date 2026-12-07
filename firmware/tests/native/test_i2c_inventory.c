/* i2c_inventory_core.h — diag/i2c payload and the absent-slot back-off (#176). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "i2c_inventory_core.h"

int main(void) {
    /* back-off: 10 s for 2 min after boot / rescan, then 5 min */
    assert(inv_sweep_period_s(0) == 10 && inv_sweep_period_s(119) == 10);
    assert(inv_sweep_period_s(120) == 300 && inv_sweep_period_s(86400) == 300);

    static inv_bus_t b0, b1;
    b0.wired = true;
    b0.sda = 43;
    b0.scl = 44;
    b0.chips[b0.n++] = (inv_chip_t){"shtin", "SHT40 inside", 0x46, true};
    b0.chips[b0.n++] = (inv_chip_t){"sht0", "SHT41 outside", 0x44, false};
    b0.chips[b0.n++] = (inv_chip_t){"bq25798", "BQ25798 charger", 0x6B, true};
    b0.chips[b0.n++] = (inv_chip_t){"tca9534", "TCA9534 expander", 0x20, true};
    b0.chips[b0.n++] = (inv_chip_t){"cbat", "BQ25798 battery", 0x6B, true};   /* same chip */

    char buf[3072];
    int n = inv_json(&b0, &b1, buf, sizeof(buf));
    assert(n > 0 && (size_t)n == strlen(buf));
    /* ack: sorted, unique, only the chips that are up */
    assert(strstr(buf, "\"bus0\":{\"sda\":43,\"scl\":44,\"ack\":[\"20\",\"46\",\"6B\"],"));
    assert(strstr(buf, "{\"id\":\"sht0\",\"a\":\"44\",\"n\":\"SHT41 outside\",\"ok\":false}"));
    assert(strstr(buf, "\"bus1\":null}") && buf[0] == '{' && buf[n - 1] == '}');

    /* bus1 wired, nothing found */
    b1.wired = true;
    b1.sda = 1;
    b1.scl = 2;
    b1.chips[b1.n++] = (inv_chip_t){"sht1", "SHT41 outside 2", 0x44, false};
    n = inv_json(&b0, &b1, buf, sizeof(buf));
    assert(strstr(buf, "\"bus1\":{\"sda\":1,\"scl\":2,\"ack\":[],\"chips\":[{\"id\":\"sht1\""));

    /* the change detector */
    uint32_t h1 = inv_hash(buf);
    b0.chips[1].ok = true;   /* the outside SHT41 shows up */
    n = inv_json(&b0, &b1, buf, sizeof(buf));
    assert(inv_hash(buf) != h1 && strstr(buf, "\"ack\":[\"20\",\"44\",\"46\",\"6B\"]"));

    /* full buses fit the 3 KB buffer the publisher uses */
    static inv_bus_t f0, f1;
    f0.wired = f1.wired = true;
    for (int i = 0; i < INV_CHIPS_MAX; i++) {
        f0.chips[f0.n++] = (inv_chip_t){"ina1x", "BMP3/280 (bus1) @0x77", (uint8_t)(0x40 + i), true};
        if (i < 6) f1.chips[f1.n++] = (inv_chip_t){"bmp1", "BMP3/280 (bus1)", 0x77, false};
    }
    n = inv_json(&f0, &f1, buf, sizeof(buf));
    assert(n > 0);
    /* too small: -1, never a cut object */
    assert(inv_json(&b0, &b1, buf, 40) == -1);

    printf("test_i2c_inventory: OK (32 chips: %d B)\n", n);
    return 0;
}
