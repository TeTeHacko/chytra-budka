/* sensors.c — the I²C sensor registry. See sensors.h.
 *
 * Single source of truth for every physical I²C device on the board. The
 * registry OWNS the driver instances (sht41/bmp388/ina226), each bound to a
 * bus via i2c_xport — so any sensor works on any bus.
 *
 * Three layers:
 *   - chip TYPES (cb_stype_t): a thin adapter over each driver — create,
 *     probe, ready, fresh read, cached channel value;
 *   - SLOTS (SLOTS[]): the fixed, historically named instances ("sht0",
 *     "bmp", "ina", …) with their stable HA obj ids and candidate addresses;
 *   - the registry (CB_SENSORS[]): the slots plus any extra chip of a slot's
 *     type found on bus0 at another of its addresses, appended at runtime.
 *
 * Binding and extras run under s_lock (telemetry task + the /i2c handler can
 * both probe); readers iterate the append-only array without it. */

#include "sensors.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "i2c_inventory_core.h"
#include "battery.h"
#include "bmp388.h"
#include "bq25798.h"
#include "camera.h"
#include "config.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "i2c_xport.h"
#include "ina226.h"
#include "mqtt.h"
#include "sht41.h"
#include "spl07.h"

static const char *TAG = "sensors";

/* ── chip types: adapters over the drivers ───────────────────────────── */
typedef struct cb_stype {
    const char *kind;
    void      *(*create)(cb_bus_t bus, uint8_t addr);  /* + initial probe */
    esp_err_t  (*probe)(void *d);
    bool       (*ready)(void *d);
    bool       (*read)(void *d);                       /* fresh read → cache */
    bool       (*get)(void *d, size_t ci, float *out); /* cached channel */
} cb_stype_t;

/* SHT4x */
static void *sht_create(cb_bus_t b, uint8_t a) { return sht41_create(b, a); }
static esp_err_t sht_probe(void *d) { return sht41_probe(d); }
static bool sht_ready(void *d) { return sht41_ready(d); }
static bool sht_read(void *d) { float t, rh; return sht41_read(d, &t, &rh) == ESP_OK; }
static bool sht_get(void *d, size_t ci, float *out) {
    float t, rh;
    if (!sht41_get_cached(d, &t, &rh)) return false;
    *out = ci == 0 ? t : rh;
    return true;
}
static const cb_stype_t T_SHT = {"sht", sht_create, sht_probe, sht_ready, sht_read, sht_get};

/* BMP388/390/280/BME280 (one driver, chip picked by ID) */
static void *bmp_create(cb_bus_t b, uint8_t a) { return bmp388_create(b, a); }
static esp_err_t bmp_probe(void *d) { return bmp388_probe(d); }
static bool bmp_ready(void *d) { return bmp388_ready(d); }
static bool bmp_read(void *d) { float t, p; return bmp388_read(d, &t, &p); }
static bool bmp_get(void *d, size_t ci, float *out) {
    float t, p;
    if (!bmp388_get_cached(d, &t, &p)) return false;
    *out = ci == 0 ? t : p;
    return true;
}
static const cb_stype_t T_BMP = {"bmp", bmp_create, bmp_probe, bmp_ready, bmp_read, bmp_get};

/* SPL07-003 (rev4's Tokmas "BMP388") */
static void *spl_create(cb_bus_t b, uint8_t a) { return spl07_create(b, a); }
static esp_err_t spl_probe(void *d) { return spl07_probe(d); }
static bool spl_ready(void *d) { return spl07_ready(d); }
static bool spl_read(void *d) { float t, p; return spl07_read(d, &t, &p); }
static bool spl_get(void *d, size_t ci, float *out) {
    float t, p;
    if (!spl07_get_cached(d, &t, &p)) return false;
    *out = ci == 0 ? t : p;
    return true;
}
static const cb_stype_t T_SPL = {"spl", spl_create, spl_probe, spl_ready, spl_read, spl_get};

/* BQ25798 charger (rev4) — owned by bq25798.c (board.c polls it on the
 * sensor tick); the registry only presents its ADC snapshot. Two types over
 * the one chip: "chg" = the solar input (same obj ids as the INA226, so
 * the solar dashboards keep working), "cbat" = battery current, system
 * rail, die temperature. drv is a dummy non-NULL token. */
