/* app_config.c — schema-driven, NVS-backed runtime config.
 *
 * Each schema entry has a stable string key (≤ 14 chars to fit in NVS),
 * a type, default, optional min/max for numbers, a friendly HA name and
 * icon. Cached values live in a parallel runtime array indexed by entry.
 *
 * NVS namespace: "cb_cfg".
 *
 * Topics (per-device, rooted at device_id()):
 *   <device_id>/state/cfg/<key>   retained, current value as text
 *   <device_id>/cmd/cfg/<key>     subscribed; payload = new value text
 *   <device_id>/cmd/reboot        subscribed; payload ignored
 *
 * Discovery (per entry):
 *   homeassistant/<comp>/<device_id>/cfg_<key>/config
 *   <comp> = number | switch ; reboot is published as a one-shot button. */
#include "app_config.h"
#include "bq25798_regs.h"
#include "log_ring.h"
#include "sensors.h"
#include "power.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "device_id.h"
#include "i18n.h"
#include "knob_desc.h"
#include "driver/rtc_io.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mqtt.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "esp_attr.h"
#include "nvs_flash.h"
#include "pinmap.h"
#include "pinmap_guard.h"
#include "text_util.h"

static const char *TAG = "cfg";

#define NS  "cb_cfg"

typedef enum { T_FLOAT, T_INT, T_BOOL, T_STR } cfg_type_t;

/* ---- Pin map v2 (PINMAP_V2.md, #84) --------------------------------------
 *
 * One TEXT knob per slot, `pin_<slot>` = "kind[.N]" — slots d0..d10 are the
 * XIAO pads, x10..x47 the pins of expanders 1..4 — plus `pin_<slot>_inv`
 * (active-low) and `pin_<slot>_pwr` (the rail feeding it, 0 = none). The
 * model (kinds, channels, traits, validation, the v1 migration) lives in
 * pinmap.c and is host-tested; this file owns the knobs, their NVS side and
 * the resolved boot snapshot that app_config_pins_for() serves. A pin change
 * applies at the next reboot, as before. The v1 int knobs `pin_dN_fn` are
 * read once for the migration and never deleted (rollback-safe, §8). */

/* "pin_<slot><sfx>" → slot, else -1. sfx "" = the function knob itself. */
static int pin_knob_slot(const char *key, const char *sfx) {
    if (strncmp(key, "pin_", 4) != 0) return -1;
    const char *s = key + 4;
    size_t n = strcspn(s, "_");
    if (n == 0 || n >= PM_SLOT_NAME_MAX || strcmp(s + n, sfx) != 0) return -1;
    char name[PM_SLOT_NAME_MAX];
    memcpy(name, s, n);
    name[n] = 0;
    return pm_slot_from_name(name);
}

/* "xpK_<what>" → K (1..PM_XP_MAX), else 0. */
/* "pwrN_mode" → N (1..8), else 0. */
static int pwr_knob(const char *key) {
    if (strncmp(key, "pwr", 3) != 0 || key[3] < '1' || key[3] > '8' ||
        strcmp(key + 4, "_mode") != 0)
        return 0;
    return key[3] - '0';
}

/* "soil3_dry" / "pump2_on" → 3 / 2 for the given prefix: a digit 1..4 right
 * after it, then '_'. 0 otherwise (soil_poll_s, pump_max_s, …). */
static int chan_knob(const char *key, const char *prefix) {
    size_t n = strlen(prefix);
    if (strncmp(key, prefix, n) != 0 || key[n] < '1' || key[n] > '4' || key[n + 1] != '_')
        return 0;
    return key[n] - '0';
}

static int xp_knob(const char *key, const char *what) {
    if (key[0] != 'x' || key[1] != 'p' || key[2] < '1' || key[2] > '0' + PM_XP_MAX ||
        key[3] != '_')
        return 0;
    return strcmp(key + 4, what) == 0 ? key[2] - '0' : 0;
}

typedef struct {
    const char *key;       /* short, lowercase, snake_case */
    cfg_type_t  type;
    float       min, max, step;  /* numbers only */
    const char *unit;            /* HA unit_of_meas, optional */
    const char *name;            /* HA friendly name */
    const char *icon;            /* mdi: */
    union {
        float       f;
        int32_t     i;
        bool        b;
        const char *s;   /* T_STR: canonical text */
    } def;
} cfg_entry_t;

/* ---- SCHEMA ----------------------------------------------------------- */
/* Add new keys here. Keep `key` ≤ 15 ASCII chars for NVS — the hard
 * limit is `NVS_KEY_NAME_MAX_SIZE - 1 = 15` (IDF nvs.h). Anything longer
 * makes every `nvs_set_*` return `ESP_ERR_NVS_KEY_TOO_LONG`, the setter
 * leaves the cache untouched, the retained state echo is not published,
 * and the HA toggle silently snaps back. There's a runtime guard at the
 * bottom of `app_config_init` that logs `ESP_LOGE` for any over-limit
 * entry — caught on the first dev boot before it ships. */
static const cfg_entry_t SCHEMA[] = {
    /* Master VAD enable. When OFF, audio_pump_triggered keeps reading
     * frames (for /mic.wav + RMS telemetry) but never fires the burst
     * branch — no MQTT triggered event, no photo, no audio relay
     * stream. Threshold-based "set vad_thr_dbfs really high" hack is
     * inferior because schema clamps to -20 dBFS and loud noises still
     * leak through. This flag is the clean off-switch. */
    { "vad_enabled",  T_BOOL, 0, 0, 0, NULL,
      "VAD enabled", "mdi:waveform",
      .def = { .b = true } },
    { "vad_thr_dbfs", T_FLOAT, -80, -20, 1, "dBFS",
      "VAD threshold", "mdi:waveform",
      .def = { .f = -45.0f } },
    { "vad_burst_ms", T_INT, 1000, 120000, 1000, "ms",
      "VAD burst duration", "mdi:timer-sand",
      .def = { .i = 30000 } },
    { "vad_rearm_ms", T_INT, 0, 60000, 500, "ms",
      "VAD rearm time", "mdi:timer-refresh",
      .def = { .i = 5000 } },
    /* Power profile — the single power-management selector. One ladder
     * (most→least power) replaces the old mode_override + pm_lightsleep +
     * a deep-sleep bool. Each tier bundles activity + sleep depth + cadence;
     * `auto` walks the SOC ladder (never self-hibernates unless soc_hib_en>0).
     * Encoded as int enum (matches POWER_PROFILE_LABELS / HA select options):
     *   0 = auto       (SOC ladder picks max…sentinel)
     *   1 = max        (stream + capture, no sleep)        — most power
     *   2 = active     (VAD burst + motion capture, no sleep)
     *   3 = eco        (motion capture, audio off, light-sleep)
     *   4 = sentinel   (sensors only, audio off, light-sleep)
     *   5 = hibernate  (deep-sleep duty cycle, UNREACHABLE) — least power
     * Sleeping tiers (eco/sentinel/hibernate) force audio OFF — the mic's
     * continuous I2S holds cb_pm's NO_LIGHT_SLEEP lock, so sleep can't
     * engage while audio runs. Field default 0 (auto). */
    { "power_profile", T_INT, 0, 5, 1, NULL,
      "Power profile", "mdi:cog-transfer",
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS   /* bench (debug build) default */
      .def = { .i = 2 } },
#else
      .def = { .i = 0 } },
#endif
    /* Per-tier telemetry cadence (read LIVE in telemetry_period_for_profile):
     *   max               → tlm_max_s (60 s, the chatty live tier)
     *   active / eco       → tlm_mid_s (300 s)
     *   sentinel           → tlm_low_s (900 s, survival heartbeat)
     *   hibernate          → ds_sleep_s (one publish per wake)
     * NVS keys ≤9 chars. */
    { "tlm_max_s",    T_INT, 10, 600, 5, "s",
      "Telemetry period (max)", "mdi:timer-outline",
      .def = { .i = 60 } },
    { "tlm_mid_s",    T_INT, 30, 3600, 30, "s",
      "Telemetry period (active/eco)", "mdi:timer-outline",
      .def = { .i = 300 } },
    { "tlm_low_s",    T_INT, 60, 7200, 30, "s",
      "Telemetry period (sentinel)", "mdi:timer-outline",
      .def = { .i = 900 } },
    /* Audio active-hours window (local wall clock). Gates audio_begin/end in
     * the audio-running modes (Continuous/Triggered) so a solar unit listens
     * only during bird-active hours and goes silent (real power saving — the
     * only lever that moves the flat ~1.1 W baseline; see POWER.md) overnight.
     *   on_h == off_h  => window DISABLED → always-on audio (the default, so a
     *                     fielded unit's behaviour is unchanged after OTA).
     *   on_h <  off_h  => same-day window  (e.g. 5..21).
     *   on_h >  off_h  => wraps midnight   (e.g. 22..6, nocturnal).
     * Read LIVE each 1 Hz tick in main.cpp apply_power_state() — no apply hook.
     * Safe mode never runs audio regardless of the window. */
    { "audio_on_h",   T_INT, 0, 23, 1, "h",
      "Audio active from (hour)", "mdi:weather-sunset-up",
      .def = { .i = 0 } },
    { "audio_off_h",  T_INT, 0, 23, 1, "h",
      "Audio active until (hour)", "mdi:weather-sunset-down",
      .def = { .i = 0 } },
    /* Light-sleep is no longer a standalone knob — it's a pure function of the
     * power_profile tier (eco/sentinel engage it; max/active never; hibernate is
     * deep sleep). apply_power_state() calls cb_pm_set_lightsleep(eco||sentinel).
     * This removes the old "only works in Safe" coupling and the crash-loop risk
     * (light-sleep + audio): sleeping tiers force audio OFF by definition. */
    /* WiFi STA listen interval — how many AP beacon intervals the modem may doze
     * before waking to check for buffered downlink. Applied to wcfg.sta.listen_interval
     * in wifi_mgr; only takes EFFECT under WIFI_PS_MAX_MODEM, i.e. Safe mode (other
     * modes use MIN_MODEM/NONE and ignore it). Higher = deeper doze = lower power but
     * higher downlink latency — and this is an OTA-only fleet, so too high delays
     * cmd/ota + cmd/cfg delivery. Default 3 = IDF default = today's behaviour (the
     * wifi log line "li: 3"). Applied at connect, so a change takes effect on the next
     * reconnect/reboot, not live. The lone un-built lever flagged in POWER.md
     * for pushing a solar unit below ~0.40 W; bump per-unit only after measuring the
     * latency trade. NVS key 14 chars. */
    { "wifi_listen_iv", T_INT, 1, 10, 1, NULL,
      "WiFi listen interval", "mdi:wifi-cog",
      .def = { .i = 3 } },
    /* Battery-SOC % enter-thresholds for the `auto` power ladder. Read LIVE in
     * main.cpp profile_tick() (next 1 Hz tick), so an operator can retune battery
     * behaviour in the field without a reflash. Only ENTER thresholds are exposed;
     * profile_tick() derives each leave-threshold by subtracting the boundary's
     * default hysteresis gap (max −10, act −7, eco −6), so the FSM's tested
     * hysteresis is preserved when knobs sit at defaults. Keep en values ordered
     * (max_en > act_en > eco_en > hib_en). */
    { "soc_max_en",   T_INT, 0, 100, 1, "%",
      "SOC enter Max", "mdi:battery-high",
      .def = { .i = 65 } },
    { "soc_act_en",   T_INT, 0, 100, 1, "%",
      "SOC enter Active", "mdi:battery-medium",
      .def = { .i = 45 } },
    { "soc_eco_en",   T_INT, 0, 100, 1, "%",
      "SOC enter Eco", "mdi:battery-low",
      .def = { .i = 28 } },
    /* Survival floor: when >0, `auto` may descend below Sentinel into Hibernate
     * (deep sleep, UNREACHABLE) at this SOC. 0 = auto NEVER self-hibernates —
     * hibernate stays a deliberate manual power_profile choice. */
    { "soc_hib_en",   T_INT, 0, 100, 1, "%",
      "SOC enter Hibernate (0=off)", "mdi:battery-alert",
      .def = { .i = 0 } },
    /* ---- Hibernate (deep-sleep duty cycle) — active only when the resolved
     * profile is `hibernate`. All read LIVE by cb_ds at the loop tail. ---- */
    /* Periodic RTC-timer wake interval (the check-in cadence). Also the
     * effective telemetry cadence in hibernate (one publish per wake). */
    { "ds_sleep_s",   T_INT, 60, 86400, 60, "s",
      "Hibernate wake interval", "mdi:timer-sand",
      .def = { .i = 900 } },
    /* Max awake-window for a TIMER wake before forced re-sleep. Floor 20 s
     * acknowledges the ~8–15 s boot→WiFi→MQTT cost. */
    { "ds_wake_s",    T_INT, 20, 600, 5, "s",
      "Hibernate wake window", "mdi:timer-outline",
      .def = { .i = 45 } },
    /* On a PIR wake, stay awake until this long after the LAST motion edge
     * (burst coverage), then re-sleep. Re-extended by each fresh edge. */
    { "ds_pir_win_s", T_INT, 10, 300, 5, "s",
      "Hibernate PIR active window", "mdi:motion-sensor",
      .def = { .i = 60 } },
    /* Snap a photo on a PIR wake (camera-present boards only). */
    { "ds_pir_photo", T_BOOL, 0, 0, 0, NULL,
      "Hibernate photo on PIR", "mdi:camera",
      .def = { .b = true } },
    /* Check OTA on a wake only if this many HOURS elapsed since the last
     * check (RTC-persisted). 0 = never check OTA while hibernating. */
    { "ds_ota_every", T_INT, 0, 168, 1, "h",
      "Hibernate OTA check every", "mdi:cloud-download",
      .def = { .i = 24 } },
    /* Post-publish MQTT-drain cap before deep sleep — exits early when the
     * client outbox empties; this is the upper bound. */
    { "ds_settle_ms", T_INT, 200, 10000, 100, "ms",
      "Hibernate MQTT settle", "mdi:timer-cog",
      .def = { .i = 1500 } },
    /* OTA battery safety gate: OTA is allowed only when SOC ≥ this. 0 disables
     * the gate. Bypassed on external/USB power (battery_on_external_power()), so
     * the mains/USB field board always OTAs. Guards against a brownout mid-flash
     * on a battery unit. Read by ota.c on both the background poll + DS on-wake
     * check. */
    { "ota_min_soc",  T_INT, 0, 100, 5, "%",
      "OTA min battery SOC", "mdi:battery-charging-50",
      .def = { .i = 50 } },
    { "cam_enabled",  T_BOOL, 0, 0, 0, NULL,
      "Camera enabled", "mdi:camera",
      .def = { .b = true } },
    /* Bench OLED on/off — a manual power switch for the status panel. OFF
     * blanks the SSD1306 (charge-pump + display off) and stops the refresh
     * task flushing (also frees the shared bus0 the required SHT41 uses); if a
     * GPIO is mapped to "oled_pwr" in the pin map it also cuts the panel's VCC
     * (true power-down via a MOSFET). Read LIVE by oled_task — no apply hook.
     * Field board has no panel → pure no-op. Not a meaningful field watt lever
     * (~20 mA, <1 % of the ~1.1 W baseline); a bench convenience. Default ON so
     * fielded units' behaviour is unchanged after OTA. */
    { "oled_enabled", T_BOOL, 0, 0, 0, NULL,
      "OLED display", "mdi:monitor",
      .def = { .b = true } },
    /* OLED screensaver (burn-in protection): blank the panel after this many
     * seconds without a button press, wake on the next press (that press only
     * wakes — it doesn't also change the page). -1 = auto: 300 s when an external
     * "button" pin is mapped, otherwise never (BOOT alone may be unreachable in
     * an enclosure). 0 = never. Reset-hold, OTA progress, the logo flap and the
     * WiFi-onboarding QR hold the timer. No-op without a panel. */
    { "oled_sleep_s", T_INT, -1, 3600, 1, "s",
      "OLED screensaver", "mdi:monitor-off",
      .def = { .i = -1 } },
    /* OLED orientation (#166): "0" = as the bench panel is mounted, "180" =
     * upside down (rev4 board #2). Two SSD1306 command bytes, applied LIVE by
     * oled_task (no reboot, no redraw cost). Stored as the label index 0/1.
     * No portrait: the controller can't rotate 90° (see #166). */
    { "oled_rot", T_INT, 0, 1, 1, NULL,
      "OLED rotation", "mdi:screen-rotation",
      .def = { .i = 0 } },
    /* Timelapse interval in minutes. 0 = off (default). Main loop ticks
     * once per second, schedules the next shot N minutes after the
     * previous one, and fires camera_capture_event("timelapse") which
     * publishes through the same path as PIR/VAD/cmd_photo (so the HA
     * archiver picks it up automatically). Live — changing the value
     * resets the cadence. Range covers 1 min up to 24 h. NVS key is
     * `tlapse_min` (≤14 chars, NVS limit); HA slug stays "timelapse
     * interval" via the friendly name. */
    { "tlapse_min", T_INT, 0, 1440, 1, "min",
      "Timelapse interval", "mdi:camera-timer",
      .def = { .i = 0 } },
    { "pir_enabled",  T_BOOL, 0, 0, 0, NULL,
      "PIR enabled", "mdi:motion-sensor",
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS   /* bench (debug build) default */
      .def = { .b = false } },
#else
      .def = { .b = true } },
#endif
    /* Reed switch on REED_PIN (D0) — optional door/lid contact. Default
     * OFF: at boot the GPIO is left in its post-bootloader state and no
     * polling task is started. Live-tunable via MQTT — flipping ON
     * arms the GPIO + spawns the poll task + publishes initial
     * state/reed; flipping OFF asks the task to exit on its next 20 ms
     * tick. No reboot required. See reed_apply_config in reed.c. */
    { "reed_enabled", T_BOOL, 0, 0, 0, NULL,
      "Reed switch enabled", "mdi:magnet",
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS   /* bench (debug build) default */
      .def = { .b = true } },
#else
      .def = { .b = false } },
