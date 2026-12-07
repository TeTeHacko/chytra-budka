/* battery.c — the board's MAX17048 fuel gauge (bus0).
 *
 * Thin owner of a single bus0 MAX17048 instance. The gauge logic (the
 * clone-tolerant probe+retry+budget read loop, VERSION identity gate,
 * QuickStart, degradation handling) lives in the instance driver max17048.c
 * now, shared with the bus1 quarantine part the registry tracks. This file
 * keeps the historic battery_* API so main.cpp's dedicated SOC / VCELL /
 * charge-rate telemetry path is unchanged.
 *
 * rev4 has no gauge: there the BQ25798 charger stands in (bq_* below) —
 * VBAT from its ADC, SOC estimated from VBAT, external power from its
 * power-good bit. The gauge wins whenever both are fitted. */

#include "battery.h"
#include "lowbat_core.h"
#include "esp_attr.h"
#include "sdkconfig.h"

#include "app_config.h"
#include "bq25798.h"
#include "config.h"
#include "esp_log.h"
#include "i2c_xport.h"
#include "max17048.h"

static const char *TAG = "battery";

static max17048_t *s_gauge = NULL;

/* Simulated cell (#202, debug builds): a bench board with no cell can't walk
 * the SOC ladder or the low-battery cut-off. GET /debug/battery?soc=&mv= sets
 * a fake reading every accessor below reports instead of the hardware; RAM
 * only, so any reboot (a hibernate wake included) clears it. */
static float s_sim_soc = -1.0f;
static int   s_sim_mv  = -1;
static bool  s_sim_on  = false;

void battery_sim_set(float soc, int mv) {
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS
    s_sim_soc = soc;
    s_sim_mv  = mv;
    s_sim_on  = true;
    ESP_LOGW(TAG, "SIMULATED cell: soc %.0f %%, %d mV (debug, until reboot)", soc, mv);
#else
    (void)soc;
    (void)mv;
#endif
}

void battery_sim_clear(void) {
    if (s_sim_on) ESP_LOGW(TAG, "simulated cell cleared");
    s_sim_on = false;
}

bool battery_sim_active(void) { return s_sim_on; }

/* The charger's view of the cell: valid when a cell is present and the ADC
 * has finished at least one conversion. */
static bool bq_cell(bq_status_t *st, bq_adc_t *adc) {
    bool adc_ok = false;
    return bq25798_snapshot(st, adc, &adc_ok) && adc_ok && bq_ch_ok(adc, BQ_CH_VBAT) &&
           st->vbat_present && adc->vbat_mv > 0;
}

/* Li-ion open-circuit voltage → SOC, piecewise linear. Under load or while
 * charging the terminal voltage sits off the OCV curve by I·R, so this is
 * a ±10–15 % estimate — good enough for the power ladder's 20–30 % steps,
 * not a fuel gauge. */
static float soc_from_mv(int mv) {
    static const struct { int mv; float soc; } C[] = {
        {3300, 0}, {3500, 5}, {3600, 10}, {3700, 25}, {3750, 35},
        {3800, 45}, {3850, 55}, {3900, 62}, {4000, 75}, {4100, 88}, {4200, 100},
    };
    const int n = sizeof(C) / sizeof(C[0]);
    if (mv <= C[0].mv) return 0.0f;
    if (mv >= C[n - 1].mv) return 100.0f;
    for (int i = 1; i < n; i++)
        if (mv < C[i].mv)
            return C[i - 1].soc + (C[i].soc - C[i - 1].soc) * (float)(mv - C[i - 1].mv) /
                                      (float)(C[i].mv - C[i - 1].mv);
    return 100.0f;
}

esp_err_t battery_init(void) {
    if (!s_gauge)
        s_gauge = max17048_create(CB_BUS0, MAX17048_ADDR);
    if (!s_gauge)
        return ESP_FAIL;            /* bus0 unavailable */
    return max17048_probe(s_gauge); /* ESP_OK if ready, ESP_ERR_NOT_FOUND otherwise */
}

static bool gauge(void) { return max17048_ready(s_gauge); }

bool battery_ready(void) {
    if (s_sim_on) return true;
    bq_status_t st;
    bq_adc_t adc;
    return gauge() || bq_cell(&st, &adc);
}

float battery_soc(void) {
    if (s_sim_on) return s_sim_soc;
    if (gauge()) return max17048_soc(s_gauge);
    bq_status_t st;
    bq_adc_t adc;
    return bq_cell(&st, &adc) ? soc_from_mv(adc.vbat_mv) : -1.0f;
}

