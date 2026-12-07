/* pins.c — the pin layer: native pads + configured expanders. See pins.h,
 * pinio.h (the expander protocol, host-tested) and PINMAP_V2.md §3. */
#include "pins.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "app_main_exports.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i2c_xport.h"
#include "mqtt.h"
#include "pinio.h"
#include "power.h"
#include "i2c_bus.h"

static const char *TAG = "pins";

#define I2C_TMO_MS     50
#define RETRY_MAX_S    30
#define POLL_SLEEPY_MS 500   /* light-sleeping profiles, as PIR does */

extern void mqtt_pub_state(const char *topic, const char *value);
extern void mqtt_pub(const char *topic, const char *value);

/* TCA9534 CONFIG last written per expander, kept across an ESP reset (not
 * a power loss) — lets pinio.c prove the type without a write. */
#define RTC_MAGIC 0x50494E32u   /* "PIN2" */
static RTC_NOINIT_ATTR uint32_t s_rtc_magic;
static RTC_NOINIT_ATTR uint8_t  s_rtc_cfg[PM_XP_MAX + 1];

typedef struct {
    pio_xp_t    x;
    i2c_xport_t io;
    bool        open;
    bool        irq;
    int         retry_s;
    int64_t     next_try_us;
} xp_t;

/* The tables below are in PSRAM (EXT_RAM_BSS_ATTR, #95): ~1.2 KB that BLE-on
 * can't spare in internal DRAM. Only tasks touch them (no ISR; shutdown
 * handlers run with the cache on), so PSRAM is safe. */
EXT_RAM_BSS_ATTR static pm_map_t      s_map;
EXT_RAM_BSS_ATTR static pm_resolved_t s_res;
static bool          s_migrated;
EXT_RAM_BSS_ATTR static bool          s_inv[PM_SLOTS];
EXT_RAM_BSS_ATTR static xp_t          s_xp[PM_XP_MAX + 1];
static int           s_n_xp;          /* configured expanders */
static SemaphoreHandle_t s_lock;
EXT_RAM_BSS_ATTR static struct { pin_cb_t cb; void *arg; } s_cb[PM_SLOTS];
static bool          s_have_inputs;   /* any expander input mapped */

/* ── bus ops over i2c_xport (bus0) ────────────────────────────────────── */
static int b_probe(void *c, uint8_t a) {
    (void)a;
    return i2c_xport_probe((const i2c_xport_t *)c, I2C_TMO_MS) ? 0 : -1;
}
static int b_write(void *c, uint8_t a, const uint8_t *buf, size_t n) {
    (void)a;
    return i2c_xport_tx((const i2c_xport_t *)c, buf, n, I2C_TMO_MS) == ESP_OK ? 0 : -1;
}
static int b_read(void *c, uint8_t a, uint8_t *buf, size_t n) {
    (void)a;
    return i2c_xport_rx((const i2c_xport_t *)c, buf, n, I2C_TMO_MS) == ESP_OK ? 0 : -1;
}
static pio_bus_t bus_of(xp_t *e) { return (pio_bus_t){b_probe, b_write, b_read, &e->io}; }

static bool is_output_kind(pm_kind_t k) {
    return k == PK_PUMP || k == PK_CAPTURE_LED || k == PK_POWER || k == PK_CHG_CE;
}

/* Level a mapped output starts at: off, except a power rail, which starts
 * at its mode's level (power_boot_level) so an `on` rail never dips at boot
 * or on a hibernate wake (§10 "no rail changes on a deep-sleep wake"). */
static bool boot_on(int s) {
    return s_map.fn[s].kind == PK_POWER && power_boot_level(s_map.fn[s].ch);
}
static bool is_input_kind(pm_kind_t k) {
    return k == PK_REED || k == PK_PIR || k == PK_BUTTON || k == PK_LEVEL;
}

/* The level every mapped output starts at (boot) or returns to (safe-off).
 * Rails are set only at boot: safe-off (sleep entry, shutdown) leaves them to
 * power.c, so a rail an operator forced keeps its state through a restart. */