#endif
    /* Total debounce window. The poll task samples GPIO every 20 ms and
     * counts how many consecutive samples disagree with the current
     * debounced state; transition is accepted only after
     * `reed_db_ms / 20` such samples. Lower = snappier (down to
     * 20 ms ≈ 1 sample); higher = more tolerant of EMI on long lid
     * harnesses (different installs differ). Default 100 ms killed the
     * field unit's spurious 39-count storm. Live — change takes effect
     * on the next sample, no reboot. NVS key short-form (10 chars) —
     * the more readable `reed_debounce_ms` was 16 chars and silently
     * failed every nvs_set on the HA toggle. */
    { "reed_db_ms", T_INT, 20, 2000, 20, "ms",
      "Reed debounce", "mdi:timer-sand",
      .def = { .i = 100 } },
    /* Grove Ultrasonic Ranger on the "sonar" pin function (sonar.c).
     * Default OFF — like reed_enabled, the flag is the operator's "it
     * is physically wired" statement (an unplugged SIG just times out,
     * but there's no point running the poll task). Live-toggle via
     * sonar_apply_config; the poll period is read live each cycle.
     * The knob is the STEADY-STATE (MQTT/HA) cadence only — while the
     * OLED ENV page is on-screen the task self-boosts to ~2 Hz for a
     * live panel readout (oled_env_page_visible), so there's no need
     * to keep this short for debugging. */
    /* diag/log depth (#177): 1 errors, 2 + warnings, 3 + info (production
     * builds also need cmd/log "*=info": info is dropped before the hook). */
    { "log_ring_level", T_INT, 1, 3, 1, NULL,
      "Remote log level", "mdi:text-box-search-outline",
      .def = { .i = 2 } },
    { "sonar_enabled", T_BOOL, 0, 0, 0, NULL,
      "Ultrasonic ranger enabled", "mdi:signal-distance-variant",
      .def = { .b = false } },
    { "sonar_poll_s", T_INT, 1, 3600, 1, "s",
      "Ultrasonic poll period", "mdi:timer-outline",
      .def = { .i = 60 } },
    /* Proximity photo trigger: a valid reading dropping below this
     * fires camera_request_event("sonar") — same capture path/gating
     * as PIR, and event/photo carries trigger:"sonar" for HA. 0 = off.
     * Hysteresis on the far side (+10 %, min 10 cm) so a target parked
     * AT the threshold triggers once, not per sample. While armed the
     * task samples continuously at ~2 Hz (detection latency must not
     * hang off sonar_poll_s, which then only caps MQTT). */
    { "sonar_trig_cm", T_INT, 0, 400, 1, "cm",
      "Ultrasonic photo trigger (0=off)", "mdi:camera-burst",
      .def = { .i = 0 } },
    /* "Nothing in range" split. With no real target these modules emit
     * a fixed-width artifact pulse that decodes as a constant fake
     * distance (~60–80 cm observed on the bench at 3V3) — point the
     * sensor into free space, read the artifact off the ENV page, set
     * this just below it. Valid readings at/above then report as
     * clear: OLED "inf", MQTT the 999 sentinel. 0 = off (raw readings
     * pass through). */
    { "sonar_clear_cm", T_INT, 0, 500, 1, "cm",
      "Ultrasonic clear threshold (0=off)", "mdi:signal-distance-variant",
      .def = { .i = 0 } },
    /* Grove Soil Moisture on the "soil" pin function (soil.c). Analog
     * probe — no presence detection is possible on a floating ADC pin,
     * so the enable IS the wiring statement. Own poll task like the
     * sonar, with the same OLED ENV-page ~2 Hz self-boost — this knob
     * is the steady-state MQTT/HA cadence only. dry/wet are the
     * two-point calibration in raw mV: dry air ≈ 0–100 mV, saturated
     * ≈ 1500–2500 mV at 3V3 (short the probe prongs, read the mV off
     * the ENV page / soil_mv entity, copy into soil1_wet — live). */
    { "soil_enabled", T_BOOL, 0, 0, 0, NULL,
      "Soil moisture enabled", "mdi:sprout",
      .def = { .b = false } },
    { "soil_poll_s", T_INT, 1, 3600, 1, "s",
      "Soil poll period", "mdi:timer-outline",
      .def = { .i = 60 } },
    /* Per-channel soil calibration soil1..4 (PINMAP_V2 §4.4, #86): channel N
     * is the pad mapped to soil.N. Two-point, in the PROBE's mV (a port in
     * 5 V mode is scaled back up by soilN_5v): probe in dry air → copy the
     * published mV into soilN_dry; probe in wet soil → into soilN_wet. Both
     * must be written before pump.N waters (defaults don't count).
     * soilN_5v: the garden port's 5 V divider jumper (10k/13k), which the
     * firmware cannot see. Published only while soil.N is mapped. */
#define SOIL_KNOBS(N)                                                            \
    { "soil" N "_dry", T_INT, 0, 6000, 10, "mV", "Soil " N " calibration (dry)",  \
      "mdi:water-minus", .def = { .i = 50 } },                                   \
    { "soil" N "_wet", T_INT, 0, 6000, 10, "mV", "Soil " N " calibration (wet)",  \
      "mdi:water-plus", .def = { .i = 1800 } },                                  \
    { "soil" N "_5v", T_BOOL, 0, 0, 0, NULL, "Soil " N " port in 5 V mode",       \
      "mdi:flash", .def = { .b = false } },
    SOIL_KNOBS("1") SOIL_KNOBS("2") SOIL_KNOBS("3") SOIL_KNOBS("4")
#undef SOIL_KNOBS
    /* Below this a probe gives "no reading" and never waters: an unplugged
     * Grove port reads ~0 V through its 1 M pull-down, a bone-dry fork too. */
    { "soil_min_mv", T_INT, 0, 1000, 10, "mV",
      "Soil no-reading floor", "mdi:water-off", .def = { .i = 50 } },
    /* Garden pumps (pump.c). pump.N waters the plant on soil.N; level.N (or
     * level.1) guards it. pump_max_s is the hard cap on ANY single run
     * (manual cmd/pump included). pumpN_on / pumpN_off: auto-watering starts
     * below `on` % and doses until `off` % (0 = no automation for that pump);
     * one pump_dose_s dose per pump_gap_min. Three doses in a row without the
     * moisture rising lock that pump out until cmd/pump {"unlock":N}.
     * pump_max_on: pumps allowed on at once — the garden's input diode is
     * sized for one; above 1 the map warns (the pump task runs one at a
     * time regardless). */
    { "pump_max_s", T_INT, 1, 600, 1, "s",
      "Pump max run time", "mdi:timer-alert", .def = { .i = 60 } },
    { "pump_dose_s", T_INT, 1, 600, 1, "s",
      "Pump auto dose", "mdi:water-pump", .def = { .i = 10 } },
    { "pump_gap_min", T_INT, 10, 1440, 10, "min",
      "Pump min gap between doses", "mdi:timer-sand", .def = { .i = 60 } },
    { "pump_max_on", T_INT, 1, 4, 1, NULL,
      "Pumps on at once (max)", "mdi:water-pump", .def = { .i = 1 } },
#define PUMP_KNOBS(N)                                                            \
    { "pump" N "_on", T_INT, 0, 100, 1, "%", "Pump " N " starts below (0=off)",  \
      "mdi:water-percent", .def = { .i = 0 } },                                  \
    { "pump" N "_off", T_INT, 0, 100, 1, "%", "Pump " N " stops at",             \
      "mdi:water-percent", .def = { .i = 0 } },
    PUMP_KNOBS("1") PUMP_KNOBS("2") PUMP_KNOBS("3") PUMP_KNOBS("4")
#undef PUMP_KNOBS
    /* Garden water level (level.N pads; excitation = the rail on the level
     * slot, demand). OFF = not wired → pumps don't check it. Water (or a
     * closed float switch) reads above level_thr_mv; below = empty → no
     * pumping. One threshold for every level channel. */
    { "level_enabled", T_BOOL, 0, 0, 0, NULL,
      "Water level sensor", "mdi:waves-arrow-up", .def = { .b = false } },
    { "level_thr_mv", T_INT, 50, 3000, 50, "mV",
      "Water level threshold", "mdi:waves", .def = { .i = 1000 } },
    /* rev4 BQ25798 charge current. TI's power-on default is 1 A; set it to
     * what the fitted cell(s) take — ~0.5 C for one 18650, more for 1S2P. */
    { "bq_ichg_ma", T_INT, 50, 3000, 50, "mA",
      "Charge current", "mdi:battery-charging", .def = { .i = 1000 } },
    /* rev4 charging kill switch (#171): OFF holds EN_CHG off at once and
     * across reboots, whatever the cell detection decides. The first cell
     * test's remote brake (#57 comment 4211). */
    { "bq_chg_allow", T_BOOL, 0, 0, 0, NULL,
      "Charging allowed", "mdi:battery-charging-outline", .def = { .b = BQ_CHG_ALLOW_DEFAULT } },
    /* rev4: hibernate below this cell voltage (BQ25798 VBAT). Only while a
     * cell is present AND no input powers the board — on a 5 V supply
     * without a cell VBAT means nothing. 3.5 V: the XIAO's input PMOS drops
     * ~0.25 V at WiFi peaks (REV4_PORT.md §3). */
    { "bat_cut_mv", T_INT, 3000, 3900, 50, "mV",
      "Battery cut-off (hibernate)", "mdi:battery-alert", .def = { .i = 3500 } },
    /* Answer mDNS as cb-<id>.local (#152): for a network without local DNS.
     * Off: a task, memory and multicast wake-ups for nothing at home. */
    { "mdns_enabled", T_BOOL, 0, 0, 0, NULL,
      "mDNS (cb-ID.local)", "mdi:dns", .def = { .b = false } },
    /* rev4: the cut-off lets go only once the cell is back above this (#183).
     * Meshtastic's 3.8 V: a rested cell bounces 50–100 mV, so a release just
     * above the cut would wake under load and cut again. Never below
     * bat_cut_mv + 150 mV, whatever this says (lowbat_core.h). */
    { "bat_wake_mv", T_INT, 3300, 4200, 50, "mV",
      "Battery cut-off release", "mdi:battery-arrow-up", .def = { .i = 3800 } },
    /* INA226 shunt resistor, read live on every measurement (ina226.c).
     * Default = the LaskaKit module (R010, 8 A); the common purple
     * breakouts carry R100 → 100. Wrong value = current/power off by the
     * ratio, bus voltage unaffected. */
    { "ina_shunt_mohm", T_INT, 1, 1000, 1, "mOhm",
      "INA226 shunt resistor", "mdi:resistor",
      .def = { .i = 10 } },
    { "cam_rotate_180", T_BOOL, 0, 0, 0, NULL,
      "Camera 180° rotation", "mdi:rotate-360",
      .def = { .b = false } },
    /* Sensor profile knobs. Two independent profiles: "cam_*" for still
     * captures (camera_capture_event) and "mjpg_*" for the live MJPEG
     * stream. MJPEG handler swaps to stream profile on entry and restores
     * capture profile on every exit path. No mid-stream toggling — if
     * VAD/PIR fires during a stream that capture comes out at stream
     * quality, and event/photo JSON publishes the actual (framesize,
     * quality) so dashboards can correlate.
     *
     * framesize maps directly to the esp_camera framesize_t enum AS
     * BUNDLED IN THIS BUILD (managed_components/.../driver/include/sensor.h).
     * NOTE: that enum has extra 128X128 (idx 2) and 320X320 (idx 7) entries
     * vs the "classic" enum, so every index >=10 is +3 from the old tables.
     * The useful 4:3 / 16:9 range here:
     *   10=VGA  640x480  (4:3)
     *   11=SVGA 800x600  (4:3)
     *   12=XGA  1024x768 (4:3)
     *   13=HD   1280x720 (16:9)   <- NOT 4:3
     *   14=SXGA 1280x1024(5:4)
     *   15=UXGA 1600x1200(4:3)    <- largest 4:3 the OV3660 does well
     * (values 0-9 are sub-VGA; verified against the field "captured
     * 1280x720" log, which is exactly idx 13 = HD.)
     * Cap is 15 so the still + stream profiles can both be set to a
     * matching 4:3 (e.g. stills 15 UXGA + stream 12 XGA).
     *
     * quality is libjpeg-style "lower = better, larger". Sensor accepts
     * 1-63 but <4 is unstable on OV3660 and >32 looks worse than just
     * dropping resolution. */
    /* Defaults below come from the 2026-05-26 HIL sweep — OV3660 visual
     * quality is nearly flat across jpeg_quality 8..28. Stills are UXGA
     * (1600×1200, idx 15) for the largest 4:3 the OV3660 does cleanly;
     * at that resolution q=8 frames (~150-300 KB) routinely overflow the
     * 160 KB MQTT image buffer (mqtt.c MQTT_OUT_BUFFER_SIZE) → rejected
     * shots. Since the sweep showed quality is flat in this range, q=12
     * keeps the full UXGA frame comfortably under 160 KB with no visible
     * quality loss vs q=8. For MJPEG we picked 1024×768 (XGA, idx 12,
     * 4:3 — matches the stills aspect) q=28 as the Pareto winner of
     * sqrt(sharp) × fps under a 5 Mbps stream budget. See
     * firmware/tests/hil/test_jpeg_sweep.py and the README note for the
     * full methodology. */
    { "cam_framesize",  T_INT, 0, 15, 1, NULL,
      "Camera framesize (stills)", "mdi:image-size-select-large",
      .def = { .i = 15 } },    /* 1600×1200 (UXGA, 4:3) */
    { "cam_quality",    T_INT, 4, 32, 1, NULL,
      "Camera JPEG quality (stills)", "mdi:quality-high",
      .def = { .i = 12 } },    /* fits UXGA frame under 160 KB MQTT cap; quality flat vs q=8 */
    { "mjpg_framesize", T_INT, 0, 15, 1, NULL,
      "MJPEG framesize (stream)", "mdi:video-image",
      .def = { .i = 12 } },    /* 1024×768 (XGA, 4:3 — matches stills 4:3) */
    { "mjpg_quality",   T_INT, 4, 32, 1, NULL,
      "MJPEG JPEG quality (stream)", "mdi:quality-medium",
      .def = { .i = 28 } },    /* high q number = small frame, good fps */
    /* Operator-tunable OV3660 image levels — applied live via
     * camera_apply_tuning() on cmd/cfg (no reflash). Ranges match the
     * esp32-camera sensor API; defaults = the former hard-coded neutral
     * values, so a board that never touches these behaves exactly as before. */
    { "cam_brightness", T_INT, -2, 2, 1, NULL,
      "Camera brightness", "mdi:brightness-6",
      .def = { .i = 0 } },
    { "cam_contrast",   T_INT, -2, 2, 1, NULL,
      "Camera contrast", "mdi:contrast-box",
      .def = { .i = 0 } },
    { "cam_saturation", T_INT, -2, 2, 1, NULL,
      "Camera saturation", "mdi:palette",
      .def = { .i = 0 } },
    { "cam_sharpness",  T_INT, -2, 2, 1, NULL,
      "Camera sharpness", "mdi:image-filter-center-focus",
      .def = { .i = 0 } },
    { "cam_ae_level",   T_INT, -2, 2, 1, NULL,
      "Camera exposure compensation", "mdi:brightness-percent",
      .def = { .i = 0 } },
    { "cam_wb_mode",    T_INT, 0, 4, 1, NULL,
      "Camera white balance (0 auto / 1 sun / 2 cloud / 3 office / 4 home)",
      "mdi:white-balance-sunny",
      .def = { .i = 0 } },
    { "cam_special_fx", T_INT, 0, 6, 1, NULL,
      "Camera effect (0 none / 2 grayscale / 6 sepia)",
      "mdi:image-filter-black-white",
      .def = { .i = 0 } },
    /* Default 4 = 32x. The OV3660 factory table ships ~15.5x; camera_apply_tuning
     * now writes the REAL ceiling (the esp32-camera helper was broken — see
     * camera.c), so this knob finally bites. 32x gives the AGC headroom to climb
     * through dusk so ir_agc_thresh (8x) is reachable and the gain reads as a
     * usable light signal; IR fires before it gets noisy, so field image quality
     * is unaffected. Lower it (e.g. 3 = 16x) if dusk frames look too grainy. */
    { "cam_gainceil",   T_INT, 0, 6, 1, NULL,
      "Camera gain ceiling (0=2x .. 6=128x; higher = brighter+noisier at dusk)",
      "mdi:camera-iris",
      .def = { .i = 4 } },
    /* IR illuminator master enable + ambient-light gating.
     *
     * Behavior in camera_capture_event:
     *   if (!ir_led_enabled)                      → never light up
     *   else if (sensor AGC gain >= ir_agc_thresh) → light up (it's dark)
     *   else                                       → skip IR (daylight)
     *
     * The "dark" decision uses the sensor's own AGC value: the OV3660 reports
     * the real analog gain MULTIPLIER (1 = full saturation / bright sunlight,
     * climbing to the cam_gainceil ceiling — default 32x — in the dark). 8 is an
     * initial guess for "indoor dusk" — tune on real night/day data.
     * ir_agc_thresh=0 = force IR every shot (always-on debug). ir_agc_thresh=99 =
     * effectively force-off (gain never gets that high). NB: this only works now
     * that cam_gainceil is written correctly — the old broken ceiling pinned gain
     * at 1, so the threshold was unreachable and IR never auto-fired.
     *
     * Disabling ir_led_enabled is the explicit "never light" knob for
     * battery-saving / quiet operation; preferable to setting thresh=99
     * because the log shows the operator's intent clearly. */
    { "ir_led_enabled", T_BOOL, 0, 0, 0, NULL,
      "IR LED enabled", "mdi:led-on",
      .def = { .b = true } },
    { "ir_agc_thresh", T_INT, 0, 99, 1, NULL,
      "IR AGC threshold (dark)", "mdi:weather-night",
      .def = { .i = 8 } },
    /* #186: IR fill intensity, % of the 8-bit LEDC duty (ir_level.h).
     * Default 100 = the old fixed full power. Only the capture path uses it;
     * /debug/led keeps its own explicit duty. */
    { "ir_level", T_INT, 1, 100, 1, "%",
      "IR fill level", "mdi:brightness-percent",
      .def = { .i = 100 } },
    /* NVS key short-form (10 chars); the descriptive `capture_led_enabled`
     * was 19 chars (NVS limit is 15) and silently failed nvs_set on every
     * HA toggle — the entity flipped back to ON regardless of the click. */
    { "cap_led_en", T_BOOL, 0, 0, 0, NULL,
      "Capture LED enabled", "mdi:led-on",
      .def = { .b = true } },
    /* Short tick on the "buzzer" pin function at each capture. Off by default
     * (opt-in; silent unless a pad is also mapped to "buzzer"). */
    { "cap_beep_en", T_BOOL, 0, 0, 0, NULL,
      "Capture beep enabled", "mdi:volume-high",
      .def = { .b = false } },
    /* OTA pulls from a single shared endpoint (ota.example.com). Bench boards
     * routinely run dirty builds newer than what's on the server, so the
     * OTA poller will gladly downgrade them to whatever stale tag is
     * staged for the field — observed: test board crash-looped on a
     * months-old release after a single OTA cycle. So the DEFAULT is
     * build-scoped: OFF on bench/debug images (CONFIG_..._DEBUG_ENDPOINTS,
     * the bench↔field discriminator) so a factory reset — e.g. a BOOT-button
     * hold, or a button-pin-fn mapped to a grounded pin — can't silently
     * re-enable the auto-downgrade; ON for field images so they still take
     * production OTAs. An operator can always flip it per-board in NVS/HA. */
    { "ota_enabled",  T_BOOL, 0, 0, 0, NULL,
      "OTA updates", "mdi:cloud-download",
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS
      .def = { .b = false } },
#else
      .def = { .b = true } },