static int s_chg_tok;
static void *chg_create(cb_bus_t b, uint8_t a) { (void)b; (void)a; return &s_chg_tok; }
static esp_err_t chg_probe(void *d) { (void)d; return bq25798_ready() ? ESP_OK : ESP_ERR_NOT_FOUND; }
static bool chg_ready(void *d) { (void)d; return bq25798_ready(); }
static bool chg_snap(bq_adc_t *a) {
    bool ok = false;
    return bq25798_snapshot(NULL, a, &ok) && ok;
}
static bool chg_read(void *d) { (void)d; bq_adc_t a; return chg_snap(&a); }
static bool chg_get(void *d, size_t ci, float *out) {
    (void)d;
    bq_adc_t a;
    if (!chg_snap(&a)) return false;
    if (ci != 0 && !bq_ch_ok(&a, BQ_CH_IBUS)) return false;   /* #211 per channel */
    float v = a.vbus_mv / 1000.0f, i = a.ibus_ma / 1000.0f;
    *out = ci == 0 ? v : ci == 1 ? i : v * i;
    return true;
}
static bool cbat_get(void *d, size_t ci, float *out) {
    (void)d;
    bq_adc_t a;
    if (!chg_snap(&a)) return false;
    if (!bq_ch_ok(&a, ci == 0 ? BQ_CH_IBAT : ci == 1 ? BQ_CH_VSYS : BQ_CH_TDIE))
        return false;   /* #211: that channel wasn't converted */
    *out = ci == 0 ? a.ibat_ma / 1000.0f : ci == 1 ? a.vsys_mv / 1000.0f : a.tdie_c;
    return true;
}
static const cb_stype_t T_CHG = {"chg", chg_create, chg_probe, chg_ready, chg_read, chg_get};
static const cb_stype_t T_CBAT = {"cbat", chg_create, chg_probe, chg_ready, chg_read, cbat_get};

/* INA226 */
static void *ina_create(cb_bus_t b, uint8_t a) { return ina226_create(b, a); }
static esp_err_t ina_probe(void *d) { return ina226_probe(d); }
static bool ina_ready(void *d) { return ina226_ready(d); }
static bool ina_read(void *d) { float v, i, p; return ina226_read(d, &v, &i, &p) == ESP_OK; }
static bool ina_get(void *d, size_t ci, float *out) {
    float v, i, p;
    if (!ina226_get_cached(d, &v, &i, &p)) return false;
    *out = ci == 0 ? v : ci == 1 ? i : p;
    return true;
}
static const cb_stype_t T_INA = {"ina", ina_create, ina_probe, ina_ready, ina_read, ina_get};

/* MAX17048 on bus0 — owned by battery.c (single gauge, SOC telemetry path);
 * the registry only displays it. drv is a dummy non-NULL token. */
static float s_bat_soc = NAN, s_bat_v = NAN;
static bool  s_bat_ok = false;
static void *bat_create(cb_bus_t b, uint8_t a) { (void)b; (void)a; (void)battery_init(); return (void *)&s_bat_ok; }
static esp_err_t bat_probe(void *d) { (void)d; return battery_ready() ? ESP_OK : battery_init(); }
static bool bat_ready(void *d) { (void)d; return battery_ready(); }
static bool bat_read(void *d) {
    (void)d;
    float s = battery_ready() ? battery_soc() : -1.0f, v = battery_ready() ? battery_vbat() : -1.0f;
    s_bat_ok = s >= 0 && v >= 0;
    if (s_bat_ok) { s_bat_soc = s; s_bat_v = v; }
    return s_bat_ok;
}
static bool bat_get(void *d, size_t ci, float *out) {
    (void)d;
    if (!s_bat_ok) return false;
    *out = ci == 0 ? s_bat_soc : s_bat_v;
    return true;
}
static const cb_stype_t T_BAT = {"bat", bat_create, bat_probe, bat_ready, bat_read, bat_get};

/* MAX17048 on bus1 — bit-bang "quarantine"/test gauge, raw registers, no
 * driver. */