static void wanted_off(bool boot) {
    for (int s = 0; s < PM_SLOTS; s++) {
        if (!s_res.available[s] || !is_output_kind(s_map.fn[s].kind)) continue;
        if (!boot && s_map.fn[s].kind == PK_POWER) continue;
        /* #182: the charger gate starts off at boot (the BQ policy turns it
         * on at its first poll) but safe-off leaves it to bq25798.c, so a
         * hibernating board keeps charging from the panel. */
        if (!boot && s_map.fn[s].kind == PK_CHG_CE) continue;
        bool lvl = pio_level(boot && boot_on(s), s_inv[s]);
        int k = pm_slot_xp(s);
        if (k) {
            uint8_t bit = (uint8_t)(1u << pm_slot_xp_pin(s));
            s_xp[k].x.out = lvl ? (s_xp[k].x.out | bit) : (s_xp[k].x.out & ~bit);
        }
    }
}

static void native_off(bool hold) {
    for (int s = 0; s < PM_NATIVE_SLOTS; s++) {
        if (!s_res.available[s] || s_map.fn[s].kind != PK_PUMP) continue;
        gpio_num_t g = (gpio_num_t)pm_slot_gpio(s);
        gpio_hold_dis(g);
        gpio_set_level(g, pio_level(false, s_inv[s]));
        if (hold) gpio_hold_en(g);   /* stays off through deep sleep */
    }
}

/* One attempt at bringing expander k to its wanted state. Lock held. */
static void xp_attempt(int k) {
    xp_t *e = &s_xp[k];
    pio_bus_t b = bus_of(e);
    pio_state_t was = e->x.st;
    /* A mismatch (a definite answer, never a bus error) is final until a reboot: re-probing would latch a command
     * byte into a mis-declared PCF8574 again (its pins dip) on every retry. */
    if (e->x.st == XS_MISMATCH) return;
    if (e->x.st != XS_OK) (void)pio_probe(&e->x, &b);
    if (e->x.st == XS_OK && pio_apply(&e->x, &b) == 0) {
        s_rtc_cfg[k] = e->x.rtc_cfg;
        s_rtc_magic = RTC_MAGIC;
        e->retry_s = 0;
    }
    if (e->x.st != was) {
        static const char *const N[] = {"none", "unknown", "ok", "absent", "type-mismatch"};
        if (e->x.st == XS_OK)
            ESP_LOGI(TAG, "expander %d (0x%02x) ok — outputs at their safe state, unused pins "
                          "0x%02X parked LOW", k, e->x.addr,
                     (unsigned)(e->x.park_mask & (uint8_t)~e->x.in_mask));
        else
            ESP_LOGW(TAG, "expander %d (0x%02x): %s — its functions are unavailable%s", k,
                     e->x.addr, N[e->x.st],
                     e->x.st == XS_MISMATCH ? "; not driven (check xpK_type)" : "");
        pins_publish_state();
    }
}

static void notify_changes(int k, uint8_t old) {
    uint8_t now = s_xp[k].x.in, diff = (uint8_t)(old ^ now) & s_xp[k].x.in_mask;
    for (int p = 0; diff && p < PM_XP_PINS; p++) {
        if (!(diff & (1u << p))) continue;
        int s = PM_NATIVE_SLOTS + (k - 1) * PM_XP_PINS + p;
        if (s_cb[s].cb) s_cb[s].cb(s, (now >> p) & 1, s_cb[s].arg);
    }
}

static void xp_read(int k) {
    xp_t *e = &s_xp[k];
    pio_bus_t b = bus_of(e);
    uint8_t old = e->x.in;
    if (pio_read_inputs(&e->x, &b) == 0) notify_changes(k, old);
}

static void pins_task(void *arg) {
    (void)arg;
    int64_t next_poll = 0;
    for (;;) {
        int64_t now = esp_timer_get_time();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int k = 1; k <= PM_XP_MAX; k++) {
            xp_t *e = &s_xp[k];
            if (!e->open || e->x.st == XS_OK || now < e->next_try_us) continue;
            /* §3.5 rule 2: never give up — a pump latched on by the last
             * run would stay on. Backoff 1 s → 30 s. */
            xp_attempt(k);
            if (e->x.st != XS_OK) {
                e->retry_s = e->retry_s ? (e->retry_s * 2 > RETRY_MAX_S ? RETRY_MAX_S
                                                                        : e->retry_s * 2)
                                        : 1;
                e->next_try_us = now + (int64_t)e->retry_s * 1000000;
            }
        }
        if (s_have_inputs && now >= next_poll && !i2c_bus0_quiet()) {   /* #211 debug */
            int ms = app_profile_sleeps() ? POLL_SLEEPY_MS : app_config_get_int("xp_poll_ms");
            next_poll = now + (int64_t)ms * 1000;
            for (int k = 1; k <= PM_XP_MAX; k++)
                if (s_xp[k].open && s_xp[k].x.st == XS_OK && s_xp[k].x.in_mask && !s_xp[k].irq)
                    xp_read(k);
        }
        xSemaphoreGive(s_lock);
        vTaskDelay(pdMS_TO_TICKS(s_have_inputs ? 20 : 1000));
    }
}