#endif
    /* Codec switch: when ON, audio.cpp routes captured PCM through
     * cb::FlacEncoder and POSTs as audio/flac instead of audio/L16.
     * Default ON everywhere: ~15 % of the PCM bitrate for ~4 % of one
     * core (see cb_core/README-flac.md). */
    { "flac_enabled", T_BOOL, 0, 0, 0, NULL,
      "FLAC encoding", "mdi:file-music", .def = { .b = true } },
    /* Optional BLE meter reader (NimBLE) — only takes effect if the firmware
     * was built with CONFIG_CHYTRA_BUDKA_BLE (bench overlay). Default OFF: WiFi
     * is the box's job, BLE is opt-in. Toggling ON starts a low-duty passive
     * scan live; see firmware/BLE.md. */
    { "ble_enabled",  T_BOOL, 0, 0, 0, NULL,
      "BLE meter scan", "mdi:bluetooth",
      .def = { .b = false } },
    /* Onboard status LED is off by default for field/battery units: avoid
     * wasting power and blinking into the nest. Enable on the bench. With
     * debug patterns disabled, only capture/OTA force the LED visibly on. */
    { "status_led_en", T_BOOL, 0, 0, 0, NULL,
      "Status LED enabled", "mdi:led-outline",
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS   /* bench (debug build) default */
      .def = { .b = true } },
#else
      .def = { .b = false } },
#endif
    { "status_led_dbg", T_BOOL, 0, 0, 0, NULL,
      "Status LED debug patterns", "mdi:led-on",
      .def = { .b = true } },
    /* SD-card retention. The capture path writes into /sdcard/YYYY-MM-DD/…;
     * with autoprune ON (default) a near-full card sheds its OLDEST whole
     * day-buckets (legacy loose root files first) after each capture until
     * free space climbs back over sd_min_free + 5 %. Default ON because the
     * alternative — a silently full card where every capture's SD write fails
     * — loses photos with no operator signal (CONTRIBUTING.md: robustness
     * over breadth).
     * sd_keep_days adds an age cap (0 = off). Read live by camera.c; no
     * reboot. NVS keys: sd_autoprune(12) / sd_min_free(11) / sd_keep_days(12),
     * all ≤ 15. */
    { "sd_autoprune", T_BOOL, 0, 0, 0, NULL,
      "SD autoprune", "mdi:broom",
      .def = { .b = true } },
    { "sd_min_free", T_INT, 1, 50, 1, "%",
      "SD min free", "mdi:harddisk",
      .def = { .i = 10 } },
    { "sd_keep_days", T_INT, 0, 3650, 1, "d",
      "SD keep days", "mdi:calendar-clock",
      .def = { .i = 0 } },
    /* UART servo bus — for the 16-channel UART servo controller the
     * user wants to experiment with. Baud rate covers everything
     * from cheap 9600-baud RC servo boards to Feetech/Dynamixel
     * 1 Mbit STS-series. Default 1000000 matches Feetech-style
     * smart servos which is the user's likely first target. The
     * module is a no-op when no slot in the pin map is set to
     * uart_tx or uart_rx (default rev3.2 layout has neither). */
    { "uart_baud", T_INT, 9600, 1000000, 100, NULL,
      "UART baud", "mdi:serial-port",
      .def = { .i = 1000000 } },
    /* Board type: which PCB this firmware runs on. auto = detect at boot
     * from the chips on bus0 (rev4: BQ25798 + SC16IS740 + TCA9534 at 0x20;
     * rev4.4: the same with the TCA9534 at 0x21; garden: TCA9534 at 0x20
     * without the other two) and store the result; nothing found
     * leaves it on auto (classic wiring, re-checked next boot). Picking
     * rev4/garden writes that board's preset (pin map + expander config);
     * picking classic leaves the pin map alone. Reboot to apply. */
    { "board", T_INT, 0, 4, 1, NULL,
      "Board type", "mdi:developer-board", .def = { .i = 0 } },
    /* ── Pin map v2 (PINMAP_V2.md §3) ─────────────────────────────────────
     * sd_enabled OFF frees d8..d10 (the Sense microSD pins) and keeps the
     * card unmounted. Expanders are configured, never guessed: xpK_type
     * none/tca9534/pcf8574/pcf8574a, xpK_addr on bus0, xpK_irq = its ~INT is
     * wired to the shared `irq` pad. A board with xp1_type = none never
     * touches an expander address. */
    { "sd_enabled", T_BOOL, 0, 0, 0, NULL,
      "SD card enabled (off frees d8..d10)", "mdi:sd", .def = { .b = true } },
#define XP_KNOBS(K, ADDR)                                                        \
    { "xp" K "_type", T_INT, 0, 3, 1, NULL,                                      \
      "Expander " K " type", "mdi:expansion-card", .def = { .i = 0 } },          \
    { "xp" K "_addr", T_INT, 0, 127, 1, NULL,                                    \
      "Expander " K " I2C address", "mdi:expansion-card", .def = { .i = ADDR } }, \
    { "xp" K "_irq", T_BOOL, 0, 0, 0, NULL,                                      \
      "Expander " K " ~INT on the irq pad", "mdi:flash", .def = { .b = false } },
    XP_KNOBS("1", 0x20) XP_KNOBS("2", 0x21) XP_KNOBS("3", 0x22) XP_KNOBS("4", 0x23)
#undef XP_KNOBS
    { "xp_poll_ms", T_INT, 10, 1000, 10, "ms",
      "Expander input poll period", "mdi:timer-outline", .def = { .i = 50 } },
    /* OLED on I²C: the rail powering it (0 = not switched). Replaces the v1
     * `oled_pwr` pin function (the migration converts it, §8). */
    { "oled_pwr", T_INT, 0, 8, 1, NULL,
      "OLED supply rail (0 = not switched)", "mdi:power-plug", .def = { .i = 0 } },
    /* MeshCore radio over the SC16IS740 bridge: the rail feeding the radio
     * socket (0 = not switched). rev4 preset: 1 (TCA P7). Its hooks hold the
     * UART break while the radio is off (PINMAP_V2 §6.4). */
    { "mc_pwr", T_INT, 0, 8, 1, NULL,
      "MeshCore radio supply rail (0 = not switched)", "mdi:radio-tower", .def = { .i = 0 } },
    /* Power rails power.1..8 (PINMAP_V2 §6.2, #85): when each is on —
     * on | awake (off in hibernate) | lowbat (off in the low-battery cut-off)
     * | demand (only while a consumer holds it) | off. Default demand: a
     * freshly mapped rail stays off until something needs it. Live; published
     * only while power.N is mapped. */
#define PWR_KNOB(N)                                                              \
    { "pwr" N "_mode", T_INT, 0, 4, 1, NULL, "Power rail " N " mode",           \
      "mdi:power-settings", .def = { .i = 3 } },
    PWR_KNOB("1") PWR_KNOB("2") PWR_KNOB("3") PWR_KNOB("4")
    PWR_KNOB("5") PWR_KNOB("6") PWR_KNOB("7") PWR_KNOB("8")
#undef PWR_KNOB
    /* One text knob per slot + polarity + supply. Defaults = the v1 build
     * defaults converted (the migration writes the board's actual map on
     * the first v2 boot anyway). Bench (debug) builds keep bus0 on D4/D5:
     * the bench XIAO's D6 SDA contact lifted the bus LOW past the MAX17048's
     * 0.5 V VIL (scope-measured 2026-10-20, WIRING.md §2). */
#define PIN_KNOBS(S, NAME, DEF)                                                  \
    { "pin_" S, T_STR, 0, 0, 0, NULL, "Pin " NAME, "mdi:gpio",                   \
      .def = { .s = DEF } },                                                     \
    { "pin_" S "_inv", T_BOOL, 0, 0, 0, NULL, "Pin " NAME " active-low",         \
      "mdi:swap-vertical", .def = { .b = false } },                              \
    { "pin_" S "_pwr", T_INT, 0, 8, 1, NULL, "Pin " NAME " supply rail (0 = none)", \
      "mdi:power-plug", .def = { .i = 0 } },
#if CONFIG_CHYTRA_BUDKA_BENCH_PINMAP   /* bench board defaults (#181: not on bench-rev4) */
#define PD2 "pir.2"    /* the bench IR LED was replaced by a 2nd PIR (#129) */
#define PD3 "button"
#define PD4 "i2c0_sda"
#define PD5 "i2c0_scl"
#define PD6 "buzzer"
#define PD7 "capture_led"
#else
#define PD2 "ir_led"
#define PD3 "capture_led"
#define PD4 "button"
#define PD5 "buzzer"
#define PD6 "i2c0_sda"
#define PD7 "i2c0_scl"
#endif
    PIN_KNOBS("d0", "d0 (GPIO1, RTC)", "reed.1")
    PIN_KNOBS("d1", "d1 (GPIO2, RTC)", "pir.1")
    PIN_KNOBS("d2", "d2 (GPIO3, RTC)", PD2)
    PIN_KNOBS("d3", "d3 (GPIO4, RTC)", PD3)
    PIN_KNOBS("d4", "d4 (GPIO5, RTC)", PD4)
    PIN_KNOBS("d5", "d5 (GPIO6, RTC)", PD5)
    PIN_KNOBS("d6", "d6 (GPIO43)", PD6)
    PIN_KNOBS("d7", "d7 (GPIO44)", PD7)
    PIN_KNOBS("d8", "d8 (GPIO7, SD CLK)", "none")
    PIN_KNOBS("d9", "d9 (GPIO8, SD DAT0)", "none")
    PIN_KNOBS("d10", "d10 (GPIO9, SD CMD)", "none")
#define XP_PINS(K)                                                               \
    PIN_KNOBS("x" K "0", "x" K "0", "none") PIN_KNOBS("x" K "1", "x" K "1", "none") \
    PIN_KNOBS("x" K "2", "x" K "2", "none") PIN_KNOBS("x" K "3", "x" K "3", "none") \
    PIN_KNOBS("x" K "4", "x" K "4", "none") PIN_KNOBS("x" K "5", "x" K "5", "none") \
    PIN_KNOBS("x" K "6", "x" K "6", "none") PIN_KNOBS("x" K "7", "x" K "7", "none")
    XP_PINS("1") XP_PINS("2") XP_PINS("3") XP_PINS("4")
#undef XP_PINS
#undef PIN_KNOBS
#undef PD2
#undef PD3
#undef PD4
#undef PD5
#undef PD6
#undef PD7
    /* Web UI / HA friendly-name language. T_INT enum over i18n_lang_t
     * (0=cs, 1=en). Rendered as a named <select> in /config; on change,
     * apply_side_effects flips the live language + re-publishes HA discovery. */
    { "ui_lang", T_INT, 0, LANG_COUNT - 1, 1, NULL,
      "UI language", "mdi:translate",
      .def = { .i = LANG_EN } },
    /* Buzzer output mode (speaker.c, "buzzer" pin function). Read live at
     * playback. OFF = active/self-drive piezo → pad held full-on, fixed pitch
     * (melodies = rhythm); ON = tone → LEDC frequency follows the note, so a
     * passive piezo / speaker / line-in plays real chiptune. */
    { "spkr_tone", T_BOOL, 0, 0, 0, NULL,
      "Tone mode (passive speaker)", "mdi:music-note",
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS   /* bench (debug build) default */
      .def = { .b = true } },
#else
      .def = { .b = false } },
#endif
    /* #216: buzzer loudness, read live at every note (speaker.c, buzzer_vol.h):
     * tone mode → duty asin(vol)/π (100 = 50 % = the loudest); an active
     * buzzer is only on or muted (0). */
    { "buzzer_vol", T_INT, 0, 100, 1, "%",
      "Buzzer volume", "mdi:volume-high",
      .def = { .i = 100 } },
};
#define N_ENTRIES (sizeof(SCHEMA) / sizeof(SCHEMA[0]))

/* ---- runtime cache --------------------------------------------------- */
typedef union {
    float   f;
    int32_t i;
    bool    b;
} cfg_val_t;

/* PSRAM (EXT_RAM_BSS_ATTR, #95): with the pin map v2 knobs this cache, the
 * T_STR pool and the boot map snapshot are ~1.9 KB that BLE-on can't spare
 * in internal DRAM. Only task context reads them (no ISR getters). */
EXT_RAM_BSS_ATTR static cfg_val_t s_cache[N_ENTRIES];
static bool      s_inited = false;

/* T_STR values live in their own pool, not in the 4-byte cache union
 * (growing the union would cost ~4 KB of internal RAM across every entry,
 * R5). The cache holds the pool index. Values are stored canonical. */
#define STR_POOL PM_SLOTS
EXT_RAM_BSS_ATTR static char s_str[STR_POOL][PM_FN_MAX];
static int  s_n_str;

/* Pin map snapshot taken at boot (after the migration): what the modules
 * run on until the next reboot. */
EXT_RAM_BSS_ATTR static pm_map_t      s_boot_map;
EXT_RAM_BSS_ATTR static pm_resolved_t s_boot_res;
static bool          s_pinmap_migrated;   /* marker present = on v2 */

/* mqtt.c provides s_client + connection state; we re-publish via its
 * helpers. To avoid circular linkage, this file calls extern fns. */
extern void mqtt_pub_retained(const char *topic, const char *value);
extern void mqtt_pub_state(const char *topic, const char *value);
extern void mqtt_mark_resync(void);
extern void mqtt_pub(const char *topic, const char *value);
extern bool mqtt_is_connected(void);
extern void mqtt_pub_discovery_raw(const char *topic, const char *payload,
                                   int payload_len);

/* ---- helpers --------------------------------------------------------- */
static int find_entry(const char *key) {
    for (size_t i = 0; i < N_ENTRIES; i++) {
        if (strcmp(SCHEMA[i].key, key) == 0) return (int)i;
    }
    return -1;
}

/* Reject GPIO numbers that would brick the board (strap pins, internal
 * flash/PSRAM, USB JTAG) or collide with other peripherals on this PCB
 * (camera DVP, SD slot, I²C, PDM mic, PIR). Realistically only the
 * unused breakouts are valid — D0..D3 on the XIAO header (GPIO 1, 2,
 * 3, 4). Two of those are already taken on the standard layout (PIR
 * on 2, default IR on 4); runtime overrides exist to let the bench
 * rig pick 3 or the OG 1.
 *
 * Used by every NVS GPIO setter that takes a user-supplied pin number
 * (ir_led_pin, capture_led_pin, ...), and by camera.c at boot to fall
 * back to the compile-time default when stale NVS holds a bad pin.
 * Returns ESP_OK if the pin is safe, ESP_ERR_INVALID_ARG otherwise.
 * The cmd handler should never silently accept a footgun value just
 * because it's in the schema min/max range. */
/* Reject a GPIO that the rev3.2 PCB or the ESP32-S3 silicon itself
 * locks down — strap pins, USB-JTAG D+/D-, SPI flash + octal PSRAM
 * region, fixed camera DVP signals, SD-MMC, PDM mic, status LED.
 *
 * Note: PIR/REED/I²C-bus pins are NOT in this list any more (they were
 * in the old `app_config_validate_safe_gpio` before the pin-function-
 * map refactor retired ir_led_pin/capture_led_pin). Those pads are
 * runtime-assignable via pin_d?_fn now — the singleton/pair invariant
 * checks in the setter (search "Pin function map cross-validation"
 * below) replace per-pin reservation for them.
 *
 * Used only by app_config_init's PIN_SLOT_GPIO sanity check below —
 * the slot GPIOs are compile-time fixed (PCB-pad map), so this is a
 * developer-error tripwire for a future "I added D8=GPIO0" mistake,
 * not a runtime concern. */
static bool pin_is_hardware_reserved(int pin) {
    if (pin == 0 || pin == 45 || pin == 46) return true;  /* strap */
    if (pin == 19 || pin == 20) return true;              /* USB D±   */
    if (pin >= 26 && pin <= 37) return true;              /* flash + octal PSRAM */
    if (pin == SD_CLK_PIN || pin == SD_CMD_PIN || pin == SD_DAT0_PIN)
        return true;
    if (pin == I2S_PDM_CLK_PIN || pin == I2S_PDM_DATA_PIN) return true;
    if (pin == STATUS_LED_PIN) return true;
    if (pin == CAM_PIN_XCLK || pin == CAM_PIN_SIOD || pin == CAM_PIN_SIOC ||
        pin == CAM_PIN_D7 || pin == CAM_PIN_D6 || pin == CAM_PIN_D5 ||
        pin == CAM_PIN_D4 || pin == CAM_PIN_D3 || pin == CAM_PIN_D2 ||
        pin == CAM_PIN_D1 || pin == CAM_PIN_D0 ||
        pin == CAM_PIN_VSYNC || pin == CAM_PIN_HREF || pin == CAM_PIN_PCLK)
        return true;
    return false;
}

/* Label table for power_profile. Index 0..5 maps to the schema's int
 * encoding (0=auto, 1=max, 2=active, 3=eco, 4=sentinel, 5=hibernate). Kept in
 * one place so HA select discovery options, state echo, and cmd parser all stay
 * in lock-step — adding a future tier means one line edit here and the discovery
 * payload picks it up automatically. */
static const char *const POWER_PROFILE_LABELS[] = {
    "auto", "max", "active", "eco", "sentinel", "hibernate",
};
#define POWER_PROFILE_N (sizeof(POWER_PROFILE_LABELS) / sizeof(POWER_PROFILE_LABELS[0]))

/* Label table for `board` (app_config.h APP_BOARD_*). */
static const char *const BOARD_LABELS[] = {"auto", "classic", "rev4", "garden", "rev4.4"};
/* oled_rot (#166): index 0/1 stored, the degrees on the wire. */
static const char *const OLED_ROT_LABELS[] = {"0", "180"};

/* Named-option T_INT keys shown as a select (HA + /config) and echoed as
 * labels: the pin-map slots and the board type. NULL for plain numbers. */
static const char *const XP_TYPE_LABELS[] = {"none", "tca9534", "pcf8574", "pcf8574a"};

static const char *const *enum_labels(const char *key, int *n) {
    if (xp_knob(key, "type")) {
        *n = (int)(sizeof(XP_TYPE_LABELS) / sizeof(XP_TYPE_LABELS[0]));
        return XP_TYPE_LABELS;
    }
    if (strcmp(key, "board") == 0) {
        *n = (int)(sizeof(BOARD_LABELS) / sizeof(BOARD_LABELS[0]));
        return BOARD_LABELS;
    }
    if (strcmp(key, "oled_rot") == 0) {
        *n = (int)(sizeof(OLED_ROT_LABELS) / sizeof(OLED_ROT_LABELS[0]));
        return OLED_ROT_LABELS;
    }
    if (pwr_knob(key)) {
        *n = PWR_MODE__COUNT;
        return PWR_MODE_LABELS;
    }
    return NULL;
}