static i2c_xport_t s_m1_x;
static float s_m1_soc = NAN, s_m1_v = NAN;
static bool  s_m1_ok = false;
static bool m1_reg(uint8_t reg, uint16_t *out) {
    uint8_t rx[2];
    for (int k = 0; k < 8; k++)
        if (i2c_xport_txrx(&s_m1_x, &reg, 1, rx, 2, 50) == ESP_OK) {
            *out = (uint16_t)((rx[0] << 8) | rx[1]);
            return true;
        }
    return false;
}
static void *m1_create(cb_bus_t b, uint8_t a) {
    return i2c_xport_open(&s_m1_x, b, a, 0, 0) == ESP_OK ? (void *)&s_m1_x : NULL;
}
/* No init step: a good VERSION + SOC/VCELL read IS presence. */
static bool m1_read(void *d) {
    (void)d;
    uint16_t ver, soc, vc;
    s_m1_ok = m1_reg(0x08, &ver) && (ver & 0xFFF0) == 0x0010 &&   /* genuine MAX17048 */
              m1_reg(0x04, &soc) && m1_reg(0x02, &vc);
    if (s_m1_ok) { s_m1_soc = (float)soc / 256.0f; s_m1_v = (float)vc * 78.125e-6f; }
    return s_m1_ok;
}
static esp_err_t m1_probe(void *d) { return m1_read(d) ? ESP_OK : ESP_ERR_NOT_FOUND; }
static bool m1_ready(void *d) { (void)d; return s_m1_ok; }
static bool m1_get(void *d, size_t ci, float *out) {
    (void)d;
    if (!s_m1_ok) return false;
    *out = ci == 0 ? s_m1_soc : s_m1_v;
    return true;
}
static const cb_stype_t T_MAX1 = {"max1", m1_create, m1_probe, m1_ready, m1_read, m1_get};

/* ── slots: fixed instances with STABLE obj ids ───────────────────────── */
typedef struct {
    const char *obj, *name, *dev_cla, *unit;
    int decimals;
} chan_tmpl_t;

typedef struct {
    const char *id, *label, *name;
    const cb_stype_t *type;
    cb_bus_t bus;
    const uint8_t *cand;
    size_t n_cand;
    bool mqtt, oled, extras;
    const chan_tmpl_t *chans;
    size_t n_chans;
} slot_t;

/* Candidate addresses, in priority order (the slot binds the first that
 * identifies). The INA226 range covers all 16 A0/A1 strappings. */
static const uint8_t A_SHT[] = {SHT41_ADDR, 0x45, 0x46};
static const uint8_t A_SHT_IN[] = {0x46};   /* rev4/garden on-board SHT40-CD1B */
static const uint8_t A_SPL[] = {SPL07_ADDR};
static const uint8_t A_CHG[] = {BQ25798_ADDR};
static const uint8_t A_BMP[] = {BMP388_ADDR, 0x76};
static const uint8_t A_INA[] = {0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47,
                                0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F};
static const uint8_t A_SHT_1[] = {SHT41_ADDR};
static const uint8_t A_BMP_1[] = {BMP388_ADDR};
static const uint8_t A_INA_1[] = {0x40};
static const uint8_t A_MAX[] = {MAX17048_ADDR};
/* The board battery: the MAX17048 gauge, or on rev4 the BQ25798 standing
 * in for it (battery.c falls back to the charger's VBAT). */
static const uint8_t A_BAT[] = {MAX17048_ADDR, BQ25798_ADDR};

/* obj ids ("temp"/"humidity", "temp_bmp"/"pressure", …) are STABLE topic/HA
 * suffixes. The on-board SHT41 is the "outside" sensor; the BMP is "inside". */