static void shutdown_off(void) { pins_safe_off(); }

void pins_init(void) {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!app_config_pinmap(&s_map, &s_res, &s_migrated)) return;
    bool rtc_ok = s_rtc_magic == RTC_MAGIC;
    for (int s = 0; s < PM_SLOTS; s++) {
        char key[16], name[PM_SLOT_NAME_MAX];
        pm_slot_name(s, name);
        snprintf(key, sizeof(key), "pin_%s_inv", name);
        s_inv[s] = app_config_get_bool(key);
    }
    /* Native pumps: output, OFF, before anything else (§3.5 rule 1). */
    for (int s = 0; s < PM_NATIVE_SLOTS; s++) {
        if (!s_res.available[s] || s_map.fn[s].kind != PK_PUMP) continue;
        gpio_num_t g = (gpio_num_t)pm_slot_gpio(s);
        gpio_hold_dis(g);
        gpio_set_level(g, pio_level(false, s_inv[s]));
        /* INPUT_OUTPUT: the pad level reads back (/debug/pins, #87). */
        gpio_config_t c = {.pin_bit_mask = 1ULL << g, .mode = GPIO_MODE_INPUT_OUTPUT};
        gpio_config(&c);
        gpio_set_level(g, pio_level(false, s_inv[s]));
    }
    /* Native rails: straight to their mode's level. Level first, then
     * output, then release the deep-sleep hold, so a held `on` rail goes
     * from held-high to driven-high with no dip (power_before_sleep). */
    for (int s = 0; s < PM_NATIVE_SLOTS; s++) {
        if (!s_res.available[s] || s_map.fn[s].kind != PK_POWER) continue;
        gpio_num_t g = (gpio_num_t)pm_slot_gpio(s);
        gpio_set_level(g, pio_level(boot_on(s), s_inv[s]));
        /* INPUT_OUTPUT: the pad level reads back (state/power "lvl"). */
        gpio_config_t c = {.pin_bit_mask = 1ULL << g, .mode = GPIO_MODE_INPUT_OUTPUT};
        gpio_config(&c);
        gpio_set_level(g, pio_level(boot_on(s), s_inv[s]));
        gpio_hold_dis(g);
    }
    /* Expanders: configured only — xp1_type = none (every classic board)
     * never touches an expander address. */
    for (int k = 1; k <= PM_XP_MAX; k++) {
        char key[12];
        snprintf(key, sizeof(key), "xp%d_type", k);
        pm_xp_type_t t = (pm_xp_type_t)app_config_get_int(key);
        if (t == XP_NONE) continue;
        xp_t *e = &s_xp[k];
        e->x.type = t;
        snprintf(key, sizeof(key), "xp%d_addr", k);
        e->x.addr = (uint8_t)app_config_get_int(key);
        snprintf(key, sizeof(key), "xp%d_irq", k);
        e->irq = app_config_get_bool(key);
        e->x.st = XS_UNKNOWN;
        e->x.rtc_valid = rtc_ok;
        e->x.rtc_cfg = s_rtc_cfg[k];
        for (int p = 0; p < PM_XP_PINS; p++) {
            int s = PM_NATIVE_SLOTS + (k - 1) * PM_XP_PINS + p;
            if (!s_res.available[s]) continue;
            if (is_output_kind(s_map.fn[s].kind)) e->x.out_mask |= (uint8_t)(1u << p);
            if (is_input_kind(s_map.fn[s].kind)) e->x.in_mask |= (uint8_t)(1u << p);
        }
        /* #226: a TCA9534 pin nothing is mapped on would float (no pull-ups):
         * drive it LOW. Only on an expander the map uses at all (below), and
         * never a pin with a function — available or not. */
        if (t == XP_TCA9534) {
            for (int p = 0; p < PM_XP_PINS; p++) {
                int s = PM_NATIVE_SLOTS + (k - 1) * PM_XP_PINS + p;
                if (s_map.fn[s].kind == PK_NONE) e->x.park_mask |= (uint8_t)(1u << p);
            }
        }
        if (!e->x.out_mask && !e->x.in_mask) {
            /* Configured but nothing mapped on it: nothing to drive, so the
             * chip is left alone (not opened, never written). The pin layer
             * is the only driver of an expander (F3, #85). */
            ESP_LOGI(TAG, "expander %d (0x%02x): nothing mapped — not driven", k, e->x.addr);
            continue;
        }
        if (e->x.in_mask) s_have_inputs = true;
        if (i2c_xport_open(&e->io, CB_BUS0, e->x.addr, 100000, 0) == ESP_OK) {
            e->open = true;
            s_n_xp++;
        } else {
            ESP_LOGE(TAG, "expander %d: bus0 not available", k);
        }
    }
    wanted_off(true);
    /* First attempt now, synchronously: on a healthy board the pumps are
     * off before camera/SD start. A missing expander costs one NACK; the
     * task retries it, so MQTT/mark-valid are never held up (R5). */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 1; k <= PM_XP_MAX; k++)
        if (s_xp[k].open) xp_attempt(k);
    xSemaphoreGive(s_lock);
    esp_register_shutdown_handler(shutdown_off);
    if (s_n_xp && xTaskCreatePinnedToCore(pins_task, "pins", 3072, NULL, 4, NULL, 0) != pdPASS)
        ESP_LOGE(TAG, "task create failed — expanders not retried/polled");
    ESP_LOGI(TAG, "pin layer up: %d expander(s), map %s", s_n_xp,
             s_migrated ? "v2" : "v2 (migration marker not stored)");
}