static void format_value(int idx, char *out, size_t out_sz) {
    const cfg_entry_t *e = &SCHEMA[idx];
    /* power_profile: emit as a label so HA's select entity gets a value
     * matching its `options` list. The number-typed schema entry stays
     * (NVS still stores int, range-checked 0..5 at load time); only
     * the wire representation differs. */
    if (e->type == T_INT && strcmp(e->key, "power_profile") == 0) {
        int32_t v = s_cache[idx].i;
        if (v >= 0 && v < (int32_t)POWER_PROFILE_N) {
            snprintf(out, out_sz, "%s", POWER_PROFILE_LABELS[v]);
        } else {
            /* Out-of-range NVS made it past load_from_nvs clamp (shouldn't
             * happen) — fall back to the raw int so the operator can spot
             * the bug in the state echo instead of an empty string. */
            snprintf(out, out_sz, "%" PRId32, v);
        }
        return;
    }
    /* board / pwrN_mode / xpK_type: same label-emit trick — HA's select
     * entity expects the option string, not the enum int. */
    int n_lab;
    const char *const *lab = enum_labels(e->key, &n_lab);
    if (e->type == T_INT && lab) {
        int32_t v = s_cache[idx].i;
        if (v >= 0 && v < n_lab) {
            snprintf(out, out_sz, "%s", lab[v]);
        } else {
            snprintf(out, out_sz, "%" PRId32, v);
        }
        return;
    }
    switch (e->type) {
        case T_FLOAT: snprintf(out, out_sz, "%.2f", s_cache[idx].f); break;
        case T_INT:   snprintf(out, out_sz, "%" PRId32, s_cache[idx].i); break;
        case T_BOOL:  snprintf(out, out_sz, "%s", s_cache[idx].b ? "ON" : "OFF"); break;
        case T_STR:   snprintf(out, out_sz, "%s", s_str[s_cache[idx].i]); break;
    }
}

/* The schema default of `key` as the wire string cmd/cfg and the web form
 * take (#187): bool ON/OFF, float %.2f, select label, int, text. False for an
 * unknown key and for wiring knobs — their real default is the board preset
 * (same rule as "def" in meta/cfg — app_config_publish_meta; a new type must
 * change both). */
bool app_config_default_str(const char *key, char *out, size_t cap) {
    int idx = find_entry(key);
    if (idx < 0 || !out || cap == 0 || pm_cfg_is_wiring(key)) return false;
    const cfg_entry_t *e = &SCHEMA[idx];
    int n_lab = 0;
    const char *const *lab = enum_labels(key, &n_lab);
    if (!lab && strcmp(key, "power_profile") == 0) {
        lab = POWER_PROFILE_LABELS;
        n_lab = (int)POWER_PROFILE_N;
    }
    if (lab) {
        int32_t d = e->def.i;
        if (d < 0 || d >= n_lab) return false;
        snprintf(out, cap, "%s", lab[d]);
        return true;
    }
    switch (e->type) {
        case T_BOOL:  snprintf(out, cap, "%s", e->def.b ? "ON" : "OFF"); return true;
        case T_FLOAT: snprintf(out, cap, "%.2f", (double)e->def.f); return true;
        case T_INT:   snprintf(out, cap, "%" PRId32, e->def.i); return true;
        case T_STR:   if (!e->def.s) return false; snprintf(out, cap, "%s", e->def.s); return true;
    }
    return false;
}

bool app_config_value_str(const char *key, char *out, size_t cap) {
    int idx = find_entry(key);
    if (idx < 0) return false;
    format_value(idx, out, cap);
    return true;
}

bool app_config_is_boot_key(const char *k) {
    return strcmp(k, "board") == 0 || strcmp(k, "sd_enabled") == 0 ||
           strcmp(k, "oled_pwr") == 0 || strncmp(k, "pin_", 4) == 0 ||
           (k[0] == 'x' && k[1] == 'p' && k[2] >= '1' && k[2] <= '9');
}

static void publish_state(int idx) {
    char topic[96], val[24];
    snprintf(topic, sizeof(topic), "%s/state/cfg/%s",
             mqtt_topic_base(), SCHEMA[idx].key);
    format_value(idx, val, sizeof(val));
    mqtt_pub_state(topic, val);
}

static void load_from_nvs(int idx, nvs_handle_t h) {
    const cfg_entry_t *e = &SCHEMA[idx];
    esp_err_t err = ESP_FAIL;
    switch (e->type) {
        case T_FLOAT: {
            uint32_t blob;
            err = nvs_get_u32(h, e->key, &blob);
            if (err == ESP_OK) {
                memcpy(&s_cache[idx].f, &blob, sizeof(float));
                /* Defense against stale NVS persisting through a schema
                 * range shrink (e.g. vad_burst_ms max lowered 120000→60000
                 * in a later firmware). Setter validates on the way in
                 * but the value is already there from a previous build —
                 * clamp + warn so HA discovery (min/max) and the slider
                 * agree with cache. NaN/inf snuck-in values also caught
                 * here: any non-finite fails both range comparisons. */
                if (!(s_cache[idx].f >= e->min && s_cache[idx].f <= e->max)) {
                    ESP_LOGW(TAG, "load %s: %.3f out of schema [%g..%g] — using default %.3f",
                             e->key, (double)s_cache[idx].f, (double)e->min,
                             (double)e->max, (double)e->def.f);
                    s_cache[idx].f = e->def.f;
                }
            } else {
                if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
                    ESP_LOGW(TAG, "load %s: NVS type mismatch — schema "
                                  "changed type, falling to default", e->key);
                }
                s_cache[idx].f = e->def.f;
            }
            break;
        }
        case T_INT:
            err = nvs_get_i32(h, e->key, &s_cache[idx].i);
            if (err == ESP_OK) {
                if (s_cache[idx].i < (int32_t)e->min || s_cache[idx].i > (int32_t)e->max) {
                    ESP_LOGW(TAG, "load %s: %" PRId32 " out of schema [%d..%d] — using default %" PRId32,
                             e->key, s_cache[idx].i, (int)e->min, (int)e->max, e->def.i);
                    s_cache[idx].i = e->def.i;
                }
            } else {
                /* Distinguish "schema type changed under us" from "key
                 * never written" — the former is a real schema-evolution
                 * footgun (cache fell to default and operator's setting
                 * vanished), the latter is normal first-boot behavior. */
                if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
                    ESP_LOGW(TAG, "load %s: NVS type mismatch — schema "
                                  "changed type, falling to default",
                             e->key);
                }
                s_cache[idx].i = e->def.i;
            }
            break;
        case T_BOOL: {
            uint8_t v;
            err = nvs_get_u8(h, e->key, &v);
            if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
                ESP_LOGW(TAG, "load %s: NVS type mismatch — schema "
                              "changed type, falling to default", e->key);
            }
            s_cache[idx].b = (err == ESP_OK) ? !!v : e->def.b;
            break;
        }
        case T_STR: {
            /* Stored canonical; anything unparsable (hand-edited NVS, a kind
             * a newer firmware wrote) falls back to the default. */
            char *dst = s_str[s_cache[idx].i];
            size_t len = PM_FN_MAX;
            pm_fn_t f;
            err = nvs_get_str(h, e->key, dst, &len);
            if (err != ESP_OK || !pm_parse_fn(dst, &f)) {
                if (err == ESP_OK)
                    ESP_LOGW(TAG, "load %s: '%s' is not a pin function — default", e->key, dst);
                snprintf(dst, PM_FN_MAX, "%s", e->def.s);
            } else {
                pm_format_fn(f, dst);
            }
            break;
        }
    }
}

/* ---- pin map: config context + map from the cache ----------------------- */

static int32_t cache_int(const char *key) {
    int i = find_entry(key);
    return i >= 0 ? s_cache[i].i : 0;
}
static bool cache_bool(const char *key) {
    int i = find_entry(key);
    return i >= 0 && s_cache[i].b;
}

static void slot_key(int slot, const char *sfx, char out[16]) {
    char name[PM_SLOT_NAME_MAX];
    pm_slot_name(slot, name);
    snprintf(out, 16, "pin_%s%s", name, sfx);
}

/* Board facts for the validator (§3.5 rule 5): which loads are ON while
 * their pin is released. rev4's radio supply (TCA P7, 100 k pull-up) is;
 * every other output on rev4/garden is pulled off. */
static void build_ctx(pm_ctx_t *c) {
    memset(c, 0, sizeof(*c));
    c->sd_enabled = cache_bool("sd_enabled");
    for (int k = 1; k <= PM_XP_MAX; k++) {
        char key[12];
        snprintf(key, sizeof(key), "xp%d_type", k);
        c->xp_type[k] = (pm_xp_type_t)cache_int(key);
        snprintf(key, sizeof(key), "xp%d_addr", k);
        c->xp_addr[k] = (uint8_t)cache_int(key);
        snprintf(key, sizeof(key), "xp%d_irq", k);
        c->xp_irq[k] = cache_bool(key);
    }
    {   /* one table with meta/pins (#127): rev4 x17, garden d10 */
        int b = cache_int("board");
        const char *bl = (b >= 0 && b < (int)(sizeof(BOARD_LABELS) / sizeof(BOARD_LABELS[0])))
                             ? BOARD_LABELS[b] : "";
        for (int i = 0; i < PM_RELEASED_ON_N; i++) {
            int rs = pm_slot_from_name(PM_RELEASED_ON[i].slot);
            if (strcmp(bl, PM_RELEASED_ON[i].board) == 0 && rs >= 0) c->released_on[rs] = true;
        }
    }
    for (int s = 0; s < PM_SLOTS; s++) {
        char key[16];
        slot_key(s, "_inv", key);
        c->inv[s] = cache_bool(key);
    }
}

static void build_map(pm_map_t *m) {
    memset(m, 0, sizeof(*m));
    for (int s = 0; s < PM_SLOTS; s++) {
        char key[16];
        slot_key(s, "", key);
        int i = find_entry(key);
        if (i >= 0) (void)pm_parse_fn(s_str[s_cache[i].i], &m->fn[s]);
        slot_key(s, "_pwr", key);
        m->pwr[s] = (uint8_t)cache_int(key);
    }
}

/* Is schema entry idx live, i.e. published to HA / meta / state and shown on
 * /config? Expander slots only for a configured expander, a slot's _inv/_pwr
 * only while it is mapped, xpK_addr/_irq only for a configured expander. Keeps
 * ~170 pin knobs from flooding every connect (§4.4). */
static bool key_live(int idx) {
    const char *key = SCHEMA[idx].key;
    int s = pin_knob_slot(key, "");
    if (s < 0) s = pin_knob_slot(key, "_inv");
    if (s < 0) s = pin_knob_slot(key, "_pwr");
    if (s >= 0) {
        int k = pm_slot_xp(s);
        if (k) {
            char t[12];
            snprintf(t, sizeof(t), "xp%d_type", k);
            if (cache_int(t) == XP_NONE) return false;
        }
        if (pin_knob_slot(key, "") >= 0) return true;
        char fk[16];
        slot_key(s, "", fk);
        int fi = find_entry(fk);
        return fi >= 0 && strcmp(s_str[s_cache[fi].i], "none") != 0;
    }
    /* Per-channel knobs: only while some slot carries <kind>.<ch> (§4.4). */
    const char *kind = NULL;
    int ch = pwr_knob(key);
    if (ch) kind = "power";
    else if ((ch = chan_knob(key, "soil"))) kind = "soil";
    else if ((ch = chan_knob(key, "pump"))) kind = "pump";
    if (kind) {
        char want[PM_FN_MAX];
        snprintf(want, sizeof(want), "%s.%d", kind, ch);
        for (int s2 = 0; s2 < PM_SLOTS; s2++) {
            char fk[16];
            slot_key(s2, "", fk);
            int fi = find_entry(fk);
            if (fi >= 0 && strcmp(s_str[s_cache[fi].i], want) == 0) return true;
        }
        return false;
    }
    int k = xp_knob(key, "addr");
    if (!k) k = xp_knob(key, "irq");
    if (k) {
        char t[12];
        snprintf(t, sizeof(t), "xp%d_type", k);
        return cache_int(t) != XP_NONE;
    }
    return true;
}

/* audio.cpp will re-init Vad when these keys change. */
extern void audio_apply_config(void);
/* reed.c arms/disarms the polling task live so the operator's HA toggle
 * doesn't need a reboot to take effect. */
extern void reed_apply_config(void);
/* pir.c flushes motion=false on live OFF toggle so the dashboard
 * doesn't show residual ON for up to 10 s of MOTION_HOLD_MS window. */
extern void pir_apply_config(void);
/* camera.c re-applies vflip/hmirror without reinit. */
extern void camera_apply_orientation(void);
/* camera.c re-applies the tunable OV3660 image levels (brightness/contrast/
 * saturation/sharpness/ae_level/wb_mode/special_fx/gainceiling) live. */
extern void camera_apply_tuning(void);
/* ble.c starts/stops the BLE scan on a live ble_enabled toggle (no-op stub
 * when CONFIG_CHYTRA_BUDKA_BLE is off). */
extern void ble_apply_config(void);
/* sonar.c / soil.c arm/disarm their Grove sensor live. The paired
 * mqtt_publish_discovery() re-run registers the sensors' HA entities the
 * moment they're enabled (their discovery is gated on the enable flag so
 * boards without the hardware don't grow permanently-unknown entities). */
extern void sonar_apply_config(void);
extern void soil_apply_config(void);
extern void bq25798_apply_config(void);
extern void mqtt_publish_discovery(void);
/* camera.c profile-apply functions (capture = stills; stream = MJPEG). */
extern esp_err_t camera_apply_capture_profile(void);
extern esp_err_t camera_apply_stream_profile(void);
/* http_server.c exposes whether the MJPEG handler is actively running.
 * Tying the apply gate to "is the handler running" instead of a cached
 * profile flag avoids leaks where the flag survived past handler exit
 * (observed during HIL sweeps — cam_* echoes were published but the
 * sensor stayed in stale stream profile). */
extern bool http_server_mjpg_is_active(void);

/* Persist one T_INT/T_BOOL value straight to NVS + cache + state echo,
 * bypassing the setter's per-slot cross-validation. Only for writes that
 * are consistent as a whole (a board preset rewrites all 8 slots at once,
 * which the one-slot-at-a-time singleton check would reject midway). */
static void store_raw(const char *key, int32_t v) {
    int idx = find_entry(key);
    if (idx < 0) return;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = SCHEMA[idx].type == T_BOOL ? nvs_set_u8(h, key, v ? 1 : 0) : nvs_set_i32(h, key, v);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "preset %s: nvs write failed: %s", key, esp_err_to_name(err));
        return;
    }
    if (SCHEMA[idx].type == T_BOOL) s_cache[idx].b = v != 0;
    else s_cache[idx].i = v;
    atomic_thread_fence(memory_order_release);
    publish_state(idx);
}

/* T_STR twin of store_raw (presets, migration): canonical value straight to
 * NVS + pool. NVS failure keeps the RAM value for this boot (§8.5). */
static void store_raw_str(nvs_handle_t h, const char *key, const char *v) {
    int idx = find_entry(key);
    if (idx < 0 || SCHEMA[idx].type != T_STR) return;
    snprintf(s_str[s_cache[idx].i], PM_FN_MAX, "%s", v);
    esp_err_t err = nvs_set_str(h, key, v);
    if (err != ESP_OK)
        ESP_LOGE(TAG, "%s: nvs write failed (%s) — kept in RAM for this boot", key,
                 esp_err_to_name(err));
    atomic_thread_fence(memory_order_release);
    publish_state(idx);
}

/* Pin presets per board (PINMAP_V2.md §8 "Presets", REV4_PORT.md §1,
 * garden PLAN.md "Pins"). Every wake source sits on an RTC pad, bus0 on the
 * non-RTC D6/D7. Each preset writes the whole map — slots it doesn't name
 * become "none" — plus the supplies and rail modes below. */
typedef struct { const char *slot, *fn; int pwr; } preset_pin_t;
typedef struct { int ch; int mode; } preset_rail_t;

static const preset_pin_t PRESET_REV4[] = {
    {"d0", "reed.1", 0}, {"d1", "pir.1", 0}, {"d2", "ir_led", 0}, {"d3", "buzzer", 0},
    {"d4", "button", 0}, {"d5", "irq", 0}, {"d6", "i2c0_sda", 0}, {"d7", "i2c0_scl", 0},
    /* TCA P7: the radio socket's 5 V (100 k pull-up: released = on). */
    {"x17", "power.1", 0},
};
static const preset_rail_t PRESET_REV4_RAILS[] = {{1, PWR_MODE_LOWBAT}};

/* rev4.4 = rev4 + the charger /CE gate on TCA P6 (Q6 inverter, #182); the
 * expander answers at 0x21 (A0 strapped high). */
static const preset_pin_t PRESET_REV44[] = {
    {"d0", "reed.1", 0}, {"d1", "pir.1", 0}, {"d2", "ir_led", 0}, {"d3", "buzzer", 0},
    {"d4", "button", 0}, {"d5", "irq", 0}, {"d6", "i2c0_sda", 0}, {"d7", "i2c0_scl", 0},
    {"x16", "chg_ce", 0},    /* TCA P6 → Q6 → BQ /CE: HIGH = charging allowed */
    {"x17", "power.1", 0},
};

static const preset_pin_t PRESET_GARDEN[] = {
    /* Grove ports: the probe on the pad, its supply on TCA P0..P3. */
    {"d0", "soil.1", 1}, {"d1", "soil.2", 2}, {"d2", "soil.3", 3}, {"d3", "button", 0},
    {"d4", "level.1", 5}, {"d5", "soil.4", 4}, {"d6", "i2c0_sda", 0}, {"d7", "i2c0_scl", 0},
    {"x10", "power.1", 0}, {"x11", "power.2", 0}, {"x12", "power.3", 0}, {"x13", "power.4", 0},
    {"x14", "pump.1", 0}, {"x15", "pump.2", 0}, {"x16", "pump.3", 0},
    {"x17", "power.5", 0},   /* level excitation */
    /* LED enable (AO3400A, 100 k pull-up: released = lit). Refused while
     * sd_enabled — on a Sense d10 is the microSD MOSI. */
    {"d10", "power.6", 0},
};
static const preset_rail_t PRESET_GARDEN_RAILS[] = {
    {1, PWR_MODE_DEMAND}, {2, PWR_MODE_DEMAND}, {3, PWR_MODE_DEMAND}, {4, PWR_MODE_DEMAND},
    {5, PWR_MODE_DEMAND}, {6, PWR_MODE_ON},
};

/* A changed `board` only takes effect at boot (pin map, detection, presets),
 * so the board reboots by itself: BOARD_REBOOT_S after the LAST cfg change,
 * so a batch that sets `board` first and its other keys after it (the HIL
 * manifest push, the manager form) lands completely before the restart.
 * A cmd/reboot from the sender before then simply wins. #163 item 5. */
#define BOARD_REBOOT_S 10
static esp_timer_handle_t s_board_reboot_t;
static bool s_board_reboot_armed;

static void board_reboot_cb(void *arg) {
    (void)arg;
    ESP_LOGW(TAG, "board changed — rebooting to apply it");
    esp_restart();
}

static void board_reboot_push(void) {
    if (!s_board_reboot_armed) return;
    if (!s_board_reboot_t) {
        esp_timer_create_args_t a = {.callback = board_reboot_cb, .name = "board_rb"};
        if (esp_timer_create(&a, &s_board_reboot_t) != ESP_OK) return;
    }
    esp_timer_stop(s_board_reboot_t);
    esp_timer_start_once(s_board_reboot_t, (uint64_t)BOARD_REBOOT_S * 1000000);
}