static const chan_tmpl_t C_SHT0[] = {
    {"temp",     "Temperature (outside)", "temperature", "°C", 1},
    {"humidity", "Humidity (outside)",    "humidity",    "%",  0},
};
static const chan_tmpl_t C_SHT1[] = {
    {"temp_ext",     "Temperature (ext)", "temperature", "°C", 1},
    {"humidity_ext", "Humidity (ext)",    "humidity",    "%",  0},
};
static const chan_tmpl_t C_SHT_IN[] = {
    {"temp_in",     "Temperature (inside)", "temperature", "°C", 1},
    {"humidity_in", "Humidity (inside)",    "humidity",    "%",  0},
};
static const chan_tmpl_t C_SPL[] = {
    {"temp_spl",     "Temperature (board)", "temperature", "°C",  1},
    {"pressure_spl", "Pressure (board)",    "pressure",    "hPa", 1},
};
static const chan_tmpl_t C_CHG[] = {
    {"solar_v", "Solar Voltage", "voltage", "V", 2},
    {"solar_i", "Solar Current", "current", "A", 3},
    {"solar_p", "Solar Power",   "power",   "W", 2},
};
static const chan_tmpl_t C_CBAT[] = {
    {"bat_i",     "Battery Current",     "current",     "A",  3},
    {"v_sys",     "System Voltage",      "voltage",     "V",  2},
    {"chg_tdie",  "Charger Temperature", "temperature", "°C", 0},
};
static const chan_tmpl_t C_BMP0[] = {
    {"temp_bmp", "Temperature (inside)", "temperature", "°C",  1},
    {"pressure", "Pressure",             "pressure",    "hPa", 0},
};
static const chan_tmpl_t C_BMP1[] = {
    {"temp_bmp1", "Temperature (bus1)", "temperature", "°C",  1},
    {"pressure1", "Pressure (bus1)",    "pressure",    "hPa", 0},
};
static const chan_tmpl_t C_BAT[] = {
    {"soc",   "Battery SOC",     "battery", "%", 0},
    {"v_bat", "Battery Voltage", "voltage", "V", 2},
};
static const chan_tmpl_t C_INA0[] = {
    {"solar_v", "Solar Voltage", "voltage", "V", 2},
    {"solar_i", "Solar Current", "current", "A", 4},
    {"solar_p", "Solar Power",   "power",   "W", 2},
};
static const chan_tmpl_t C_INA1[] = {
    {"solar_v1", "Solar Voltage (bus1)", "voltage", "V", 2},
    {"solar_i1", "Solar Current (bus1)", "current", "A", 4},
    {"solar_p1", "Solar Power (bus1)",   "power",   "W", 2},
};

#define N(a) (sizeof(a) / sizeof((a)[0]))
/* Bus1 slots are mqtt=false/oled=false bench diagnostics (except the ext SHT,
 * whose temp_ext/humidity_ext entities predate the registry). INA226 primary
 * is mqtt=false: it keeps its dedicated solar publish path. Order matters for
 * shared addresses: an SHT4x claims 0x44 before the INA226 sweep gets there. */
static const slot_t SLOTS[] = {
    /* rev4/garden: the inside SHT40 at 0x46 and the SPL07 at 0x76 bind
     * before the generic SHT4x / BMP slots so those never claim them (the
     * BMP388 driver's chip-id read on an SPL07 hits a data register). */
    {"shtin", "in",  "SHT40 inside",    &T_SHT,  CB_BUS0, A_SHT_IN, N(A_SHT_IN), true, true, false, C_SHT_IN, N(C_SHT_IN)},
    {"spl",  "brd",  "SPL07 (board)",   &T_SPL,  CB_BUS0, A_SPL,   N(A_SPL),   true,  true,  false, C_SPL,  N(C_SPL)},
    {"sht0", "out",  "SHT41 outside",   &T_SHT,  CB_BUS0, A_SHT,   N(A_SHT),   true,  true,  true,  C_SHT0, N(C_SHT0)},
    {"sht1", "ext",  "SHT41 (ext)",     &T_SHT,  CB_BUS1, A_SHT_1, N(A_SHT_1), true,  false, false, C_SHT1, N(C_SHT1)},
    {"bmp",  "in",   "BMP3/280 inside", &T_BMP,  CB_BUS0, A_BMP,   N(A_BMP),   true,  true,  true,  C_BMP0, N(C_BMP0)},
    {"bmp1", "in1",  "BMP3/280 (bus1)", &T_BMP,  CB_BUS1, A_BMP_1, N(A_BMP_1), false, false, false, C_BMP1, N(C_BMP1)},
    {"bat",  "bat",  "Battery (bus0)",  &T_BAT,  CB_BUS0, A_BAT,   N(A_BAT),   false, true,  false, C_BAT,  N(C_BAT)},
    {"ina",  "sol",  "INA226 (solar)",  &T_INA,  CB_BUS0, A_INA,   N(A_INA),   false, true,  true,  C_INA0, N(C_INA0)},
    {"ina1", "sol1", "INA226 (bus1)",   &T_INA,  CB_BUS1, A_INA_1, N(A_INA_1), false, false, false, C_INA1, N(C_INA1)},
    {"max1", "bat1", "MAX17048 (bus1)", &T_MAX1, CB_BUS1, A_MAX,   N(A_MAX),   false, false, false, C_BAT,  N(C_BAT)},
    /* chg: mqtt=false — main.cpp publishes it on the solar path when no
     * INA226 is fitted. */
    {"chg",  "chg",  "BQ25798 input",   &T_CHG,  CB_BUS0, A_CHG,   N(A_CHG),   false, true,  false, C_CHG,  N(C_CHG)},
    {"cbat", "cbat", "BQ25798 battery", &T_CBAT, CB_BUS0, A_CHG,   N(A_CHG),   true,  false, false, C_CBAT, N(C_CBAT)},
};