int pins_find(pm_kind_t kind, int ch) { return pm_find(&s_map, &s_res, kind, ch); }

size_t pins_slots_for(pm_kind_t kind, int *slots, size_t max) {
    size_t n = 0;
    int cap = pm_kind_cap(kind);
    for (int ch = cap ? 1 : 0; ch <= cap && n < max; ch++) {
        int s = pm_find(&s_map, &s_res, kind, ch);
        if (s >= 0) slots[n++] = s;
    }
    return n;
}

void pins_slot_fn(int s, char *out, size_t cap) {
    char fn[PM_FN_MAX] = "none";
    if (s >= 0 && s < PM_SLOTS) pm_format_fn(s_map.fn[s], fn);
    snprintf(out, cap, "%s", fn);
}

int pins_slot_rail(int s) {
    if (s < 0 || s >= PM_SLOTS || !s_res.available[s]) return 0;
    return s_map.pwr[s];
}

esp_err_t pin_out(int s, bool on) {
    if (s < 0 || s >= PM_SLOTS || !s_res.available[s]) return ESP_ERR_INVALID_ARG;
    bool lvl = pio_level(on, s_inv[s]);
    if (pm_slot_is_native(s)) {
        gpio_num_t g = (gpio_num_t)pm_slot_gpio(s);
        gpio_hold_dis(g);
        return gpio_set_level(g, lvl);
    }
    int k = pm_slot_xp(s);
    xp_t *e = &s_xp[k];
    uint8_t bit = (uint8_t)(1u << pm_slot_xp_pin(s));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    e->x.out = lvl ? (e->x.out | bit) : (e->x.out & ~bit);
    pio_bus_t b = bus_of(e);
    int r = e->x.st == XS_OK ? pio_apply(&e->x, &b) : -1;
    xSemaphoreGive(s_lock);
    return r == 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

/* An expander slot's level read from the chip NOW (its input register), not
 * the cached copy: on a TCA9534 the input register follows the pin even when
 * it is an output, so this proves what the pin really does (#87-style
 * electrical check for x-slots, /debug/pins). -1 = not an available expander
 * slot or the read failed. */
int pin_in_fresh(int s) {
    if (s < 0 || s >= PM_SLOTS || pm_slot_is_native(s)) return -1;
    int k = pm_slot_xp(s);
    xp_t *e = &s_xp[k];
    /* a parked pin (#226) reads back too: HIL proves it is held LOW */
    bool parked = e->open && (e->x.park_mask & (uint8_t)~e->x.in_mask &
                              (uint8_t)(1u << pm_slot_xp_pin(s)));
    if (!s_res.available[s] && !parked) return -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int lvl = -1;
    if (e->x.st == XS_OK) {
        pio_bus_t b = bus_of(e);
        if (pio_read_inputs(&e->x, &b) == 0) lvl = (e->x.in >> pm_slot_xp_pin(s)) & 1;
    }
    xSemaphoreGive(s_lock);
    return lvl;
}

int pin_in(int s) {
    if (s < 0 || s >= PM_SLOTS || !s_res.available[s]) return -1;
    if (pm_slot_is_native(s)) return gpio_get_level((gpio_num_t)pm_slot_gpio(s));
    xp_t *e = &s_xp[pm_slot_xp(s)];
    if (e->x.st != XS_OK) return -1;
    return (e->x.in >> pm_slot_xp_pin(s)) & 1;   /* cached: no bus traffic */
}

esp_err_t pin_on_change(int s, pin_cb_t cb, void *arg) {
    if (s < 0 || s >= PM_SLOTS || pm_slot_is_native(s)) return ESP_ERR_NOT_SUPPORTED;
    s_cb[s].cb = cb;
    s_cb[s].arg = arg;
    return ESP_OK;
}

void pins_safe_off(void) {
    native_off(true);
    if (!s_lock) return;
    /* Bounded wait: this also runs from the shutdown handler. */
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) return;
    wanted_off(false);
    for (int k = 1; k <= PM_XP_MAX; k++) {
        xp_t *e = &s_xp[k];
        if (!e->open || e->x.st != XS_OK || !e->x.out_mask) continue;
        pio_bus_t b = bus_of(e);
        if (pio_apply(&e->x, &b) != 0)
            ESP_LOGE(TAG, "expander %d: safe-off write FAILED", k);
    }
    xSemaphoreGive(s_lock);
}