static void apply_board_preset(int32_t board) {
    s_board_reboot_armed = true;   /* every board change, presets or not */
    const preset_pin_t *pre;
    const preset_rail_t *rails;
    size_t n_pre, n_rails;
    if (board == APP_BOARD_REV4) {
        pre = PRESET_REV4, n_pre = sizeof(PRESET_REV4) / sizeof(PRESET_REV4[0]);
        rails = PRESET_REV4_RAILS, n_rails = sizeof(PRESET_REV4_RAILS) / sizeof(PRESET_REV4_RAILS[0]);
    } else if (board == APP_BOARD_REV44) {
        pre = PRESET_REV44, n_pre = sizeof(PRESET_REV44) / sizeof(PRESET_REV44[0]);
        rails = PRESET_REV4_RAILS, n_rails = sizeof(PRESET_REV4_RAILS) / sizeof(PRESET_REV4_RAILS[0]);
    } else if (board == APP_BOARD_GARDEN) {
        pre = PRESET_GARDEN, n_pre = sizeof(PRESET_GARDEN) / sizeof(PRESET_GARDEN[0]);
        rails = PRESET_GARDEN_RAILS,
        n_rails = sizeof(PRESET_GARDEN_RAILS) / sizeof(PRESET_GARDEN_RAILS[0]);
    } else {
        ESP_LOGI(TAG, "board=%s: pin map left as it is — rebooting %d s after the last cfg change",
                 BOARD_LABELS[board], BOARD_REBOOT_S);
        return;
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    /* The whole map: every slot not named by the preset is cleared. */
    for (int s = 0; s < PM_SLOTS; s++) {
        char key[16], name[PM_SLOT_NAME_MAX];
        pm_slot_name(s, name);
        const char *fn = "none";
        for (size_t i = 0; i < n_pre; i++)
            if (strcmp(pre[i].slot, name) == 0) fn = pre[i].fn;
        slot_key(s, "", key);
        store_raw_str(h, key, fn);
    }
    (void)nvs_commit(h);
    nvs_close(h);
    for (int s = 0; s < PM_SLOTS; s++) {
        char key[16], name[PM_SLOT_NAME_MAX];
        pm_slot_name(s, name);
        int pwr = 0;
        for (size_t i = 0; i < n_pre; i++)
            if (strcmp(pre[i].slot, name) == 0) pwr = pre[i].pwr;
        slot_key(s, "_pwr", key);
        if (cache_int(key) != pwr) store_raw(key, pwr);
    }
    for (size_t i = 0; i < n_rails; i++) {
        char key[12];
        snprintf(key, sizeof(key), "pwr%d_mode", rails[i].ch);
        store_raw(key, rails[i].mode);
    }
    store_raw("mc_pwr", app_board_is_rev4(board) ? 1 : 0);
    /* Every board carries a TCA9534, ~INT not on the irq pad (JP4 open by
     * default): 0x20, on rev4.4 0x21 (A0 strapped high). */
    store_raw("xp1_type", XP_TCA9534);
    store_raw("xp1_addr", board == APP_BOARD_REV44 ? 0x21 : 0x20);
    store_raw("xp1_irq", 0);
    /* rev4's buzzer is a passive MLT-8530: it needs the tone (square-wave)
     * drive, a held-high pad is silent. */
    if (app_board_is_rev4(board))
        store_raw("spkr_tone", 1);
    ESP_LOGW(TAG, "board=%s: pin preset written — rebooting %d s after the last cfg change",
             BOARD_LABELS[board], BOARD_REBOOT_S);
}

int app_config_board(void) { return (int)app_config_get_int("board"); }

const char *app_config_board_label(int b) {
    return (b >= 0 && b < (int)(sizeof(BOARD_LABELS) / sizeof(BOARD_LABELS[0]))) ? BOARD_LABELS[b] : "?";
}

static void apply_side_effects(int idx) {
    const char *k = SCHEMA[idx].key;
    cb_sensors_rescan();   /* any cfg change may add/move a chip (#176) */
    if (strncmp(k, "vad_", 4) == 0) audio_apply_config();
    else if (pwr_knob(k)) power_mode_changed(pwr_knob(k));
    else if (strcmp(k, "reed_enabled") == 0) reed_apply_config();
    else if (strcmp(k, "pir_enabled") == 0) pir_apply_config();
    else if (strcmp(k, "cam_rotate_180") == 0) camera_apply_orientation();
    else if (strcmp(k, "cam_brightness") == 0 || strcmp(k, "cam_contrast") == 0 ||
             strcmp(k, "cam_saturation") == 0 || strcmp(k, "cam_sharpness") == 0 ||
             strcmp(k, "cam_ae_level") == 0 || strcmp(k, "cam_wb_mode") == 0 ||
             strcmp(k, "cam_special_fx") == 0 || strcmp(k, "cam_gainceil") == 0)
        camera_apply_tuning();
    else if (strcmp(k, "ble_enabled") == 0) ble_apply_config();
    else if (strcmp(k, "log_ring_level") == 0) log_ring_apply_config();
    else if (strcmp(k, "sonar_enabled") == 0) {
        sonar_apply_config();
        mqtt_publish_discovery();
    }
    else if (strcmp(k, "soil_enabled") == 0) {
        soil_apply_config();
        mqtt_publish_discovery();
    }
    /* soc_* thresholds need no apply hook — main.cpp mode_tick() reads them
     * live each tick. */
    else if (strcmp(k, "ui_lang") == 0) {
        i18n_set_lang((i18n_lang_t)s_cache[idx].i);
        /* HA entity friendly_names come from schema_name() → re-emit discovery
         * so the dashboard relabels in the new language (idempotent; uniq_id +
         * option values unchanged, so entity_ids and state survive). */
        app_config_publish_discovery();
    }
    else if (strcmp(k, "cam_framesize") == 0 || strcmp(k, "cam_quality") == 0) {
        /* MJPEG running → defer; the handler's exit-time
         * camera_apply_capture_profile() re-reads NVS. Otherwise apply
         * now so a still capture immediately reflects the new size/q. */
        if (!http_server_mjpg_is_active()) camera_apply_capture_profile();
    }
    else if (strcmp(k, "mjpg_framesize") == 0 || strcmp(k, "mjpg_quality") == 0) {
        /* Mirror: only re-apply if a stream is actually open right now.
         * Otherwise the new values will land at next /stream.mjpg open. */
        if (http_server_mjpg_is_active()) camera_apply_stream_profile();
    }
    else if (strcmp(k, "board") == 0) apply_board_preset(s_cache[idx].i);
    else if (strcmp(k, "bq_ichg_ma") == 0 || strcmp(k, "bq_chg_allow") == 0)
        bq25798_apply_config();
    else if (strcmp(k, "level_enabled") == 0) mqtt_publish_discovery();
    else if (strncmp(k, "pin_", 4) == 0 || strncmp(k, "xp", 2) == 0 ||
             strcmp(k, "sd_enabled") == 0 || strcmp(k, "oled_pwr") == 0) {
        /* Pin map: no live re-bind, modules take their pins at boot.
         * Operator reboots when ready. A newly mapped/unmapped slot or a
         * (de)configured expander changes which knobs are live — refresh. */
        ESP_LOGW(TAG, "%s changed — reboot required for the pin map to take effect", k);
        app_config_publish_discovery();
    }
}

static void set_default(size_t i) {
    const cfg_entry_t *e = &SCHEMA[i];
    switch (e->type) {
        case T_FLOAT: s_cache[i].f = e->def.f; break;
        case T_INT:   s_cache[i].i = e->def.i; break;
        case T_BOOL:  s_cache[i].b = e->def.b; break;
        case T_STR:   snprintf(s_str[s_cache[i].i], PM_FN_MAX, "%s", e->def.s); break;
    }
}

/* ---- v1 → v2 pin map migration (PINMAP_V2 §8) ---------------------------
 * Runs whenever the stored marker `pinmap_src` (a hash of the EFFECTIVE v1
 * map: stored pin_dN_fn or this build's frozen default) is missing or no
 * longer matches — so a board with no v1 keys at all migrates, and so does
 * one whose v1 keys a rolled-back image edited. The v1 keys are only read,
 * never deleted. Markers are plain NVS keys outside SCHEMA (never published). */
static void pinmap_migrate(nvs_handle_t h) {
    pm_v1_t v;
    for (int s = 0; s < PM_V1_SLOTS; s++) {
        char key[12];
        snprintf(key, sizeof(key), "pin_d%d_fn", s);
        if (nvs_get_i32(h, key, &v.stored[s]) != ESP_OK) v.stored[s] = -1;
    }
    s_pinmap_migrated = true;
    /* No v1 key at all (fresh or factory-reset NVS): nothing to carry over —
     * the v2 schema defaults stand, so a default changed after v2 (bench d2 =
     * pir.2, #129) survives a factory reset instead of being overwritten by
     * the frozen v1 table. */
    if (!pm_v1_any_stored(&v)) return;
#if CONFIG_CHYTRA_BUDKA_BENCH_PINMAP   /* bench build: its own v1 defaults */
    const bool dbg = true;
#else
    const bool dbg = false;
#endif
    uint32_t want = pm_v1_hash(&v, dbg), have = 0;
    (void)nvs_get_u32(h, "pinmap_src", &have);
    if (have == want) return;

    pm_migrated_t m;
    pm_migrate_v1(&v, dbg, &m);
    for (int s = 0; s < PM_V1_SLOTS; s++) {
        char key[16], val[PM_FN_MAX];
        slot_key(s, "", key);
        pm_format_fn(m.map.fn[s], val);
        store_raw_str(h, key, val);
    }
    if (m.oled_rail) {
        int oi = find_entry("oled_pwr");
        s_cache[oi].i = m.oled_rail;
        (void)nvs_set_i32(h, "oled_pwr", m.oled_rail);
        /* pwrN_mode = demand arrives with the rails (#85); until then the
         * rail behaves as the v1 oled_pwr pin did. */
    }
    esp_err_t e = nvs_set_u32(h, "pinmap_src", want);
    if (e == ESP_OK) e = nvs_set_u8(h, "pinmap_v", 2);
    if (e == ESP_OK) e = nvs_commit(h);
    if (e != ESP_OK) s_pinmap_migrated = false;   /* retried next boot */
    ESP_LOGW(TAG, "pin map migrated from v1 (%s build%s%s): marker %s", dbg ? "bench" : "release",
             m.unknown ? ", unknown ordinals → none" : "",
             m.oled_rail ? ", oled_pwr → power rail" : "", esp_err_to_name(e));
}

/* soil_dry_mv / soil_wet_mv (v0.19 and older) → soil1_dry / soil1_wet
 * (PINMAP_V2 §8.4, #86). Copied verbatim once, only while the new key is
 * absent, so an operator's later soil1_* write always wins and a rollback's
 * edit of the old key is not re-imported. The old keys stay in NVS (read
 * only); a later release that drops this migration can erase them. */
static void soil_cal_migrate(nvs_handle_t h) {
    static const char *const MAP[][2] = {{"soil_dry_mv", "soil1_dry"}, {"soil_wet_mv", "soil1_wet"}};
    bool wrote = false;
    for (size_t k = 0; k < sizeof(MAP) / sizeof(MAP[0]); k++) {
        int32_t v;
        if (nvs_find_key(h, MAP[k][1], NULL) == ESP_OK ||
            nvs_get_i32(h, MAP[k][0], &v) != ESP_OK)
            continue;
        int i = find_entry(MAP[k][1]);
        if (i < 0) continue;
        if (nvs_set_i32(h, MAP[k][1], v) != ESP_OK) continue;
        s_cache[i].i = v;
        wrote = true;
        ESP_LOGW(TAG, "migrated %s=%" PRId32 " → %s", MAP[k][0], v, MAP[k][1]);
    }
    if (wrote) (void)nvs_commit(h);
}

/* Boot audit (advisory, never mutates NVS): the resolved map's warnings and
 * refusals, so a "won't wake" / "no gauge" board is one grep away. */
static void pinmap_audit(void) {
    pm_ctx_t c;
    build_ctx(&c);
    build_map(&s_boot_map);
    pm_resolve(&c, &s_boot_map, cache_int("pump_max_on"), &s_boot_res);
    int sda = 0, scl = 0;
    for (int s = 0; s < PM_SLOTS; s++) {
        pm_fn_t f = s_boot_map.fn[s];
        if (f.kind == PK_NONE) continue;
        char name[PM_SLOT_NAME_MAX], fn[PM_FN_MAX];
        pm_slot_name(s, name);
        pm_format_fn(f, fn);
        if (!s_boot_res.available[s])
            ESP_LOGW(TAG, "pin-map: %s=%s UNAVAILABLE (%s)", name, fn,
                     (s_boot_res.warn[s] & PM_W_DUPLICATE) ? "duplicate"
                                                           : pm_check_set(&c, s, f).why);
        else if (s_boot_res.warn[s])
            ESP_LOGW(TAG, "pin-map: %s=%s warnings 0x%04x", name, fn, s_boot_res.warn[s]);
        if (s_boot_res.available[s] && f.kind == PK_I2C0_SDA) sda++;
        if (s_boot_res.available[s] && f.kind == PK_I2C0_SCL) scl++;
    }
    if (sda != 1 || scl != 1)
        ESP_LOGE(TAG, "pin-map: primary I2C bus0 mis-configured (%d sda, %d scl) — the "
                      "gauge/SHT41/charger bus will not come up", sda, scl);
}

/* ---- public API ------------------------------------------------------ */
esp_err_t app_config_init(void) {
    if (s_inited) return ESP_OK;
    /* Boot-time guard against silently-broken NVS keys. NVS rejects any
     * key longer than NVS_KEY_NAME_MAX_SIZE - 1 (= 15) with
     * ESP_ERR_NVS_KEY_TOO_LONG. The setter chain handles that as a
     * regular write error, but the symptom in the field is invisible:
     * cache stays at the previous (default) value, retained state echo
     * isn't published, and the HA toggle silently snaps back. We've been
     * burned twice (capture_led_enabled=19ch, reed_debounce_ms=16ch)
     * before this check existed. Loud ESP_LOGE so a dev catches it on
     * the first serial boot of a new key; no abort because we don't
     * want to brick a field unit if somehow an over-limit key slips
     * through to OTA. */
    bool any_bad = false;
    for (size_t i = 0; i < N_ENTRIES; i++) {
        size_t klen = strlen(SCHEMA[i].key);
        if (klen > NVS_KEY_NAME_MAX_SIZE - 1) {
            ESP_LOGE(TAG, "schema bug: key '%s' is %u chars, NVS max is %d "
                          "— every nvs_set will fail, rename in SCHEMA[]",
                     SCHEMA[i].key, (unsigned)klen,
                     (int)(NVS_KEY_NAME_MAX_SIZE - 1));
            any_bad = true;
        }
    }
    if (any_bad) {
        ESP_LOGE(TAG, "one or more NVS keys are unwritable — see above");
    }

    /* Slot-table sanity: every native slot must be a pin the ESP32-S3 lets
     * us drive (a future "d11 = GPIO0" would brick on first boot).
     * d8..d10 are the SD pins — legal slots, refused while sd_enabled. */
    for (int slot = 0; slot < PM_NATIVE_SLOTS; slot++) {
        int gpio = pm_slot_gpio(slot);
        if (slot < 8 && pin_is_hardware_reserved(gpio))
            ESP_LOGE(TAG, "slot table bug: d%d -> GPIO%d is hardware-reserved", slot, gpio);
    }
    /* T_STR entries get their pool slots. */
    for (size_t i = 0; i < N_ENTRIES; i++) {
        if (SCHEMA[i].type != T_STR) continue;
        if (s_n_str >= STR_POOL) {
            ESP_LOGE(TAG, "schema bug: more T_STR keys than STR_POOL (%d)", STR_POOL);
            break;
        }
        s_cache[i].i = s_n_str++;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open: %s — using defaults", esp_err_to_name(err));
        for (size_t i = 0; i < N_ENTRIES; i++) set_default(i);
    } else {
        for (size_t i = 0; i < N_ENTRIES; i++) load_from_nvs((int)i, h);
        pinmap_migrate(h);
        soil_cal_migrate(h);
        nvs_close(h);
    }
    s_inited = true;
    /* Seed the live UI language from the persisted knob so the first page
     * render (and HA discovery) matches NVS, not just the LANG_CS default. */
    i18n_set_lang((i18n_lang_t)app_config_get_int("ui_lang"));
    for (size_t i = 0; i < N_ENTRIES; i++) {
        char buf[24];
        format_value((int)i, buf, sizeof(buf));
        ESP_LOGI(TAG, "  %s = %s", SCHEMA[i].key, buf);
    }
    pinmap_audit();
    return ESP_OK;
}

esp_err_t app_config_reset_defaults(void) {
    /* Wipe the cb_cfg namespace and restore every cached value to its
     * schema default. Recovers a wedged config (e.g. mode_override=3 Safe,
     * which disables the audio path so it can't be undone over a degraded
     * link) without a reflash. Callers typically reboot afterward so
     * pin-map + apply-on-change side effects re-run cleanly from a known
     * state. WiFi creds + TLS certs live in their own namespaces and are
     * NOT touched here (see wifi_store / tls_store). */
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_all(h);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "reset_defaults: nvs erase: %s", esp_err_to_name(err));
        return err;
    }
    pinmap_guard_forget();   /* no restore of what was reset (#203), no stale "tried" (#210) */
    for (size_t i = 0; i < N_ENTRIES; i++) set_default(i);
    ESP_LOGW(TAG, "config reset to schema defaults (cb_cfg erased)");
    /* Reflect the reset in HA even if the caller doesn't reboot. */
    app_config_publish_state_all();
    return ESP_OK;
}

/* Human-readable resolution for an esp_camera framesize index (only the
 * useful >= VGA range; sub-VGA indices are junk on the OV3660). NULL for
 * indices we don't surface in the dropdown. */
static const char *framesize_label(int v) {
    switch (v) {
        case 10: return "VGA 640×480 (4:3)";
        case 11: return "SVGA 800×600 (4:3)";
        case 12: return "XGA 1024×768 (4:3)";
        case 13: return "HD 1280×720 (16:9)";
        case 14: return "SXGA 1280×1024 (5:4)";
        case 15: return "UXGA 1600×1200 (4:3)";
        default: return NULL;
    }
}

/* ── Knob metadata: group + Czech label, ONE source (#77) ─────────────────
 *
 * Drives the board's /config (sections + labels), the HA discovery friendly
 * names, and the retained <id>/meta/... topics the manager renders its own
 * config page from (#78) — so a knob is grouped and named in exactly one
 * place. The English label is SCHEMA[].name; Czech lives here. Order within a
 * group = SCHEMA order; group order = CFG_GROUPS order. Keyed by name (not
 * index-aligned), so a schema entry missing here lands in "other" with its
 * English name instead of desyncing. Group ids are a stable contract with
 * the manager — never rename one. */