/* ── the registry ─────────────────────────────────────────────────────── */
cb_sensor_t CB_SENSORS[CB_SENSORS_MAX];
size_t CB_SENSORS_N = 0;
static SemaphoreHandle_t s_lock;

/* One driver instance per (type, bus, address), created the first time
 * something answers there and kept: drivers have no destroy, and a chip that
 * failed identification is simply re-probed through the same handle. */
typedef struct {
    const cb_stype_t *type;
    cb_bus_t bus;
    uint8_t addr;
    void *drv;
} drv_slot_t;
static drv_slot_t s_drv[40];
static size_t s_n_drv;

static void *drv_get(const cb_stype_t *t, cb_bus_t bus, uint8_t addr) {
    for (size_t i = 0; i < s_n_drv; i++)
        if (s_drv[i].type == t && s_drv[i].bus == bus && s_drv[i].addr == addr)
            return s_drv[i].drv;
    if (s_n_drv >= N(s_drv))
        return NULL;
    void *d = t->create(bus, addr);
    if (d)
        s_drv[s_n_drv++] = (drv_slot_t){t, bus, addr, d};
    return d;
}

static bool is_view(const cb_stype_t *t) { return t == &T_BAT || t == &T_CHG || t == &T_CBAT; }

/* Is (bus, addr) already held by a working instance of another kind? */
static bool claimed(cb_bus_t bus, uint8_t addr, const cb_sensor_t *self) {
    for (size_t i = 0; i < CB_SENSORS_N; i++) {
        const cb_sensor_t *s = &CB_SENSORS[i];
        /* The battery/charger views (bat, chg, cbat) present chips owned
         * by battery.c / bq25798.c and may share one address. */
        if (self && is_view(s->type) && is_view(self->type))
            continue;
        if (s != self && s->drv && s->bus == bus && s->addr == addr)
            return true;
    }
    return false;
}

/* Is a chip of type t at (bus, addr)? Cheap ACK gate first on bus0 (an
 * empty address costs a NACK, no driver, no allocation); bus1 bit-bang
 * probes false-ACK, so there the driver's own identification decides. */
static void *identify(const cb_stype_t *t, cb_bus_t bus, uint8_t addr) {
    if (bus == CB_BUS0) {
        /* Address-only probe: needs no device handle. */
        i2c_xport_t x = {.bus = bus, .addr = addr, .dev = NULL};
        if (!i2c_xport_probe(&x, 50) && !i2c_xport_probe(&x, 50))
            return NULL;
    } else if (app_config_pin_for_first("i2c1_sda") < 0 ||
               app_config_pin_for_first("i2c1_scl") < 0) {
        return NULL;   /* bus1 not wired on this board — nothing to look for */
    }
    void *d = drv_get(t, bus, addr);
    if (!d)
        return NULL;
    if (!t->ready(d) && t->probe(d) != ESP_OK)
        return NULL;
    return d;
}

static void fill_chans(cb_sensor_t *s, const slot_t *sl, int suffix_addr) {
    s->n_chans = sl->n_chans;
    for (size_t c = 0; c < sl->n_chans; c++) {
        const chan_tmpl_t *t = &sl->chans[c];
        cb_chan_t *ch = &s->chans[c];
        if (suffix_addr < 0) {
            snprintf(ch->obj, sizeof(ch->obj), "%s", t->obj);
            snprintf(ch->name, sizeof(ch->name), "%s", t->name);
        } else {
            snprintf(ch->obj, sizeof(ch->obj), "%s_%02x", t->obj, suffix_addr);
            snprintf(ch->name, sizeof(ch->name), "%s (0x%02x)", t->name, suffix_addr);
        }
        ch->dev_cla = t->dev_cla;
        ch->unit = t->unit;
        ch->decimals = t->decimals;
    }
}