void pins_tick(void) {
    if (!s_n_xp) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 1; k <= PM_XP_MAX; k++) {
        xp_t *e = &s_xp[k];
        if (!e->open || e->x.st != XS_OK) continue;
        pio_bus_t b = bus_of(e);
        uint8_t old = e->x.in;
        int r = pio_heal(&e->x, &b);
        if (r == 1) {
            ESP_LOGW(TAG, "expander %d (0x%02x) lost its state (reset?) — re-applied", k,
                     e->x.addr);
            s_rtc_cfg[k] = e->x.rtc_cfg;
        }
        if (r >= 0) notify_changes(k, old);
        if (e->x.st != XS_OK) pins_publish_state();
    }
    xSemaphoreGive(s_lock);
}

void pins_irq(void) {
    if (!s_n_xp) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 1; k <= PM_XP_MAX; k++)
        if (s_xp[k].open && s_xp[k].irq && s_xp[k].x.st == XS_OK) xp_read(k);
    xSemaphoreGive(s_lock);
}

bool pins_row(int s, pins_row_t *out) {
    if (s < 0 || s >= PM_SLOTS || s_map.fn[s].kind == PK_NONE) return false;
    pm_slot_name(s, out->slot);
    pm_format_fn(s_map.fn[s], out->fn);
    out->inv = s_inv[s];
    out->pwr = s_map.pwr[s];
    out->ok = s_res.available[s];
    out->warn = s_res.warn[s];
    return true;
}

bool pins_xp_row(int k, pins_xp_row_t *out) {
    static const char *const XST[] = {"none", "unknown", "ok", "absent", "type-mismatch"};
    static const char *const XTY[] = {"none", "tca9534", "pcf8574", "pcf8574a"};
    if (k < 1 || k > PM_XP_MAX || s_xp[k].x.type == XP_NONE) return false;
    out->k = k;
    out->type = XTY[s_xp[k].x.type];
    out->addr = s_xp[k].x.addr;
    out->st = s_xp[k].open ? XST[s_xp[k].x.st] : "unused";
    return true;
}

unsigned pins_map_warn(void) { return s_res.map_warn; }

/* diag/inputs (not retained), on cmd/inputs: the physical level of every
 * mapped input right now (native pads read live, expander inputs from the
 * cache, native pads with their IO config under "io") plus the XIAO BOOT key, so a bring-up can check a button, PIR,
 * reed or the shared IRQ without a meter or the web login (#163 item 2). */