static const struct {
    const char *id, *cs, *en;
} CFG_GROUPS[] = {
    {"mode",    "Režim + napájení", "Mode + power"},
    {"camera",  "Kamera",           "Camera"},
    {"audio",   "Zvuk",             "Audio"},
    {"sensors", "Senzory",          "Sensors"},
    {"display", "Displej + LED",    "Display + LEDs"},
    {"storage", "SD karta",         "SD card"},
    {"net",     "OTA + Bluetooth",  "OTA + Bluetooth"},
    {"pins",    "Piny + UART",      "Pins + UART"},
    {"other",   "Ostatní",          "Other"},
};
#define N_GROUPS ((int)(sizeof(CFG_GROUPS) / sizeof(CFG_GROUPS[0])))
#define GROUP_OTHER (N_GROUPS - 1)

static const struct {
    const char *key, *grp, *cs;
} KNOB_META[] = {
    {"power_profile",  "mode",    "Profil napájení"},
    {"tlm_max_s",      "mode",    "Perioda telemetrie (max)"},
    {"tlm_mid_s",      "mode",    "Perioda telemetrie (active/eco)"},
    {"tlm_low_s",      "mode",    "Perioda telemetrie (sentinel)"},
    {"wifi_listen_iv", "mode",    "WiFi listen interval"},
    {"soc_max_en",     "mode",    "SOC pro Max"},
    {"soc_act_en",     "mode",    "SOC pro Active"},
    {"soc_eco_en",     "mode",    "SOC pro Eco"},
    {"soc_hib_en",     "mode",    "SOC pro hibernaci (0=vyp)"},
    {"ds_sleep_s",     "mode",    "Hibernace: interval probuzení"},
    {"ds_wake_s",      "mode",    "Hibernace: okno probuzení"},
    {"ds_pir_win_s",   "mode",    "Hibernace: okno po PIR"},
    {"ds_pir_photo",   "mode",    "Hibernace: fotka při PIR"},
    {"ds_ota_every",   "mode",    "Hibernace: kontrola OTA každých"},
    {"ds_settle_ms",   "mode",    "Hibernace: dotečení MQTT"},
    {"ota_min_soc",    "mode",    "OTA min. nabití baterie"},
    {"ina_shunt_mohm", "mode",    "INA226 bočník"},
    {"bq_ichg_ma",     "mode",    "Nabíjecí proud"},
    {"bq_chg_allow",   "mode",    "Nabíjení povoleno"},
    {"bat_cut_mv",     "mode",    "Odpojení baterie (hibernace)"},
    {"bat_wake_mv",    "mode",    "Návrat z odpojení baterie"},
    {"mdns_enabled",   "net",     "mDNS (cb-ID.local)"},
    {"cam_enabled",    "camera",  "Kamera zapnuta"},
    {"tlapse_min",     "camera",  "Interval timelapse"},
    {"cam_rotate_180", "camera",  "Otočení kamery 180°"},
    {"cam_framesize",  "camera",  "Rozlišení kamery (foto)"},
    {"cam_quality",    "camera",  "JPEG kvalita kamery (foto)"},
    {"mjpg_framesize", "camera",  "Rozlišení MJPEG (stream)"},
    {"mjpg_quality",   "camera",  "JPEG kvalita MJPEG (stream)"},
    {"cam_brightness", "camera",  "Jas kamery"},
    {"cam_contrast",   "camera",  "Kontrast kamery"},
    {"cam_saturation", "camera",  "Sytost kamery"},
    {"cam_sharpness",  "camera",  "Ostrost kamery"},
    {"cam_ae_level",   "camera",  "Korekce expozice"},
    {"cam_wb_mode",    "camera",  "Vyvážení bílé (0 auto / 1 slunce / 2 zataženo / 3 kancelář / 4 doma)"},
    {"cam_special_fx", "camera",  "Efekt (0 žádný / 2 odstíny šedi / 6 sépie)"},
    {"cam_gainceil",   "camera",  "Strop zesílení (0=2x .. 6=128x; víc = světlejší + šum za šera)"},
    {"ir_led_enabled", "camera",  "IR LED zapnuta"},
    {"ir_agc_thresh",  "camera",  "IR AGC práh (tma)"},
    {"ir_level",       "camera",  "Síla IR přisvícení"},
    {"cap_led_en",     "camera",  "LED blesku zapnuta"},
    {"cap_beep_en",    "camera",  "Pípnutí při focení"},
    {"vad_enabled",    "audio",   "VAD zapnuto"},
    {"vad_thr_dbfs",   "audio",   "VAD práh"},
    {"vad_burst_ms",   "audio",   "VAD délka záznamu"},
    {"vad_rearm_ms",   "audio",   "VAD prodleva"},
    {"audio_on_h",     "audio",   "Zvuk aktivní od (hodina)"},
    {"audio_off_h",    "audio",   "Zvuk aktivní do (hodina)"},
    {"flac_enabled",   "audio",   "FLAC kódování"},
    {"spkr_tone",      "audio",   "Tónový režim (pasivní reproduktor)"},
    {"buzzer_vol",     "audio",   "Hlasitost bzučáku"},
    {"pir_enabled",    "sensors", "PIR zapnut"},
    {"reed_enabled",   "sensors", "Jazýčkový kontakt zapnut"},
    {"reed_db_ms",     "sensors", "Debounce jazýčkového kontaktu"},
    {"log_ring_level", "other",   "Úroveň vzdáleného logu"},
    {"sonar_enabled",  "sensors", "Ultrazvuk zapnut"},
    {"sonar_poll_s",   "sensors", "Ultrazvuk: perioda měření"},
    {"sonar_trig_cm",  "sensors", "Ultrazvuk: spouštění fotky (0=vyp)"},
    {"sonar_clear_cm", "sensors", "Ultrazvuk: práh volna (0=vyp)"},
    {"soil_enabled",   "sensors", "Půdní vlhkost zapnuta"},
    {"soil_poll_s",    "sensors", "Půdní vlhkost: perioda měření"},
    {"soil1_dry",      "sensors", "Půda 1: kalibrace (sucho)"},
    {"soil1_wet",      "sensors", "Půda 1: kalibrace (mokro)"},
    {"soil1_5v",       "sensors", "Půda 1: port v režimu 5 V"},
    {"soil2_dry",      "sensors", "Půda 2: kalibrace (sucho)"},
    {"soil2_wet",      "sensors", "Půda 2: kalibrace (mokro)"},
    {"soil2_5v",       "sensors", "Půda 2: port v režimu 5 V"},
    {"soil3_dry",      "sensors", "Půda 3: kalibrace (sucho)"},
    {"soil3_wet",      "sensors", "Půda 3: kalibrace (mokro)"},
    {"soil3_5v",       "sensors", "Půda 3: port v režimu 5 V"},
    {"soil4_dry",      "sensors", "Půda 4: kalibrace (sucho)"},
    {"soil4_wet",      "sensors", "Půda 4: kalibrace (mokro)"},
    {"soil4_5v",       "sensors", "Půda 4: port v režimu 5 V"},
    {"soil_min_mv",    "sensors", "Půda: pod tímto mV „bez čtení“ (nikdy nezalévá)"},
    {"pump_max_s",     "sensors", "Čerpadlo: max. doba běhu"},
    {"pump_dose_s",    "sensors", "Čerpadlo: dávka při automatice"},
    {"pump_gap_min",   "sensors", "Čerpadlo: min. rozestup dávek"},
    {"pump_max_on",    "sensors", "Čerpadla: max. zapnutých najednou"},
    {"pump1_on",       "sensors", "Čerpadlo 1: zalévat pod % (0=vyp)"},
    {"pump1_off",      "sensors", "Čerpadlo 1: přestat při %"},
    {"pump2_on",       "sensors", "Čerpadlo 2: zalévat pod % (0=vyp)"},
    {"pump2_off",      "sensors", "Čerpadlo 2: přestat při %"},
    {"pump3_on",       "sensors", "Čerpadlo 3: zalévat pod % (0=vyp)"},
    {"pump3_off",      "sensors", "Čerpadlo 3: přestat při %"},
    {"pump4_on",       "sensors", "Čerpadlo 4: zalévat pod % (0=vyp)"},
    {"pump4_off",      "sensors", "Čerpadlo 4: přestat při %"},
    {"level_enabled",  "sensors", "Čidlo hladiny vody"},
    {"level_thr_mv",   "sensors", "Hladina vody: práh"},
    {"oled_enabled",   "display", "OLED displej"},
    {"oled_sleep_s",   "display", "OLED spořič"},
    {"oled_rot",       "display", "Otočení OLED (°)"},
    {"status_led_en",  "display", "Stavová LED zapnuta"},
    {"status_led_dbg", "display", "Stavová LED debug vzory"},
    {"sd_autoprune",   "storage", "SD automatický úklid"},
    {"sd_min_free",    "storage", "SD min. volno"},
    {"sd_keep_days",   "storage", "SD ponechat dní"},
    {"ota_enabled",    "net",     "OTA aktualizace"},
    {"ble_enabled",    "net",     "BLE skenování měřáků"},
    {"board",          "pins",    "Typ desky"},
    {"sd_enabled",     "storage", "SD karta zapnuta (vypnuto uvolní d8..d10)"},
    {"xp_poll_ms",     "pins",    "Perioda čtení vstupů expanderu"},
    {"oled_pwr",       "display", "Napájecí větev OLED (0 = nespínáno)"},
    {"mc_pwr",         "pins",    "Napájecí větev rádia MeshCore (0 = nespínáno)"},
    {"pwr1_mode",      "pins",    "Napájecí větev 1 — režim"},
    {"pwr2_mode",      "pins",    "Napájecí větev 2 — režim"},
    {"pwr3_mode",      "pins",    "Napájecí větev 3 — režim"},
    {"pwr4_mode",      "pins",    "Napájecí větev 4 — režim"},
    {"pwr5_mode",      "pins",    "Napájecí větev 5 — režim"},
    {"pwr6_mode",      "pins",    "Napájecí větev 6 — režim"},
    {"pwr7_mode",      "pins",    "Napájecí větev 7 — režim"},
    {"pwr8_mode",      "pins",    "Napájecí větev 8 — režim"},
    {"uart_baud",      "pins",    "UART baud"},
    {"ui_lang",        "other",   "Jazyk UI"},
};
#define N_META ((int)(sizeof(KNOB_META) / sizeof(KNOB_META[0])))

static int meta_of(const char *key) {
    for (int j = 0; j < N_META; j++)
        if (strcmp(KNOB_META[j].key, key) == 0) return j;
    return -1;
}

/* Group index of schema entry idx ("other" when the key has no metadata).
 * The ~180 pin map knobs (pin_<slot>[_inv|_pwr], xpK_*) are grouped by
 * prefix instead of a row each; their label is the schema's own. */
static int group_of(int idx) {
    const char *key = SCHEMA[idx].key;
    int m = meta_of(key);
    const char *grp = m >= 0 ? KNOB_META[m].grp
                    : (strncmp(key, "pin_", 4) == 0 || strncmp(key, "xp", 2) == 0) ? "pins"
                                                                                  : NULL;
    if (grp)
        for (int g = 0; g < N_GROUPS; g++)
            if (strcmp(CFG_GROUPS[g].id, grp) == 0) return g;
    return GROUP_OTHER;
}

static const char *label_in(int idx, i18n_lang_t lang) {
    int m = meta_of(SCHEMA[idx].key);
    return (lang == LANG_CS && m >= 0 && KNOB_META[m].cs) ? KNOB_META[m].cs : SCHEMA[idx].name;
}

/* Friendly name for schema entry idx in the current language. Used by the
 * /config form and HA discovery, so a ui_lang flip relabels both (and on the
 * board's web pages, a ?lang= / cookie override applies — #73). */
static const char *schema_name(int idx) { return label_in(idx, i18n_get_lang()); }

int app_config_group_count(void) { return N_GROUPS; }

const char *app_config_group_label(int g) {
    if (g < 0 || g >= N_GROUPS) return "";
    return i18n_get_lang() == LANG_CS ? CFG_GROUPS[g].cs : CFG_GROUPS[g].en;
}

int app_config_group_at(size_t i) { return i < N_ENTRIES ? group_of((int)i) : GROUP_OTHER; }

/* JSON string body with " and \ escaped (labels are plain UTF-8 text). */
static void json_esc(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (; *in && o + 2 < cap; in++) {
        if (*in == '"' || *in == '\\') out[o++] = '\\';
        out[o++] = *in;
    }
    out[o] = 0;
}

void app_config_publish_meta(void) {
    if (!mqtt_is_connected()) { mqtt_mark_resync(); return; }
    const char *base = mqtt_topic_base();
    char topic[96], cs[160], en[160];
    /* meta/pins (#127): the pin editor's rules, from the validator's own
     * tables. ~2.3 KB, PSRAM. */
    {
        char *pins = heap_caps_malloc(PM_META_CAP, MALLOC_CAP_SPIRAM);
        size_t pn = pins ? pm_meta_json(pins, PM_META_CAP) : 0;
        snprintf(topic, sizeof(topic), "%s/meta/pins", base);
        if (pn)
            mqtt_pub_state(topic, pins);
        else
            ESP_LOGE(TAG, "meta/pins: %s", pins ? "buffer too small" : "no memory");
        free(pins);
    }
    /* Groups, in display order, one retained message (~450 B for 9 groups:
     * its own heap buffer, the per-knob one below is smaller). */
    const size_t gcap = 1024;
    char *groups = malloc(gcap);
    if (groups) {
        size_t n = (size_t)snprintf(groups, gcap, "[");
        for (int g = 0; g < N_GROUPS && n < gcap; g++)
            n = text_appendf(groups, gcap, n, "%s{\"id\":\"%s\",\"cs\":\"%s\",\"en\":\"%s\"}",
                          g ? "," : "", CFG_GROUPS[g].id, CFG_GROUPS[g].cs, CFG_GROUPS[g].en);
        if (n < gcap) n = text_appendf(groups, gcap, n, "]");
        snprintf(topic, sizeof(topic), "%s/meta/cfg_groups", base);
        if (n < gcap)
            mqtt_pub_state(topic, groups);
        else   /* never publish cut-off JSON: the manager would reject it */
            ESP_LOGE(TAG, "meta/cfg_groups: %u B buffer too small", (unsigned)gcap);
        free(groups);
    }
    /* One retained message per knob: a single change doesn't resend all.
     * Since #134 it also carries the knob's schema (t, min/max/step, opt,
     * re/len, w), so the manager can build its editor from meta alone — the
     * wiring keys have no editable HA entity any more. Heap buffer: a select's
     * option list plus two labels outgrow a stack one. */
    const size_t bcap = KNOB_META_BODY_CAP;  /* + def, dcs/den (#187) */
    char *body = malloc(bcap);
    char *desc = malloc(2 * KNOB_DESC_MAX);  /* one escaped description */
    if (!body || !desc) {
        ESP_LOGE(TAG, "meta/cfg: no memory");
        free(body);
        free(desc);
        return;
    }
    int order[N_GROUPS] = {0};
    for (size_t i = 0; i < N_ENTRIES; i++) {
        const cfg_entry_t *e = &SCHEMA[i];
        snprintf(topic, sizeof(topic), "%s/meta/cfg/%s", base, e->key);
        if (!key_live((int)i)) {
            mqtt_pub_state(topic, "");   /* unmapped slot: drop its manager row */
            continue;
        }
        int g = group_of((int)i);
        json_esc(label_in((int)i, LANG_CS), cs, sizeof(cs));
        json_esc(label_in((int)i, LANG_EN), en, sizeof(en));
        size_t k = 0;
#define META_ADD(...)                                                            \
        do {                                                                     \
            if (k < bcap) k = text_appendf(body, bcap, k, __VA_ARGS__); \
        } while (0)
        META_ADD("{\"g\":\"%s\",\"o\":%d,\"cs\":\"%s\",\"en\":\"%s\"", CFG_GROUPS[g].id,
                 order[g]++, cs, en);
        if (e->unit) META_ADD(",\"u\":\"%s\"", e->unit);
        int n_lab = 0;
        const char *const *lab = enum_labels(e->key, &n_lab);
        if (!lab && strcmp(e->key, "power_profile") == 0) {
            lab = POWER_PROFILE_LABELS;
            n_lab = (int)POWER_PROFILE_N;
        }
        if (lab) {
            META_ADD(",\"t\":\"select\",\"opt\":[");
            for (int o = 0; o < n_lab; o++) META_ADD("%s\"%s\"", o ? "," : "", lab[o]);
            META_ADD("]");
        } else if (e->type == T_BOOL) {
            META_ADD(",\"t\":\"bool\"");
        } else if (e->type == T_STR) {
            META_ADD(",\"t\":\"text\",\"re\":\"^[a-z0-9_]+(\\\\.[1-8])?$\",\"len\":%d",
                     PM_FN_MAX - 1);
        } else if (e->type == T_FLOAT) {
            META_ADD(",\"t\":\"float\",\"min\":%g,\"max\":%g,\"step\":%g", (double)e->min,
                     (double)e->max, (double)e->step);
        } else {
            META_ADD(",\"t\":\"int\",\"min\":%d,\"max\":%d,\"step\":%d", (int)e->min,
                     (int)e->max, (int)e->step);
        }
        if (pm_cfg_is_wiring(e->key)) {
            META_ADD(",\"w\":true");
        } else {
            /* "def" (#187): the default in the manager's terms — a number, a
             * JSON bool, or for a select its option label (what state/cfg
             * echoes and cmd/cfg takes). Reset = send it back. None on wiring
             * knobs: their real default is the board preset, not this one. */
            if (lab) {
                int32_t d = e->def.i;
                if (d >= 0 && d < n_lab) META_ADD(",\"def\":\"%s\"", lab[d]);
            } else if (e->type == T_BOOL) {
                META_ADD(",\"def\":%s", e->def.b ? "true" : "false");
            } else if (e->type == T_FLOAT) {
                META_ADD(",\"def\":%g", (double)e->def.f);
            } else if (e->type == T_INT) {
                META_ADD(",\"def\":%d", (int)e->def.i);
            } else if (e->def.s) {
                json_esc(e->def.s, desc, 2 * KNOB_DESC_MAX);
                META_ADD(",\"def\":\"%s\"", desc);
            }
        }
        const knob_desc_t *kd = knob_desc_for(e->key);
        if (kd) {
            json_esc(kd->cs, desc, 2 * KNOB_DESC_MAX);
            META_ADD(",\"dcs\":\"%s\"", desc);
            json_esc(kd->en, desc, 2 * KNOB_DESC_MAX);
            META_ADD(",\"den\":\"%s\"", desc);
        }
        META_ADD("}");
#undef META_ADD
        if (k < bcap)
            mqtt_pub_state(topic, body);
        else   /* never publish cut-off JSON: the manager would reject it */
            ESP_LOGE(TAG, "meta/cfg/%s: %u B buffer too small", e->key, (unsigned)bcap);
    }
    free(body);
    free(desc);
}

size_t app_config_count(void) { return N_ENTRIES; }

const char *app_config_key_at(size_t i) {
    return (i < N_ENTRIES) ? SCHEMA[i].key : NULL;
}