static void append(const cb_sensor_t *s) {
    if (CB_SENSORS_N >= CB_SENSORS_MAX)
        return;
    CB_SENSORS[CB_SENSORS_N] = *s;
    /* Publish the entry before the count, so a lock-free reader that sees the
     * new N also sees a fully written entry. */
    __atomic_store_n(&CB_SENSORS_N, CB_SENSORS_N + 1, __ATOMIC_RELEASE);
}

/* Bind a not-yet-bound slot to the first candidate that identifies. */
static bool bind(cb_sensor_t *s) {
    for (size_t i = 0; i < s->n_cand; i++) {
        uint8_t a = s->cand[i];
        if (claimed(s->bus, a, s))
            continue;
        void *d = identify(s->type, s->bus, a);
        if (d) {
            s->addr = a;
            s->drv = d;
            return true;
        }
    }
    return false;
}

/* Further chips of a bound slot's type at its other bus0 candidates. Returns
 * how many were appended. */
static int find_extras(const slot_t *sl, const cb_sensor_t *primary) {
    int added = 0;
    for (size_t i = 0; i < sl->n_cand; i++) {
        uint8_t a = sl->cand[i];
        if (a == primary->addr || claimed(sl->bus, a, NULL))
            continue;
        void *d = identify(sl->type, sl->bus, a);
        if (!d)
            continue;
        cb_sensor_t e = {0};
        snprintf(e.id, sizeof(e.id), "%s%02x", sl->type->kind, a);
        snprintf(e.label, sizeof(e.label), "%.2s%02x", sl->label, a);
        snprintf(e.name, sizeof(e.name), "%s @0x%02x", sl->name, a);
        e.bus = sl->bus;
        e.addr = a;
        e.mqtt = true;   /* extras have no dedicated path — the registry publishes them */
        e.oled = false;  /* the OLED pages have a fixed layout */
        fill_chans(&e, sl, a);
        e.type = sl->type;
        e.drv = d;
        e.cand = NULL;
        e.n_cand = 0;
        append(&e);
        ESP_LOGI(TAG, "found another %s at bus%d 0x%02x → \"%s\"",
                 sl->type->kind, (int)sl->bus, a, e.id);
        added++;
    }
    return added;
}

void cb_sensors_init(void) {
    if (!s_lock)
        s_lock = xSemaphoreCreateRecursiveMutex();
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    if (CB_SENSORS_N == 0) {
        for (size_t i = 0; i < N(SLOTS); i++) {
            const slot_t *sl = &SLOTS[i];
            cb_sensor_t s = {0};
            snprintf(s.id, sizeof(s.id), "%s", sl->id);
            snprintf(s.label, sizeof(s.label), "%s", sl->label);
            snprintf(s.name, sizeof(s.name), "%s", sl->name);
            s.bus = sl->bus;
            s.addr = sl->cand[0];
            s.mqtt = sl->mqtt;
            s.oled = sl->oled;
            fill_chans(&s, sl, -1);
            s.type = sl->type;
            s.cand = sl->cand;
            s.n_cand = sl->n_cand;
            s.extras = sl->extras;
            /* rev4: R21 (IR string) is 5.3 mm from the SHT40 at 0x46. */
            s.ir_heat = sl->cand == A_SHT_IN;
            append(&s);
        }
    }
    for (size_t i = 0; i < N(SLOTS); i++)
        (void)bind(&CB_SENSORS[i]);
    for (size_t i = 0; i < N(SLOTS); i++)
        if (CB_SENSORS[i].extras && CB_SENSORS[i].drv)
            (void)find_extras(&SLOTS[i], &CB_SENSORS[i]);
    xSemaphoreGiveRecursive(s_lock);
}

static int64_t s_sweep_dl, s_rescan_us;

void cb_sensors_rescan(void) {
    s_rescan_us = esp_timer_get_time();
    s_sweep_dl = 0;   /* the next sensor tick sweeps */
}