float battery_vbat(void) {
    if (s_sim_on) return s_sim_mv > 0 ? s_sim_mv / 1000.0f : -1.0f;
    if (gauge()) return max17048_vbat(s_gauge);
    bq_status_t st;
    bq_adc_t adc;
    return bq_cell(&st, &adc) ? adc.vbat_mv / 1000.0f : -1.0f;
}

float battery_charge_rate(void) {
    if (s_sim_on) return -1.0f;   /* simulated cell: discharging */
    if (gauge()) return max17048_crate(s_gauge);
    /* No capacity known: sign + rough size, %/h for a 3000 mAh cell. */
    bq_status_t st;
    bq_adc_t adc;
    return bq_cell(&st, &adc) && bq_ch_ok(&adc, BQ_CH_IBAT) ? adc.ibat_ma / 30.0f : 0.0f;
}

/* The cut-off state lives in RTC memory: it must survive the hibernate it
 * causes. In plain RAM every timer wake started from "not low", and a cell
 * between the cut and the release let go at once — the hysteresis never
 * held across a deep sleep (#183). */
static RTC_DATA_ATTR lb_state_t s_lb_state;

static lb_in_t lb_read(void) {
    bq_status_t st = {0};
    bq_adc_t adc = {0};
    bool adc_ok = false;
    lb_in_t in = {
        .cut_mv = app_config_get_int("bat_cut_mv"),
        .wake_mv = app_config_get_int("bat_wake_mv"),
    };
    if (s_sim_on && s_sim_mv > 0) {
        /* simulated cell on battery: run the same rule */
        in.bq_read = in.vbat_present = in.adc_ok = true;
        in.vbat_mv = s_sim_mv;
        return in;
    }
    in.gauge = gauge();
    in.bq_read = !in.gauge && bq25798_snapshot(&st, &adc, &adc_ok);
    in.pg = st.pg;
    in.vbat_present = st.vbat_present;
    in.adc_ok = adc_ok && bq_ch_ok(&adc, BQ_CH_VBAT);   /* #211: per channel */
    in.vbat_mv = adc.vbat_mv;
    in.vsys_stat = st.vsys_stat;
    return in;
}

static void lb_set(lb_state_t next, const lb_in_t *in) {
    if (next != s_lb_state) {
        if (next == LB_LOW_VBAT)
            ESP_LOGW(TAG, "VBAT %d mV < %d mV on battery — low-battery cut-off", in->vbat_mv, in->cut_mv);
        else if (next == LB_LOW_VSYS)
            ESP_LOGW(TAG, "no VBAT reading, BAT below VSYSMIN on battery — low-battery cut-off");
        else
            ESP_LOGI(TAG, "low-battery cut-off released (%s)",
                     in->pg ? "input power" : in->vbat_mv > 0 ? "cell recovered" : "no reading");
    }
    s_lb_state = next;
}

bool battery_low_cutoff(void) {
    lb_in_t in = lb_read();
    lb_set(lb_decide(&in, s_lb_state), &in);
    return s_lb_state != LB_OFF;
}

bool battery_cutoff_latched(void) { return s_lb_state != LB_OFF; }

bool battery_resleep_early(bool timer_wake) {
    lb_state_t latched = s_lb_state;
    if (!timer_wake || latched == LB_OFF) return false;
    lb_in_t in = lb_read();
    bool again = lb_resleep_early(timer_wake, latched, &in);
    lb_set(lb_decide(&in, latched), &in);
    if (again)
        ESP_LOGW(TAG, "cut-off wake: cell still low (VBAT %d mV, vsys_stat %d) — back to sleep "
                      "before camera/WiFi", in.vbat_mv, (int)in.vsys_stat);
    return again;
}

bool battery_charger_input_good(void) {
    if (s_sim_on) return false;   /* simulated: running from the cell */
    bq_status_t st;
    return !gauge() && bq25798_snapshot(&st, NULL, NULL) && st.pg;
}

bool battery_on_external_power(void) {
    /* Heuristic for "won't brown out mid-OTA-flash":
     *   - No fuel gauge present  → USB/mains board (e.g. the field unit) → true.
     *   - Charging (CRATE clearly positive) → external source connected → true.
     *   - Otherwise (discharging on battery) → false.
     * The +0.5 %/h floor rejects MAX17048 CRATE noise around zero. A solar unit
     * in darkness reads as on-battery; the OTA SOC gate then protects it. */
    if (s_sim_on) return false;
    if (!gauge()) {
        bq_status_t st;
        if (bq25798_snapshot(&st, NULL, NULL))
            return st.pg;   /* rev4: a usable input (panel in sun, 5 V supply) */
        return true;
    }
    return max17048_crate(s_gauge) > 0.5f;
}