bool app_config_form_row(size_t i, char *buf, size_t cap) {
    if (i >= N_ENTRIES || !buf || cap == 0 || !key_live((int)i)) return false;
    const cfg_entry_t *e = &SCHEMA[i];
    char cur[24];
    format_value((int)i, cur, sizeof(cur));
    /* Build with text_append (truncation-safe): the old `n = text_appendf(buf, * cap, n, …)` accumulator underflows `cap-n` to ~4 GB and scribbles past
     * `buf` the moment any single append would truncate. Worst-case row (the
     * pin-function <select>) fits 512 B today, but a longer label / extra pin
     * function would have flipped it to a stack smash. text_append clamps. */
    char  *p    = buf;
    size_t left = cap;
    text_append(&p, &left, "<p><label>%s<br>", schema_name((int)i));
    if (e->type == T_STR) {
        /* kind[.N] — a plain text field with the pattern; the rich editor
         * (kind dropdown + channel) is the manager's job (#82). */
        text_append(&p, &left,
                    "<input name=\"%s\" value=\"%s\" maxlength=%d "
                    "pattern=\"[a-z0-9_]+(\\.[1-8])?\" spellcheck=false> "
                    "<small>kind[.N]</small>",
                    e->key, cur, PM_FN_MAX - 1);
    } else if (e->type == T_BOOL) {
        text_append(&p, &left,
                    "<select name=\"%s\"><option%s>ON</option>"
                    "<option%s>OFF</option></select>",
                    e->key, strcmp(cur, "ON") == 0 ? " selected" : "",
                    strcmp(cur, "OFF") == 0 ? " selected" : "");
    } else if (strcmp(e->key, "power_profile") == 0) {
        text_append(&p, &left, "<select name=\"%s\">", e->key);
        for (size_t k = 0; k < POWER_PROFILE_N; k++)
            text_append(&p, &left, "<option%s>%s</option>",
                        strcmp(cur, POWER_PROFILE_LABELS[k]) == 0 ? " selected" : "",
                        POWER_PROFILE_LABELS[k]);
        text_append(&p, &left, "</select>");
    } else if (strcmp(e->key, "ui_lang") == 0) {
        /* Named language dropdown; option value is the i18n_lang_t int so the
         * form submits the enum and app_config_set_from_string stores it. */
        int curv = (int)strtol(cur, NULL, 10);
        text_append(&p, &left, "<select name=\"%s\">", e->key);
        for (int k = 0; k < LANG_COUNT; k++)
            text_append(&p, &left, "<option value=%d%s>%s</option>", k,
                        k == curv ? " selected" : "", I18N_LANG_NAMES[k]);
        text_append(&p, &left, "</select>");
    } else if (enum_labels(e->key, &(int){0})) {
        int n_lab;
        const char *const *lab = enum_labels(e->key, &n_lab);
        text_append(&p, &left, "<select name=\"%s\">", e->key);
        for (int fn = 0; fn < n_lab; fn++)
            text_append(&p, &left, "<option%s>%s</option>",
                        strcmp(cur, lab[fn]) == 0 ? " selected" : "", lab[fn]);
        text_append(&p, &left, "</select>");
    } else if (strcmp(e->key, "cam_framesize") == 0 ||
               strcmp(e->key, "mjpg_framesize") == 0) {
        /* Labelled resolution dropdown — the raw 0..15 index is meaningless. */
        int curv = (int)strtol(cur, NULL, 10);
        bool in_range = (curv >= 10 && curv <= 15);
        text_append(&p, &left, "<select name=\"%s\">", e->key);
        for (int v = 10; v <= 15; v++)
            text_append(&p, &left, "<option value=%d%s>%s</option>", v,
                        v == curv ? " selected" : "", framesize_label(v));
        if (!in_range) /* keep an out-of-range current value selectable */
            text_append(&p, &left,
                        "<option value=%d selected>index %d</option>", curv, curv);
        text_append(&p, &left, "</select>");
    } else {
        char mn[16], mx[16], st[16];
        if (e->type == T_FLOAT) {
            snprintf(mn, sizeof(mn), "%.2f", (double)e->min);
            snprintf(mx, sizeof(mx), "%.2f", (double)e->max);
            snprintf(st, sizeof(st), "%.2f", (double)e->step);
        } else {
            snprintf(mn, sizeof(mn), "%d", (int)e->min);
            snprintf(mx, sizeof(mx), "%d", (int)e->max);
            snprintf(st, sizeof(st), "%d", (int)e->step);
        }
        /* JPEG quality is "lower = better + bigger" — non-obvious, so hint it. */
        const char *hint = "";
        if (strcmp(e->key, "cam_quality") == 0 || strcmp(e->key, "mjpg_quality") == 0)
            hint = tr(STR_HINT_QUALITY);
        text_append(&p, &left,
                    "<span class=fld><input type=number name=\"%s\" value=\"%s\" min=%s max=%s "
                    "step=%s>%s%s%s</span>%s",
                    e->key, cur, mn, mx, st, (e->unit && e->unit[0]) ? "<span>" : "",
                    e->unit ? e->unit : "", (e->unit && e->unit[0]) ? "</span>" : "", hint);
    }
    text_append(&p, &left, "</label></p>");
    return true;
}

/* ---- Pin map lookups for the modules ------------------------------------
 *
 * Served from the boot snapshot (pin changes apply at reboot). Native pads
 * only: an expander slot is not a GPIO, so it never comes back here — the
 * modules that run on expander pins use the pin layer instead (#84 next
 * steps). Repeatable kinds come back in CHANNEL order (soil.1, soil.2, …),
 * which is what the v1 slot order meant. "oled_pwr" resolves to the pad of
 * the rail named by the `oled_pwr` knob. */
size_t app_config_pins_for(const char *fn_label, int *out, size_t out_max) {
    pm_fn_t want;
    size_t found = 0;
    if (strcmp(fn_label, "oled_pwr") == 0) {
        int rail = cache_int("oled_pwr");
        int s = rail ? pm_find(&s_boot_map, &s_boot_res, PK_POWER, rail) : -1;
        if (s >= 0 && pm_slot_is_native(s)) {
            if (out && out_max) out[0] = pm_slot_gpio(s);
            found = 1;
        }
        return found;
    }
    if (!pm_parse_fn(fn_label, &want) || want.kind == PK_NONE) return 0;
    int cap = pm_kind_cap(want.kind);
    for (int ch = cap ? 1 : 0; ch <= cap; ch++) {
        int s = pm_find(&s_boot_map, &s_boot_res, want.kind, ch);
        if (s < 0 || !pm_slot_is_native(s)) continue;
        if (out && found < out_max) out[found] = pm_slot_gpio(s);
        found++;
    }
    /* Capped when the caller gave a buffer (reed/pir size their instance
     * arrays by it); probe mode (out = NULL) returns the true count. */
    if (out && found > out_max) {
        ESP_LOGW(TAG, "fn '%s' mapped %zu× but the caller holds %zu — extra ignored", fn_label,
                 found, out_max);
        found = out_max;
    }
    return found;
}

int app_config_pin_for_first(const char *fn_label) {
    int gpio;
    return (app_config_pins_for(fn_label, &gpio, 1) > 0) ? gpio : -1;
}

bool app_config_pin_slot_info(int slot, int *gpio_out, const char **fn_label_out) {
    if (slot < 0 || slot >= PM_NATIVE_SLOTS) return false;
    if (gpio_out) *gpio_out = pm_slot_gpio(slot);
    if (fn_label_out) {
        char key[16];
        slot_key(slot, "", key);
        int idx = find_entry(key);
        *fn_label_out = idx >= 0 ? s_str[s_cache[idx].i] : "none";
    }
    return true;
}

int app_config_pin_slot_count(void) { return PM_NATIVE_SLOTS; }

bool app_config_pinmap(pm_map_t *map, pm_resolved_t *res, bool *migrated) {
    if (!s_inited) return false;
    if (map) *map = s_boot_map;
    if (res) *res = s_boot_res;
    if (migrated) *migrated = s_pinmap_migrated;
    return true;
}

bool app_config_get_str(const char *key, char *out, size_t cap) {
    int i = find_entry(key);
    if (i < 0 || SCHEMA[i].type != T_STR || !cap) return false;
    atomic_thread_fence(memory_order_acquire);
    snprintf(out, cap, "%s", s_str[s_cache[i].i]);
    return true;
}

/* Acquire fence pairs with the release fence in
 * app_config_set_from_string so a cross-core reader observes any
 * write that happened-before the setter's fence. See the setter for
 * rationale (compiler-ordering barrier, internal SRAM is HW-coherent). */
float app_config_get_float(const char *key) {
    int i = find_entry(key);
    if (i < 0 || SCHEMA[i].type != T_FLOAT) return 0.0f;
    atomic_thread_fence(memory_order_acquire);
    return s_cache[i].f;
}
bool app_config_is_set(const char *key) {
    nvs_handle_t h;
    if (find_entry(key) < 0 || nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return false;
    bool set = nvs_find_key(h, key, NULL) == ESP_OK;
    nvs_close(h);
    return set;
}

int32_t app_config_get_int(const char *key) {
    int i = find_entry(key);
    if (i < 0 || SCHEMA[i].type != T_INT) return 0;
    atomic_thread_fence(memory_order_acquire);
    return s_cache[i].i;
}
bool app_config_get_bool(const char *key) {
    int i = find_entry(key);
    if (i < 0 || SCHEMA[i].type != T_BOOL) return false;
    atomic_thread_fence(memory_order_acquire);
    return s_cache[i].b;
}

/* Why the last app_config_set_from_string() refused, for the cmd/cfg
 * refusal echo (state/cfg_err, #164). Set only on a refusal. */
static char s_set_err[112];
const char *app_config_last_set_error(void) { return s_set_err; }
#define SET_FAIL(...) \
    do { snprintf(s_set_err, sizeof(s_set_err), __VA_ARGS__); return ESP_ERR_INVALID_ARG; } while (0)

esp_err_t app_config_set_from_string(const char *key, const char *value) {
    s_set_err[0] = 0;
    int idx = find_entry(key);
    if (idx < 0) {
        snprintf(s_set_err, sizeof(s_set_err), "unknown key");
        return ESP_ERR_NOT_FOUND;
    }
    const cfg_entry_t *e = &SCHEMA[idx];

    /* Parse + range-check into a local. Don't touch the cache yet —
     * if NVS persist fails we don't want callers to see a phantom "OK"
     * with a value that won't survive reboot. */
    cfg_val_t parsed = {0};
    char *end = NULL;
    char str_canon[PM_FN_MAX] = "";
    switch (e->type) {
        case T_STR: {
            /* pin_<slot> = "kind[.N]": parse, canonicalise ("soil" →
             * "soil.1"), then the set-time rules for THIS pin only (§5).
             * Duplicates across slots are resolved at boot, so swapping two
             * channels never gets refused halfway. */
            pm_fn_t f;
            if (!pm_parse_fn(value, &f)) {
                ESP_LOGW(TAG, "set %s = '%s': not a pin function (kind[.N], N = 1..cap)", key,
                         value);
                SET_FAIL("not a pin function (kind[.N], N = 1..cap)");
            }
            int slot = pin_knob_slot(key, "");
            if (slot >= 0) {
                pm_ctx_t c;
                build_ctx(&c);
                pm_check_t ck = pm_check_set(&c, slot, f);
                if (ck.verdict == PM_REFUSE) {
                    ESP_LOGW(TAG, "set %s = %s: refused — %s", key, value, ck.why);
                    SET_FAIL("%s", ck.why);
                }
                if (ck.warn)
                    ESP_LOGW(TAG, "set %s = %s: accepted with warnings 0x%04x (see state/pins)",
                             key, value, ck.warn);
            }
            pm_format_fn(f, str_canon);
            break;
        }
        case T_FLOAT: {
            parsed.f = strtof(value, &end);
            /* `!(x >= min && x <= max)` rather than `x < min || x > max`
             * so NaN fails the range check — both comparisons against
             * NaN return false, which the bare `< || >` form accepts as
             * "in range". strtof returns NaN for "nan" / "NaN" and inf
             * for "inf" / "Infinity"; both would silently corrupt the
             * VAD threshold or any other float knob. */
            if (end == value || !(parsed.f >= e->min && parsed.f <= e->max))
                SET_FAIL("not a number in %g..%g", (double)e->min, (double)e->max);
            break;
        }
        case T_INT: {
            long v;
            /* power_profile accepts the named labels (HA select sends
             * "auto"/"max"/"active"/"eco"/"sentinel"/"hibernate") plus the
             * raw int for scripts that do `mosquitto_pub … -m 4`. Label
             * match takes precedence so a future user-renamed schema label
             * doesn't get misinterpreted as a number. */
            if (strcmp(e->key, "power_profile") == 0) {
                v = -1;
                for (size_t i = 0; i < POWER_PROFILE_N; i++) {
                    if (strcmp(value, POWER_PROFILE_LABELS[i]) == 0) {
                        v = (long)i;
                        break;
                    }
                }
                if (v < 0) {
                    v = strtol(value, &end, 10);
                    if (end == value) SET_FAIL("not a profile name or number");
                }
            } else if (enum_labels(e->key, &(int){0})) {
                /* board / pwrN_mode / xpK_type: accept the label ("rev4",
                 * "tca9534", …) from HA select; fall back to the raw enum
                 * int for scripts that want it numeric. Same pattern as
                 * power_profile. */
                int n_lab;
                const char *const *lab = enum_labels(e->key, &n_lab);
                v = -1;
                for (int k = 0; k < n_lab; k++)
                    if (strcmp(value, lab[k]) == 0)
                        v = k;
                if (v < 0) {
                    v = strtol(value, &end, 10);
                    if (end == value) SET_FAIL("not one of the options");
                }
            } else {
                v = strtol(value, &end, 10);
                if (end == value) SET_FAIL("not a number");
            }
            if (v < (long)e->min || v > (long)e->max)
                SET_FAIL("out of range %ld..%ld", (long)e->min, (long)e->max);
            parsed.i = (int32_t)v;

            /* Expander config: type/address range, the OLED, clashes. */
            int xk = xp_knob(e->key, "type");
            int xa = xp_knob(e->key, "addr");
            if (xk || xa) {
                pm_ctx_t c;
                build_ctx(&c);
                int k = xk ? xk : xa;
                pm_xp_type_t t = xk ? (pm_xp_type_t)parsed.i : c.xp_type[k];
                uint8_t ad = xa ? (uint8_t)parsed.i : c.xp_addr[k];
                const char *why = pm_check_xp(&c, k, t, ad);
                if (why) {
                    ESP_LOGW(TAG, "set %s: refused — %s", e->key, why);
                    SET_FAIL("%s", why);
                }
            }
            break;
        }
        case T_BOOL: {
            /* Strict whitelist for both directions. Previously the parse
             * was "ON/1/true → true, anything else → false", which meant
             * a typo'd "OFFF" or stdin-piped "OFF\n" silently flipped
             * the entity OFF without an error. Now garbage is rejected
             * so an operator's broken command surfaces in the cfg log
             * line ("set X: invalid payload") instead of doing the
             * wrong thing quietly. */
            bool truthy = (strcasecmp(value, "ON")   == 0 ||
                           strcmp(value, "1")        == 0 ||
                           strcasecmp(value, "true") == 0);
            bool falsy  = (strcasecmp(value, "OFF")   == 0 ||
                           strcmp(value, "0")         == 0 ||
                           strcasecmp(value, "false") == 0);
            if (!truthy && !falsy) SET_FAIL("not ON/OFF");
            parsed.b = truthy;
            break;
        }
    }

    /* Skip the write path entirely when the value is unchanged. IDF's
     * NVS does its own pre-write compare and won't actually rewrite a
     * flash entry whose bytes match, but the open/set/commit/close
     * cycle still costs a few ms + we'd needlessly re-run
     * apply_side_effects (audio_apply_config kicks a VAD reconfig req
     * which audio_task on CPU1 picks up on its next pump iteration —
     * harmless, but pointless when nothing changed). HA automations
     * that mirror the current state on a schedule (or that round-trip
     * through state→cmd via someone's misconfigured node-RED flow)
     * would otherwise saturate the cmd path. Re-publish state once so
     * a stale retained value (e.g. broker just restarted with a clean
     * store) gets a fresh echo. */
    bool unchanged = false;
    switch (e->type) {
        case T_FLOAT: unchanged = (s_cache[idx].f == parsed.f); break;
        case T_INT:   unchanged = (s_cache[idx].i == parsed.i); break;
        case T_BOOL:  unchanged = (s_cache[idx].b == parsed.b); break;
        case T_STR:   unchanged = strcmp(s_str[s_cache[idx].i], str_canon) == 0; break;
    }
    if (unchanged) {
        board_reboot_push();   /* an echo-only set is still part of the batch */
        publish_state(idx);
        return ESP_OK;
    }

    /* Persist first; commit to cache only on success. */
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set %s: nvs_open failed: %s",
                 e->key, esp_err_to_name(err));
        snprintf(s_set_err, sizeof(s_set_err), "storage error: %s", esp_err_to_name(err));
        return err;
    }
    switch (e->type) {
        case T_FLOAT: {
            uint32_t blob;
            memcpy(&blob, &parsed.f, sizeof(float));
            err = nvs_set_u32(h, e->key, blob);
            break;
        }
        case T_INT:
            err = nvs_set_i32(h, e->key, parsed.i);
            break;
        case T_BOOL:
            err = nvs_set_u8(h, e->key, parsed.b ? 1 : 0);
            break;
        case T_STR:
            err = nvs_set_str(h, e->key, str_canon);
            break;
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set %s: nvs write failed: %s",
                 e->key, esp_err_to_name(err));
        snprintf(s_set_err, sizeof(s_set_err), "storage error: %s", esp_err_to_name(err));
        return err;
    }

    /* Persist succeeded — now commit to in-memory cache and announce.
     * Apply BEFORE publish so the state/cfg/<key> echo is a real "ready"
     * signal: a HIL test that publishes cmd/cfg/cam_framesize then waits
     * for the echo can immediately trigger a capture, confident the
     * sensor is already at the new framesize (not mid-reconfigure).
     *
     * Release fence after the cache write pairs with the acquire fence
     * in the getters so a cross-core reader (audio_task on CPU1 reading
     * vad_thr_dbfs while MQTT task on CPU0 writes it) can never see a
     * stale value carried over by compiler register-caching across
     * unrelated function calls. ESP32-S3's internal SRAM is hardware-
     * coherent across cores, so this is a *compiler*-ordering barrier,
     * not a cache flush. */
    if (e->type == T_STR)
        snprintf(s_str[s_cache[idx].i], PM_FN_MAX, "%s", str_canon);
    else
        s_cache[idx] = parsed;
    atomic_thread_fence(memory_order_release);
    apply_side_effects(idx);
    board_reboot_push();   /* no-op unless `board` changed this boot */
    publish_state(idx);

    char buf[24];
    format_value(idx, buf, sizeof(buf));
    ESP_LOGI(TAG, "set %s = %s", e->key, buf);
    return ESP_OK;
}