void cb_sensors_retry_absent(void) {
    /* One throttle for the whole sweep (10 s — the main loop's sensor tick);
     * first call (deadline 0) fires immediately. Binds slots
     * still looking for their chip, re-probes bound chips a driver marked
     * absent after repeated failed reads (so an unplugged-and-back module
     * returns without a reboot), and looks for extra chips. An empty address
     * costs a NACK — no driver, no bus reset. */
    int64_t now = esp_timer_get_time();
    if (now < s_sweep_dl || !s_lock)
        return;
    /* #176: every 10 s for 2 min after boot / a rescan, then every 5 min —
     * absent slots are no longer poked every 10 s forever. */
    s_sweep_dl = now + (int64_t)inv_sweep_period_s((now - s_rescan_us) / 1000000) * 1000000LL;

    int added = 0;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < N(SLOTS); i++) {
        cb_sensor_t *s = &CB_SENSORS[i];
        if (!s->drv) {
            if (bind(s))
                ESP_LOGI(TAG, "%s found at bus%d 0x%02x", s->id, (int)s->bus, s->addr);
        } else if (!s->type->ready(s->drv) && s->type->probe(s->drv) == ESP_OK) {
            ESP_LOGI(TAG, "%s recovered on periodic re-probe", s->id);
        }
        if (s->extras && s->drv)
            added += find_extras(&SLOTS[i], s);
    }
    for (size_t i = N(SLOTS); i < CB_SENSORS_N; i++) {
        cb_sensor_t *s = &CB_SENSORS[i];
        if (!s->type->ready(s->drv) && s->type->probe(s->drv) == ESP_OK)
            ESP_LOGI(TAG, "%s recovered on periodic re-probe", s->id);
    }
    xSemaphoreGiveRecursive(s_lock);
    if (added)
        mqtt_publish_discovery();   /* new entities → HA picks them up */
}

bool cb_sensor_present(const cb_sensor_t *s) {
    return s && s->drv && s->type->ready(s->drv);
}

/* How long the IR resistor's heat lingers on the inside SHT40 after the
 * LEDs go dark (a capture lights them for ~1 s; the board's thermal mass
 * decays over tens of seconds). */
#define IR_HOLD_S 120

bool cb_chan_read(const cb_sensor_t *s, size_t ci, float *out) {
    if (!s || !s->drv || ci >= s->n_chans)
        return false;
    if (s->ir_heat && camera_ir_recent(IR_HOLD_S))
        return false;   /* warmed by the IR resistor — unavailable, not wrong */
    return s->type->get(s->drv, ci, out);
}

bool cb_sensor_read_ok(cb_sensor_t *s) {
    if (!s || !s_lock)
        return false;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    if (!s->drv)
        (void)bind(s);
    else if (!s->type->ready(s->drv))
        (void)s->type->probe(s->drv);
    bool ok = s->drv && s->type->ready(s->drv) && s->type->read(s->drv);
    xSemaphoreGiveRecursive(s_lock);
    return ok;
}

void cb_sensors_refresh(void) {
    for (size_t i = 0; i < CB_SENSORS_N; i++) {
        cb_sensor_t *s = &CB_SENSORS[i];
        if (s->ir_heat && camera_ir_recent(IR_HOLD_S))
            continue;
        if (cb_sensor_present(s))
            (void)s->type->read(s->drv);
    }
}

static cb_sensor_t *find_sensor(const char *id) {
    for (size_t i = 0; i < CB_SENSORS_N; i++)
        if (strcmp(CB_SENSORS[i].id, id) == 0)
            return &CB_SENSORS[i];
    return NULL;
}

void cb_sensor_refresh_one(const char *id) {
    cb_sensor_t *s = find_sensor(id);
    if (cb_sensor_present(s))
        (void)s->type->read(s->drv);
}

bool cb_sensor_ready(const char *id) {
    return cb_sensor_present(find_sensor(id));
}

bool cb_sensor_chan(const char *id, const char *obj, float *out) {
    const cb_sensor_t *s = find_sensor(id);
    if (!s)
        return false;
    for (size_t c = 0; c < s->n_chans; c++)
        if (strcmp(s->chans[c].obj, obj) == 0)
            return cb_chan_read(s, c, out);
    return false;
}

esp_err_t cb_sensor_probe(const char *id) {
    cb_sensor_t *s = find_sensor(id);
    if (!s || !s_lock)
        return ESP_ERR_NOT_FOUND;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t e;
    if (!s->drv)
        e = bind(s) ? ESP_OK : ESP_ERR_NOT_FOUND;
    else
        e = s->type->probe(s->drv);
    xSemaphoreGiveRecursive(s_lock);
    return e;
}
