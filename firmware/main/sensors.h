/* sensors.h — generic I²C sensor registry.
 *
 * One table of sensors → channels drives ALL outputs uniformly: MQTT
 * telemetry, Home Assistant discovery, the HTML UI, and the OLED.
 *
 * Auto-discovery: each chip type lists every address it can strap to (SHT4x
 * 0x44–0x46, BMP3xx/BMP280 0x77/0x76, INA226 0x40–0x4F). A fixed slot binds
 * to the first candidate where the chip passes identification (chip ID /
 * MFR ID / CRC — an address ACK alone never counts); further chips of the
 * same type on bus0 are appended as extra instances with the address as a
 * suffix ("bmp76", obj "pressure_76"). So a second BMP with its ADDR pads
 * bridged just shows up — no code change. Adding a new chip TYPE = a driver
 * + an adapter in sensors.c.
 *
 * Scope: physical I²C measurement sensors only (SHT41×N, BMP388, …).
 * System/diagnostic metrics (RSSI, heap, MCU temp, SOC, solar) keep their
 * existing dedicated paths — they aren't "a sensor on a bus".
 *
 * HA entity ids (the `obj` field) are STABLE — they double as the MQTT
 * state-topic suffix and the discovery object_id, so existing dashboards
 * keep working. The fixed slots keep their historic ids whichever candidate
 * address they bind to. Never rename an `obj` in use; add new ones instead.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "i2c_xport.h"   /* cb_bus_t lives here now (shared with the drivers) */

#ifdef __cplusplus
extern "C" {
#endif

#define CB_CHAN_MAX    3    /* channels per sensor (INA226: V, I, P) */
#define CB_SENSORS_MAX 24   /* registry capacity incl. auto-found extras */

typedef struct {
    char obj[24];         /* HA object_id + state-topic suffix (STABLE) */
    char name[40];        /* HA friendly name */
    const char *dev_cla;  /* HA device_class, or NULL */
    const char *unit;     /* unit string: "°C", "%", "hPa" */
    int decimals;         /* publish/display precision */
} cb_chan_t;

struct cb_stype;          /* chip type (driver adapter) — private to sensors.c */

typedef struct {
    char        id[8];       /* short stable id: "sht0","bmp","ina", extras "bmp76" */
    char        label[6];    /* short OLED label: "out","in","sol" */
    char        name[32];    /* friendly UI name: "SHT41 outside" */
    cb_bus_t    bus;         /* which I²C bus the instance lives on */
    uint8_t     addr;        /* 7-bit I²C address (the bound one once found) */
    bool        mqtt;        /* publish to MQTT/HA?  false = diagnostic-only
                              * (battery + INA226 primary have their own
                              * presentation), but still listed in /sensors,
                              * /i2c and the HTML. */
    bool        oled;        /* show on the bench OLED? */
    cb_chan_t   chans[CB_CHAN_MAX];
    size_t      n_chans;
    /* private — sensors.c only */
    const struct cb_stype *type;
    void       *drv;          /* driver instance once bound, else NULL */
    const uint8_t *cand;      /* candidate addresses, in priority order */
    size_t      n_cand;
    bool        extras;       /* auto-add further chips of this type (bus0) */
    bool        ir_heat;      /* sits next to the IR LED resistor: no readings
                               * while IR is lit and IR_HOLD_S after */
} cb_sensor_t;

/* The registry. Append-only: the fixed slots are filled by cb_sensors_init(),
 * extra chips found later are appended — entries never move or disappear, so
 * other tasks may iterate [0, CB_SENSORS_N) without a lock. */
extern cb_sensor_t CB_SENSORS[CB_SENSORS_MAX];
extern size_t CB_SENSORS_N;

/* Cached value of channel ci. False if unavailable (sensor absent / not
 * bound / no good reading). Never touches the bus. */
bool cb_chan_read(const cb_sensor_t *s, size_t ci, float *out);

/* Cached "chip found and initialised" state. Never touches the bus. */
bool cb_sensor_present(const cb_sensor_t *s);

/* Sweep absent slots often again for 2 min (cmd/i2c_rescan, a cfg change);
 * after that the sweep backs off to every 5 min (#176). */
void cb_sensors_rescan(void);

/* HONEST fresh check for /i2c and /sensors: (re)probes a chip that isn't up
 * and does a real read. Touches the bus. */
bool cb_sensor_read_ok(cb_sensor_t *s);

/* Create + probe every instance in the registry. Call once at boot, after
 * the I²C buses can come up. Replaces the per-driver *_init() calls; the
 * registry owns the instances and their bus binding from here on. */
void cb_sensors_init(void);

/* Bind slots still looking for their chip, re-probe instances that aren't
 * ready (hot-plug / transient-flaky recovery) and look for extra chips.
 * Throttled to once per 10 s; called from the main loop's sensor tick. */
void cb_sensors_retry_absent(void);

/* Refresh every present sensor's cache (one I²C read per sensor). Call this
 * from the single telemetry owner; the HTML UI and OLED only read caches so
 * they never add concurrent bus traffic. */
void cb_sensors_refresh(void);

/* Refresh just one sensor's cache by id (diagnostic endpoints that want a
 * fresh read of a single sensor without sweeping the whole registry). */
void cb_sensor_refresh_one(const char *id);

/* Readiness of one sensor by id ("sht0","sht1","bmp","ina",…). False for an
 * unknown id or a sensor with no present() probe. */
bool cb_sensor_ready(const char *id);

/* Cached value of one channel, addressed by sensor id + channel obj
 * ("sht0"+"temp", "ina"+"solar_v", …). False if the sensor/channel is
 * unknown or has no fresh reading. Never touches the bus. */
bool cb_sensor_chan(const char *id, const char *obj, float *out);

/* Force a (re)probe of one instance by id, ignoring the retry throttle.
 * Used by the bus1 diagnostic endpoint to recover a just-wired sensor.
 * ESP_ERR_NOT_FOUND for an unknown id. */
esp_err_t cb_sensor_probe(const char *id);

#ifdef __cplusplus
}
#endif