void pins_publish_inputs(void) {
    if (!mqtt_is_connected()) return;
    char buf[1024];
    size_t n = (size_t)snprintf(buf, sizeof(buf), "{\"boot\":%d,\"slots\":[",
                                gpio_get_level(GPIO_NUM_0));
    bool first = true;
    for (int s = 0; s < PM_SLOTS && n < sizeof(buf); s++) {
        pm_kind_t k = s_map.fn[s].kind;
        if (!is_input_kind(k) && k != PK_IRQ) continue;
        char name[PM_SLOT_NAME_MAX], fn[PM_FN_MAX];
        pm_slot_name(s, name);
        pm_format_fn(s_map.fn[s], fn);
        n += (size_t)snprintf(buf + n, sizeof(buf) - n, "%s{\"s\":\"%s\",\"fn\":\"%s\",\"lvl\":%d",
                              first ? "" : ",", name, fn, pin_in(s));
        /* Native pad: how the IO MUX / GPIO matrix has it configured right
         * now, so a pad that stops following its button (#170: board #2's
         * d4 read 1 while pressed until a reboot) shows what changed it. */
        gpio_io_config_t io;
        if (n < sizeof(buf) && pm_slot_is_native(s) &&
            gpio_get_io_config((gpio_num_t)pm_slot_gpio(s), &io) == ESP_OK)
            n += (size_t)snprintf(buf + n, sizeof(buf) - n,
                                  ",\"io\":{\"ie\":%u,\"oe\":%u,\"pu\":%u,\"pd\":%u,\"od\":%u,"
                                  "\"fun\":%u,\"sig\":%u,\"slp\":%u}",
                                  io.ie, io.oe, io.pu, io.pd, io.od, io.fun_sel, io.sig_out,
                                  io.slp_sel);
        if (n < sizeof(buf)) n += (size_t)snprintf(buf + n, sizeof(buf) - n, "}");
        first = false;
    }
    if (n < sizeof(buf)) n += (size_t)snprintf(buf + n, sizeof(buf) - n, "]}");
    if (n >= sizeof(buf)) {
        ESP_LOGE(TAG, "diag/inputs: buffer too small");
        return;
    }
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/diag/inputs", mqtt_topic_base());
    mqtt_pub(topic, buf);
}

void pins_publish_state(void) {
    if (!mqtt_is_connected()) return;
    const size_t cap = 4096;
    char *buf = malloc(cap);
    if (!buf) return;
    static const char *const XST[] = {"none", "unknown", "ok", "absent", "type-mismatch"};
    static const char *const XTY[] = {"none", "tca9534", "pcf8574", "pcf8574a"};
    size_t n = (size_t)snprintf(buf, cap, "{\"v\":2,\"migrated\":%s,\"slots\":[",
                                s_migrated ? "true" : "false");
    bool first = true;
    for (int s = 0; s < PM_SLOTS && n < cap; s++) {
        if (s_map.fn[s].kind == PK_NONE) continue;
        char name[PM_SLOT_NAME_MAX], fn[PM_FN_MAX];
        pm_slot_name(s, name);
        pm_format_fn(s_map.fn[s], fn);
        n += snprintf(buf + n, cap - n,
                      "%s{\"s\":\"%s\",\"fn\":\"%s\",\"inv\":%d,\"pwr\":%d,\"ok\":%s,\"w\":%u}",
                      first ? "" : ",", name, fn, s_inv[s], s_map.pwr[s],
                      s_res.available[s] ? "true" : "false", s_res.warn[s]);
        first = false;
    }
    if (n < cap) n += snprintf(buf + n, cap - n, "],\"xp\":[");
    first = true;
    for (int k = 1; k <= PM_XP_MAX && n < cap; k++) {
        if (s_xp[k].x.type == XP_NONE) continue;
        /* park: the unmapped pins held LOW (#226), 0 when not driven */
        n += snprintf(buf + n, cap - n,
                      "%s{\"k\":%d,\"type\":\"%s\",\"addr\":%u,\"st\":\"%s\",\"park\":%u}",
                      first ? "" : ",", k, XTY[s_xp[k].x.type], s_xp[k].x.addr,
                      s_xp[k].open ? XST[s_xp[k].x.st] : "unused",
                      s_xp[k].open ? (unsigned)(s_xp[k].x.park_mask & (uint8_t)~s_xp[k].x.in_mask)
                                   : 0u);
        first = false;
    }
    if (n < cap) n += snprintf(buf + n, cap - n, "],\"w\":%u}", s_res.map_warn);
    if (n < cap) {
        char topic[96];
        snprintf(topic, sizeof(topic), "%s/state/pins", mqtt_topic_base());
        mqtt_pub_state(topic, buf);
    } else {
        ESP_LOGE(TAG, "state/pins: %u B buffer too small", (unsigned)cap);
    }
    free(buf);
}
