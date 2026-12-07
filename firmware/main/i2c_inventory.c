/* i2c_inventory.c — retained <id>/diag/i2c: which I²C chips are there (#176).
 *
 * Built from driver state only (no bus traffic): the sensor registry slots
 * and their auto-found extras, plus the board chips the registry doesn't own
 * (OLED, TCA9534 expander, SC16IS740 radio bridge). Published retained on the
 * first connect, on every reconnect and whenever the content changes
 * (checked on the 10 s sensor tick); cmd/i2c_rescan re-sweeps and re-sends.
 * Payload format: i2c_inventory_core.h. */

#include "i2c_inventory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "i2c_bus.h"
#include "i2c_inventory_core.h"
#include "mqtt.h"
#include "oled.h"
#include "pinmap.h"
#include "pins.h"
#include "sc16is740.h"
#include "sensors.h"

static uint32_t s_last_hash, s_last_seq;
static bool s_force;

static void add(inv_bus_t *b, const char *id, const char *name, unsigned addr, bool ok) {
    if (b->n >= INV_CHIPS_MAX)
        return;
    b->chips[b->n++] = (inv_chip_t){id, name, (uint8_t)addr, ok};
}

static void build(inv_bus_t *b0, inv_bus_t *b1) {
    memset(b0, 0, sizeof(*b0));
    memset(b1, 0, sizeof(*b1));
    i2c_bus0_pins(&b0->sda, &b0->scl);
    b0->wired = b0->sda >= 0;
    b1->sda = app_config_pin_for_first("i2c1_sda");
    b1->scl = app_config_pin_for_first("i2c1_scl");
    b1->wired = b1->sda >= 0 && b1->scl >= 0;
    for (size_t i = 0; i < CB_SENSORS_N; i++) {
        const cb_sensor_t *s = &CB_SENSORS[i];
        inv_bus_t *b = s->bus == CB_BUS1 ? b1 : b0;
        if (b->wired)
            add(b, s->id, s->name, s->addr, cb_sensor_present(s));
    }
    if (b0->wired) {
        add(b0, "oled", "SSD1306 OLED", 0x3C, oled_present());
        for (int k = 1; k <= PM_XP_MAX; k++) {   /* expanders */
            pins_xp_row_t x;
            if (pins_xp_row(k, &x))
                add(b0, x.type, "GPIO expander", x.addr, strcmp(x.st, "ok") == 0);
        }
        int board = app_config_board();
        if (app_board_is_rev4(board) || sc16is740_ready())
            add(b0, "sc16is740", "SC16IS740 radio bridge", 0x48, sc16is740_ready());
    }
}

void i2c_inventory_force(void) { s_force = true; }

void i2c_inventory_tick(void) {
    if (!mqtt_is_connected())
        return;
    static inv_bus_t b0, b1;   /* ~1 KB each: not on the main stack */
    build(&b0, &b1);
    char *buf = malloc(3072);
    if (!buf)
        return;
    int n = inv_json(&b0, &b1, buf, 3072);
    if (n > 0) {
        uint32_t h = inv_hash(buf), seq = mqtt_connect_seq();
        if (s_force || h != s_last_hash || seq != s_last_seq) {
            char topic[80];
            snprintf(topic, sizeof(topic), "%s/diag/i2c", mqtt_topic_base());
            if (mqtt_pub_state_ok(topic, buf)) {
                s_last_hash = h;
                s_last_seq = seq;
                s_force = false;
            }
        }
    }
    free(buf);
}