void app_config_publish_state_all(void) {
    if (!mqtt_is_connected()) return;
    for (size_t i = 0; i < N_ENTRIES; i++)
        if (key_live((int)i)) publish_state((int)i);
}

void app_config_publish_discovery(void) {
    if (!mqtt_is_connected()) { mqtt_mark_resync(); return; }

    const char *id     = device_id();
    const char *base   = mqtt_topic_base();
    const char *avail  = mqtt_topic_availability();
    const char *devblk = mqtt_device_block();

    char topic[160], payload[700];

    /* One-shot migration cleanup: empty-retained payload to the discovery
     * topics of keys removed/renamed in the power-model redesign, so HA drops
     * the orphan entities (otherwise stale sliders/switches linger next to the
     * new ones). Harmless to keep republishing — the topic is gone after the
     * first empty payload. {component, old_key}. */
    static const struct { const char *comp; const char *key; } REMOVED[] = {
        { "select", "mode_override" }, { "number", "mode_override" },
        { "switch", "pm_lightsleep" },
        { "number", "tlm_cont_s" },     { "number", "tlm_trig_s" },
        { "number", "tlm_safe_s" },
        { "number", "soc_cont_enter" }, { "number", "soc_cont_leave" },
        { "number", "soc_safe_enter" }, { "number", "soc_safe_leave" },
        /* pin map v2 (#84): the v1 int selects */
        { "select", "pin_d0_fn" }, { "select", "pin_d1_fn" }, { "select", "pin_d2_fn" },
        { "select", "pin_d3_fn" }, { "select", "pin_d4_fn" }, { "select", "pin_d5_fn" },
        { "select", "pin_d6_fn" }, { "select", "pin_d7_fn" },
        /* power rails (#85): the rev4 radio is power.<mc_pwr> now */
        { "select", "radio_power" },
        /* per-channel soil/pump knobs (#86) */
        { "number", "soil_dry_mv" }, { "number", "soil_wet_mv" },
        { "number", "soil_b_dry" },  { "number", "soil_b_wet" },
        { "number", "soil_c_dry" },  { "number", "soil_c_wet" },
        { "number", "soil_d_dry" },  { "number", "soil_d_wet" },
        { "number", "pump1_thr" },   { "number", "pump2_thr" },  { "number", "pump3_thr" },
    };
    for (size_t r = 0; r < sizeof(REMOVED) / sizeof(REMOVED[0]); r++) {
        snprintf(topic, sizeof(topic), "homeassistant/%s/%s/cfg_%s/config",
                 REMOVED[r].comp, id, REMOVED[r].key);
        mqtt_pub_discovery_raw(topic, "", 0);
        /* their retained state + #77 meta too, or the manager keeps phantom
         * rows (§8.7) */
        if (strncmp(REMOVED[r].key, "pin_d", 5) == 0 ||
            strcmp(REMOVED[r].key, "radio_power") == 0 ||
            strncmp(REMOVED[r].key, "soil_", 5) == 0 ||
            strncmp(REMOVED[r].key, "pump", 4) == 0) {
            snprintf(topic, sizeof(topic), "%s/state/cfg/%s", base, REMOVED[r].key);
            mqtt_pub_state(topic, "");
            snprintf(topic, sizeof(topic), "%s/meta/cfg/%s", base, REMOVED[r].key);
            mqtt_pub_state(topic, "");
        }
    }

    for (size_t i = 0; i < N_ENTRIES; i++) {
        const cfg_entry_t *e = &SCHEMA[i];
        const char *comp_of = e->type == T_BOOL ? "switch"
                            : e->type == T_STR  ? "text"
                            : enum_labels(e->key, &(int){0}) ? "select"
                                                             : "number";
        if (!key_live((int)i)) {
            /* Not live (unmapped slot, unconfigured expander): empty retained
             * discovery + state + meta, so a slot that just got unmapped
             * disappears. Cheap — an empty payload per dead key. */
            snprintf(topic, sizeof(topic), "homeassistant/%s/%s/cfg_%s/config", comp_of, id,
                     e->key);
            mqtt_pub_discovery_raw(topic, "", 0);
            if (pm_cfg_is_wiring(e->key)) {
                snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/cfg_%s/config", id,
                         e->key);
                mqtt_pub_discovery_raw(topic, "", 0);
            }
            continue;
        }
        /* Wiring keys (#134): read-only in HA. A tap on pin_d0_inv or board in
         * HA's device page rewired the board with no gate, while the manager
         * hides these behind DANGER_CFG_RE. Published as a diagnostic sensor
         * on the same state topic, no cmd_t; the editable entity of earlier
         * firmware is cleared. cmd/cfg itself is unchanged (manager, HIL). */
        if (pm_cfg_is_wiring(e->key)) {
            snprintf(topic, sizeof(topic), "homeassistant/%s/%s/cfg_%s/config", comp_of, id,
                     e->key);
            mqtt_pub_discovery_raw(topic, "", 0);
            snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/cfg_%s/config", id, e->key);
            snprintf(payload, sizeof(payload),
                "{\"name\":\"%s\","
                "\"uniq_id\":\"%s_cfg_%s\","
                "\"stat_t\":\"%s/state/cfg/%s\","
                "\"icon\":\"%s\","
                "\"avty_t\":\"%s\","
                "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
                "%s,"
                "\"ent_cat\":\"diagnostic\"}",
                schema_name((int)i), id, e->key, base, e->key,
                e->icon ? e->icon : "mdi:gpio", avail, devblk);
            mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
            continue;
        }
        if (e->type == T_STR) {
            snprintf(topic, sizeof(topic), "homeassistant/text/%s/cfg_%s/config", id, e->key);
            snprintf(payload, sizeof(payload),
                "{\"name\":\"%s\","
                "\"uniq_id\":\"%s_cfg_%s\","
                "\"stat_t\":\"%s/state/cfg/%s\","
                "\"cmd_t\":\"%s/cmd/cfg/%s\","
                "\"pattern\":\"^[a-z0-9_]+(\\\\.[1-8])?$\",\"max\":%d,"
                "\"icon\":\"%s\","
                "\"avty_t\":\"%s\","
                "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
                "%s,"
                "\"ent_cat\":\"config\"}",
                schema_name((int)i), id, e->key, base, e->key, base, e->key, PM_FN_MAX - 1,
                e->icon ? e->icon : "mdi:gpio", avail, devblk);
            mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
            continue;
        }

        /* power_profile: a `select` entity (number slider was a UX trap —
         * operators had to remember the int→tier mapping). Options come
         * straight from POWER_PROFILE_LABELS so the dropdown, state echo,
         * and cmd parser never drift. NVS stores the int internally (T_INT);
         * format_value + the setter translate at the wire boundary. */
        if (strcmp(e->key, "power_profile") == 0) {
            /* Build the options array from the label table (JSON-escaped). */
            char options[128];
            int opt_pos = 0;
            options[opt_pos++] = '[';
            for (size_t k = 0; k < POWER_PROFILE_N; k++)
                opt_pos = text_appendf(options, sizeof(options), opt_pos,
                                    "%s\"%s\"", k == 0 ? "" : ",",
                                    POWER_PROFILE_LABELS[k]);
            if (opt_pos > (int)sizeof(options) - 2) opt_pos = (int)sizeof(options) - 2;  /* truncated: keep room for "]" (#244) */
            options[opt_pos++] = ']';
            options[opt_pos] = 0;

            snprintf(topic, sizeof(topic),
                     "homeassistant/select/%s/cfg_power_profile/config", id);
            /* power_profile is the ONE config entity with NO availability topic
             * and a RETAINED command — deliberately, so a hibernating board can
             * be re-tasked while it's asleep: HA lets you pick a profile even
             * when the device shows offline (no avty_t), and publishes it
             * retained, so the broker hands it to the board the instant it wakes
             * and re-subscribes. profile_tick() (1 Hz) reads the new NVS value
             * and enter_profile()s out of hibernate on the next tick. (Trade-off:
             * HA is then authoritative — a retained pick re-applies on every
             * reconnect, overriding a local web-UI change until HA is changed.) */
            snprintf(payload, sizeof(payload),
                "{\"name\":\"%s\","
                "\"uniq_id\":\"%s_cfg_%s\","
                "\"stat_t\":\"%s/state/cfg/%s\","
                "\"cmd_t\":\"%s/cmd/cfg/%s\","
                "\"options\":%s,"
                "\"icon\":\"%s\","
                "\"ret\":true,"
                "%s,"
                "\"ent_cat\":\"config\"}",
                schema_name((int)i), id, e->key,
                base, e->key, base, e->key,
                options,
                e->icon ? e->icon : "mdi:cog-transfer",
                devblk);
            mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
            continue;
        }

        /* Pin function map: emit each pin_dN_fn slot as a `select` with
         * the label list. The whole inventory is exposed
         * as the options list — operator picks what each pin should
         * do. Validation lives in the setter (singleton + pair + D6/D7
         * warn); HA just sees a flat dropdown. */
        int n_lab;
        const char *const *lab = enum_labels(e->key, &n_lab);
        if (lab) {
            snprintf(topic, sizeof(topic),
                     "homeassistant/select/%s/cfg_%s/config", id, e->key);
            /* Build the options array with proper JSON escaping. With
             * 11 labels at ~10 chars each plus quoting + commas it's
             * about 130 chars, well within our payload buffer. */
            char options[256];
            int opt_pos = 0;
            options[opt_pos++] = '[';
            for (int fn = 0; fn < n_lab; fn++) {
                opt_pos = text_appendf(options, sizeof(options), opt_pos,
                                    "%s\"%s\"", fn == 0 ? "" : ",", lab[fn]);
            }
            if (opt_pos > (int)sizeof(options) - 2) opt_pos = (int)sizeof(options) - 2;  /* truncated: keep room for "]" (#244) */
            options[opt_pos++] = ']';
            options[opt_pos] = 0;
            snprintf(payload, sizeof(payload),
                "{\"name\":\"%s\","
                "\"uniq_id\":\"%s_cfg_%s\","
                "\"stat_t\":\"%s/state/cfg/%s\","
                "\"cmd_t\":\"%s/cmd/cfg/%s\","
                "\"options\":%s,"
                "\"icon\":\"%s\","
                "\"avty_t\":\"%s\","
                "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
                "%s,"
                "\"ent_cat\":\"config\"}",
                schema_name((int)i), id, e->key,
                base, e->key, base, e->key,
                options,
                e->icon ? e->icon : "mdi:gpio",
                avail, devblk);
            mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
            continue;
        }

        const char *comp = (e->type == T_BOOL) ? "switch" : "number";
        snprintf(topic, sizeof(topic),
                 "homeassistant/%s/%s/cfg_%s/config", comp, id, e->key);

        if (e->type == T_BOOL) {
            snprintf(payload, sizeof(payload),
                "{\"name\":\"%s\","
                "\"uniq_id\":\"%s_cfg_%s\","
                "\"stat_t\":\"%s/state/cfg/%s\","
                "\"cmd_t\":\"%s/cmd/cfg/%s\","
                "\"pl_on\":\"ON\",\"pl_off\":\"OFF\","
                "\"icon\":\"%s\","
                "\"avty_t\":\"%s\","
                "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
                "%s,"
                "\"ent_cat\":\"config\"}",
                schema_name((int)i), id, e->key,
                base, e->key, base, e->key,
                e->icon ? e->icon : "mdi:cog",
                avail, devblk);
        } else {
            /* min/max/step are float-typed in the schema struct; pick the
             * format AND the argument cast together. Previous version
             * always passed the float value to whichever printf format —
             * `%d` reading a varargs-promoted double from the wrong stack
             * offset yields 0 on Xtensa, which made every T_INT number
             * entity publish `min:0 max:0 step:0`. HA refuses degenerate
             * ranges and silently drops the entity, breaking the dashboard
             * (vad_burst_ms, vad_rearm_ms, tlm_*_s, ir_led_pin,
             * ir_agc_thresh, capture_led_pin all affected). */
            char min_s[16], max_s[16], step_s[16];
            if (e->type == T_FLOAT) {
                snprintf(min_s,  sizeof(min_s),  "%.2f", (double)e->min);
                snprintf(max_s,  sizeof(max_s),  "%.2f", (double)e->max);
                snprintf(step_s, sizeof(step_s), "%.2f", (double)e->step);
            } else {
                snprintf(min_s,  sizeof(min_s),  "%d", (int)e->min);
                snprintf(max_s,  sizeof(max_s),  "%d", (int)e->max);
                snprintf(step_s, sizeof(step_s), "%d", (int)e->step);
            }
            snprintf(payload, sizeof(payload),
                "{\"name\":\"%s\","
                "\"uniq_id\":\"%s_cfg_%s\","
                "\"stat_t\":\"%s/state/cfg/%s\","
                "\"cmd_t\":\"%s/cmd/cfg/%s\","
                "\"min\":%s,\"max\":%s,\"step\":%s,"
                "\"unit_of_meas\":\"%s\","
                "\"icon\":\"%s\","
                "\"mode\":\"box\","
                "\"avty_t\":\"%s\","
                "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
                "%s,"
                "\"ent_cat\":\"config\"}",
                schema_name((int)i), id, e->key,
                base, e->key, base, e->key,
                min_s, max_s, step_s,
                e->unit ? e->unit : "",
                e->icon ? e->icon : "mdi:tune",
                avail, devblk);
        }
        mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
    }

    /* Clear retained discovery + state for NVS keys renamed in past
     * firmware versions. NVS rejects keys >15 chars, so the old
     * `capture_led_enabled` (19 chars) and `reed_debounce_ms` (16
     * chars) never persisted writes — but the discovery topics *were*
     * published and stuck around in the broker's retained store,
     * leaving zombie HA entities that the operator could click but
     * couldn't change. Publishing an empty payload to the discovery
     * topic tells HA to remove the entity; publishing empty retained
     * to the state topic frees the slot for the next gc cycle. We
     * iterate even on every connect — cost is two MQTT publishes per
     * deprecated key per reconnect and the retained store stays clean
     * if a broker dump+restore reintroduces the orphans. */
    static const struct {
        const char *comp;   /* "switch" / "number" / "select" — must match the original */
        const char *key;    /* the old (now-removed) NVS key name */
    } DEPRECATED_DISC[] = {
        { "switch", "capture_led_enabled" },  /* → cap_led_en */
        { "number", "reed_debounce_ms"    },  /* → reed_db_ms */
        { "number", "spkr_sink"           },  /* → spkr_tone (int knob → bool switch) */
        { "switch", "pcm_enabled"         },  /* → pcm pin function (pin_d?_fn=pcm) */
        /* Burned-in still watermark — removed in 258bd56 (OV3660 has no
         * on-chip OSD; software decode→re-encode too slow — see jpeg_stamp.h).
         * The `891d31c-dirty` build published this switch; its retained
         * discovery config outlived the feature, leaving a dead "Burn
         * caption into still captures" toggle in HA. */
        { "switch", "cam_watermark"       },  /* feature removed, no replacement */
        /* Old LED pin knobs replaced by the pin function map (pin_dN_fn).
         * They went through a number→select migration first, so we
         * have to clear BOTH discovery flavours: the older `number`
         * topic was emptied during the select migration but the
         * `select` topic itself now needs the same treatment. */
        { "number", "ir_led_pin"          },  /* → pin_d?_fn=ir_led */
        { "select", "ir_led_pin"          },
        { "number", "capture_led_pin"     },  /* → pin_d?_fn=capture_led */
        { "select", "capture_led_pin"     },
    };
    for (size_t i = 0; i < sizeof(DEPRECATED_DISC) / sizeof(DEPRECATED_DISC[0]); i++) {
        snprintf(topic, sizeof(topic),
                 "homeassistant/%s/%s/cfg_%s/config",
                 DEPRECATED_DISC[i].comp, id, DEPRECATED_DISC[i].key);
        mqtt_pub_discovery_raw(topic, "", 0);
        snprintf(topic, sizeof(topic), "%s/state/cfg/%s",
                 base, DEPRECATED_DISC[i].key);
        mqtt_pub_state(topic, "");
    }

    /* Action buttons — no schema entry, just discovery + cmd handling.
     * All four targets are already subscribed in mqtt.c
     * (cmd_reboot / cmd_photo / cmd_snapshot / cmd_ota) — discovery
     * only exposes them as HA button entities so the operator gets
     * one-click triggers in the dashboard.
     *
     * `photo` is the only "primary" action (no ent_cat) — the others
     * are diagnostic/config so they cluster under the device's
     * Diagnostic section instead of cluttering the main controls. */
    static const struct {
        const char *obj;
        const char *name;
        const char *cmd_suffix;
        const char *icon;
        const char *ent_cat;  /* NULL = no entity_category (primary control) */
    } ACTION_BUTTONS[] = {
        { "reboot",   "Reboot",            "reboot",   "mdi:restart",      "config"     },
        { "photo",    "Vyfotit",           "photo",    "mdi:camera",       NULL         },
        { "snapshot", "Aktualizovat stav", "snapshot", "mdi:database-sync","diagnostic" },
        { "ota",      "Zkontrolovat OTA",  "ota",      "mdi:cloud-download","diagnostic"},
    };
    for (size_t i = 0; i < sizeof(ACTION_BUTTONS) / sizeof(ACTION_BUTTONS[0]); i++) {
        const char *ec = ACTION_BUTTONS[i].ent_cat;
        snprintf(topic, sizeof(topic),
                 "homeassistant/button/%s/%s/config", id, ACTION_BUTTONS[i].obj);
        snprintf(payload, sizeof(payload),
            "{\"name\":\"%s\","
            "\"uniq_id\":\"%s_%s\","
            "\"cmd_t\":\"%s/cmd/%s\","
            "\"icon\":\"%s\","
            "\"avty_t\":\"%s\","
            "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
            "%s%s%s%s}",
            ACTION_BUTTONS[i].name,
            id, ACTION_BUTTONS[i].obj,
            base, ACTION_BUTTONS[i].cmd_suffix,
            ACTION_BUTTONS[i].icon,
            avail,
            devblk,
            ec ? ",\"ent_cat\":\"" : "",
            ec ? ec : "",
            ec ? "\"" : "");
        mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
    }

    /* OTA status sensor — ota.c publishes one of
     * "checking"/"up-to-date"/"downloading"/"done"/"error" as retained
     * to <base>/state/ota. Operator visibility: shows whether the last
     * OTA round succeeded without tailing the log. */
    snprintf(topic, sizeof(topic),
             "homeassistant/sensor/%s/ota_status/config", id);
    snprintf(payload, sizeof(payload),
        "{\"name\":\"OTA\","
        "\"uniq_id\":\"%s_ota_status\","
        "\"stat_t\":\"%s/state/ota\","
        "\"icon\":\"mdi:cloud-sync\","
        "\"avty_t\":\"%s\","
        "\"pl_avail\":\"online\",\"pl_not_avail\":\"offline\","
        "%s,"
        "\"ent_cat\":\"diagnostic\"}",
        id, base, avail, devblk);
    mqtt_pub_discovery_raw(topic, payload, (int)strlen(payload));
}
