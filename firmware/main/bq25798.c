/* bq25798.c — BQ25798 solar charger driver. See bq25798.h. */

#include "bq25798.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "board.h"
#include "bq25798_dbg.h"
#include "ce_policy.h"
#include "diag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "i2c_xport.h"
#include "log_throttle.h"
#include "mqtt.h"
#include "pins.h"

extern void mqtt_pub(const char *topic, const char *value);   /* mqtt.c, not retained */

static const char *TAG = "bq25798";

#define I2C_TMO_MS 50

static i2c_xport_t s_x;
static bool s_open, s_ready;
static SemaphoreHandle_t s_lock;
static bq_status_t s_st;
static bq_adc_t s_adc;
static bool s_st_ok, s_adc_ok, s_adc_started;
static bool s_adc_cont;        /* the last ADC start was continuous (input present) */
static bq_adc_diag_t s_diag;   /* raw read-back for diag/charger (#168) */
static bq_adc_watch_t s_aw;    /* stall restarts (#211) */
static int64_t s_last_good_us = -1;   /* esp_timer time of the last good bank */
static bool s_adc_restart;     /* the next poll restarts the ADC from 0x00 */
static bool s_ovp_seen;        /* bq_ovp() on a status read since the last policy step */
/* #182 rev4.4: the second charge gate, /CE through TCA P6 + Q6, is the pin
 * map's `chg_ce` (ce_policy.h). -1 = not mapped: rev4.3/classic, EN_CHG is
 * the only gate and nothing in ce_p6() changes. The pin layer starts it LOW at
 * boot and owns the expander; this only says on/off. */
static int s_ce_slot = -1;
static int s_ce_lvl = -1;   /* level last written OK, -1 = unknown → write */

/* cmd/charger_adc overrides (#168 bisect on board #2), until reboot: REG2F
 * value and ADC_SAMPLE; -1 = the driver's default (0x04 = TS off, #224; 14 bit). */
static int s_ovr_dis0 = -1, s_ovr_sample = -1;
/* hw's VINDPM A/B test (#168): a held REG05 value (-1 = none), how often the
 * chip rewrote it (an input re-qualification sets VINDPM = VBUS − 1.4 V), the
 * REG22..27 flags OR'ed since the last cmd/charger_regs (the poll and the IRQ
 * path read — and so clear — them every 10 s) and the INT count since then. */
static int s_ovr_vindpm = -1;
static uint32_t s_vindpm_rw, s_ints;
static uint8_t s_flag_acc[6];

static uint8_t adc_ctl(bool cont) {
    uint8_t smp = (uint8_t)(s_ovr_sample >= 0 ? s_ovr_sample : 1);
    return (uint8_t)((cont ? BQ_ADC_EN : (BQ_ADC_EN | 0x40)) | (smp << 4));
}
static bq_policy_t s_pol;    /* cell detection state (bq_policy_step) */
static bq_wants_t  s_want;   /* starts all-off: no charging, no MPPT, VINDPM left */

static uint8_t mppt_reg(void) {
    return s_want.mppt ? BQ_MPPT_CFG : (uint8_t)(BQ_MPPT_CFG & ~BQ_MPPT_EN);
}

/* Per-poll bus log (#168): every operation counts, failed ones are kept with
 * their esp_err; copied into s_diag when the poll's ADC cycle is bad. */
static uint8_t s_poll_ops, s_poll_nerr;
static struct { char op; uint8_t reg; uint16_t err; } s_poll_err[BQ_DIAG_ERRS];
static uint32_t s_wr_total, s_wr_since_good;

/* #211 debug tools (bq25798_dbg.h): RAM only, until reboot, default off —
 * s_dbg == bq_dbg_off() runs exactly the shipped driver. */
static bq_dbg_t s_dbg = {.dis1 = -1};
static bq_trace_t *s_trace;      /* PSRAM, allocated on the first arm */
static bool s_trace_on;
static uint32_t s_skipped_wr;    /* poll-path writes no_writes held back */
static bool s_in_poll;           /* inside bq25798_poll (no_writes applies) */
static bool s_force_wr;          /* EN_CHG off on an OVP writes whatever no_writes says */
static int64_t s_last_poll_us;
static volatile bool s_dbg_busy; /* a sample / dump task runs */

static void trace(char op, uint8_t reg, const uint8_t *d, size_t n, esp_err_t e) {
    if (s_trace_on && s_trace)
        bq_trace_put(s_trace, (uint32_t)(esp_timer_get_time() / 1000), op, reg, d, n, e != ESP_OK,
                     board_irq_edges());
}

/* no_writes: a write from the poll path is counted and traced, not sent. */
static bool held_back(uint8_t reg, const uint8_t *v, size_t n) {
    if (!(s_in_poll && s_dbg.no_writes && !s_force_wr))
        return false;
    s_skipped_wr++;
    trace('k', reg, v, n, ESP_OK);
    return true;
}

static esp_err_t note(char op, uint8_t reg, esp_err_t e) {
    if (s_poll_ops < 255) s_poll_ops++;
    if (e != ESP_OK && s_poll_nerr < BQ_DIAG_ERRS) {
        s_poll_err[s_poll_nerr].op = op;
        s_poll_err[s_poll_nerr].reg = reg;
        s_poll_err[s_poll_nerr].err = (uint16_t)e;
        s_poll_nerr++;
    }
    if (op == 'w') {
        s_wr_total++;
        s_wr_since_good++;
    }
    return e;
}

static esp_err_t rd(uint8_t reg, uint8_t *buf, size_t n) {
    esp_err_t e = i2c_xport_txrx(&s_x, &reg, 1, buf, n, I2C_TMO_MS);
    trace('r', reg, buf, n, e);
    return note('r', reg, e);
}
static esp_err_t wr(uint8_t reg, uint8_t v) {
    uint8_t b[2] = {reg, v};
    if (held_back(reg, &b[1], 1))
        return ESP_OK;
    esp_err_t e = i2c_xport_tx(&s_x, b, 2, I2C_TMO_MS);
    trace('w', reg, &b[1], 1, e);
    return note('w', reg, e);
}
static esp_err_t wr16(uint8_t reg, uint16_t v) {
    uint8_t b[3] = {reg, (uint8_t)(v >> 8), (uint8_t)v};
    if (held_back(reg, &b[1], 2))
        return ESP_OK;
    esp_err_t e = i2c_xport_tx(&s_x, b, 3, I2C_TMO_MS);
    trace('w', reg, &b[1], 2, e);
    return note('w', reg, e);
}

static uint16_t ichg_want(void) {
    int ma = (int)app_config_get_int("bq_ichg_ma");
    int c = bq_ichg_clamp_ma(ma);
    static int s_logged = -1;
    if (c != ma && s_logged != ma) {
        ESP_LOGW(TAG, "bq_ichg_ma %d mA capped to %d mA (rev4: no cell current limit that a U2 fault would trip)", ma, c);
        s_logged = ma;
    }
    return bq_ichg_reg(c);
}

static bool chg_allowed(void) { return app_config_get_bool("bq_chg_allow"); }

/* Write the settings the driver owns. Read-modify-write where the register
 * carries fields we leave at their defaults. */
static esp_err_t apply(void) {
    uint8_t c1, c0;
    esp_err_t e = rd(BQ_REG_CTRL1, &c1, 1);
    if (e == ESP_OK)
        e = wr(BQ_REG_CTRL1, c1 & ~BQ_CTRL1_WD_MASK);   /* watchdog off */
    /* Charging stays off until a cell shows (bq_policy_step). */
    if (e == ESP_OK && (e = rd(BQ_REG_CTRL0, &c0, 1)) == ESP_OK)
        e = wr(BQ_REG_CTRL0, s_want.chg ? (c0 | BQ_CTRL0_EN_CHG) : (c0 & ~BQ_CTRL0_EN_CHG));
    if (e == ESP_OK)
        e = wr16(BQ_REG_IINDPM, BQ_IINDPM_MA / 10);
    if (e == ESP_OK)
        e = wr16(BQ_REG_ICHG, ichg_want());
    if (e == ESP_OK)
        e = wr(BQ_REG_MPPT, mppt_reg());
    uint8_t m2;
    if (e == ESP_OK && rd(BQ_REG_MASK2, &m2, 1) == ESP_OK)
        e = wr(BQ_REG_MASK2, m2 | BQ_MASK2_ADC_DONE);   /* no INT per conversion */
    uint8_t c5;   /* #224: IBAT discharge sensing on battery only / HIZ */
    if (e == ESP_OK && (e = rd(BQ_REG_CTRL5, &c5, 1)) == ESP_OK && bq_ctrl5_want(c5) != c5)
        e = wr(BQ_REG_CTRL5, bq_ctrl5_want(c5));
    if (e == ESP_OK)   /* #224: TS channel off by default */
        e = wr(BQ_REG_ADC_DIS0, bq_dis0_want(s_ovr_dis0));
    if (e == ESP_OK)
        e = wr(BQ_REG_ADC_DIS1, s_dbg.dis1 >= 0 ? (uint8_t)s_dbg.dis1 : BQ_ADC_DIS1_ALL);
    return e;
}

/* True when the chip still holds what apply() wrote. */
static bool config_intact(void) {
    uint8_t c1, mp, ich[2], iin[2], c5;
    if (rd(BQ_REG_CTRL1, &c1, 1) != ESP_OK || rd(BQ_REG_MPPT, &mp, 1) != ESP_OK ||
        rd(BQ_REG_ICHG, ich, 2) != ESP_OK || rd(BQ_REG_IINDPM, iin, 2) != ESP_OK ||
        rd(BQ_REG_CTRL5, &c5, 1) != ESP_OK)
        return true;   /* bus trouble: don't rewrite blind, the next poll retries */
    /* EN_MPPT and EN_CHG are managed per poll (the chip also clears EN_MPPT
     * while VBAT < VSYSMIN), so only the other fields count here. IINDPM is
     * rewritten when a plug-in's BC1.2 detection changed it. */
    return (c1 & BQ_CTRL1_WD_MASK) == 0 &&
           (mp & ~BQ_MPPT_EN) == (BQ_MPPT_CFG & ~BQ_MPPT_EN) && bq_u16(ich) == ichg_want() &&
           (bq_u16(iin) & 0x1FF) == BQ_IINDPM_MA / 10 && (c5 & BQ_CTRL5_EN_IBAT);
}

esp_err_t bq25798_init(void) {
    if (!s_lock)
        s_lock = xSemaphoreCreateMutex();
    if (s_ready)
        return ESP_OK;
    if (!s_open) {
        if (i2c_xport_open(&s_x, CB_BUS0, BQ25798_ADDR, 100000, 0) != ESP_OK)
            return ESP_FAIL;
        s_open = true;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t part = 0;
    esp_err_t e = rd(BQ_REG_PART, &part, 1);
    if (e != ESP_OK || ((part >> 3) & 7) != BQ_PN_BQ25798) {
        i2c_xport_close(&s_x);   /* absent: don't hold a bus0 device handle */
        s_open = false;
        xSemaphoreGive(s_lock);
        /* On a failed read `part` holds whatever the driver left in the
         * buffer (0x7F seen on a NACK): print it only for a real answer. */
        if (e != ESP_OK)
            LOG_THROTTLED_I(TAG, 600000, "no BQ25798 at 0x%02x (no answer: %s)", BQ25798_ADDR,
                            esp_err_to_name(e));
        else
            LOG_THROTTLED_I(TAG, 600000, "no BQ25798 at 0x%02x (part 0x%02X is not a BQ25798)",
                            BQ25798_ADDR, part);
        return ESP_ERR_NOT_FOUND;
    }
    s_ce_slot = pins_find(PK_CHG_CE, 0);
    if (s_ce_slot >= 0) {
        char nm[PM_SLOT_NAME_MAX];
        pm_slot_name(s_ce_slot, nm);
        ESP_LOGI(TAG, "rev4.4 /CE gate: chg_ce on %s — charging needs it HIGH and EN_CHG 1", nm);
    }
    e = apply();
    xSemaphoreGive(s_lock);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "configure failed: %s", esp_err_to_name(e));
        return e;
    }
    s_ready = true;
    ESP_LOGI(TAG, "BQ25798 rev %d ready: watchdog off, charging + MPPT off until a cell shows, IINDPM %d mA, ICHG %d mA, ADC one-shot",
             part & 7, BQ_IINDPM_MA, (int)ichg_want() * 10);
    /* Start the first one-shot and collect it right away, so VBAT (and the
     * low-battery cut-off that hangs on it) is known from boot — a board
     * waking from hibernate must not first run 10 s blind. ~7 channels at
     * 14 bit take well under 250 ms. */
    (void)bq25798_poll();
    vTaskDelay(pdMS_TO_TICKS(250));
    (void)bq25798_poll();
    return ESP_OK;
}

bool bq25798_ready(void) { return s_ready; }

static void log_changes(const bq_status_t *o, const bq_status_t *n, bool first) {
    if (first || o->chg != n->chg || o->pg != n->pg || o->vbat_present != n->vbat_present ||
        o->vbus_stat != n->vbus_stat)
        ESP_LOGI(TAG, "charger: %s, input %s (VBUS_STAT %u), battery %s", bq_chg_name(n->chg),
                 n->pg ? "good" : "none", n->vbus_stat, n->vbat_present ? "present" : "absent");
    if ((n->fault0 || n->fault1) && (first || n->fault0 != o->fault0 || n->fault1 != o->fault1))
        ESP_LOGW(TAG, "FAULT status 0x%02X 0x%02X (REG20/21)", n->fault0, n->fault1);
    if (n->ts && (first || n->ts != o->ts))
        ESP_LOGW(TAG, "TS out of the normal range (REG1F 0x%02X: cold/cool/warm/hot)", n->ts);
}

/* Lock held. Skips a write that changes nothing; the pin layer's 10 s
 * readback self-heal restores it after an expander reset. */
static void ce_p6(bool on) {
    if (s_ce_slot < 0 || s_ce_lvl == (int)on)
        return;
    esp_err_t e = pin_out(s_ce_slot, on);
    s_ce_lvl = e == ESP_OK ? (int)on : -1;
    if (e == ESP_OK)
        ESP_LOGI(TAG, "charger /CE gate (chg_ce) %s", on ? "HIGH: charging allowed" : "LOW: off");
    else
        LOG_THROTTLED_W(TAG, 600000, "charger /CE gate (chg_ce) %s failed: %s — %s",
                        on ? "on" : "off", esp_err_to_name(e),
                        on ? "no charging (fail-safe)" : "EN_CHG 0 holds it off");
}

/* EN_CHG off, up to 3 tries, then the rev4.4 /CE gate (ce_sequence: EN_CHG
 * first). Every immediate off — OVP in the IRQ path, bq_chg_allow OFF, the
 * REG_RST debug — goes through here. Lock held. */
static esp_err_t chg_off(void) {
    s_force_wr = true;   /* safety first: no_writes never holds this back */
    esp_err_t e = ESP_FAIL;
    for (int k = 0; k < 3 && e != ESP_OK; k++) {
        uint8_t c0;
        e = rd(BQ_REG_CTRL0, &c0, 1);
        if (e == ESP_OK && (c0 & BQ_CTRL0_EN_CHG))
            e = wr(BQ_REG_CTRL0, c0 & ~BQ_CTRL0_EN_CHG);
    }
    s_force_wr = false;
    ce_p6(false);
    return e;
}

/* Lock held (poll and IRQ path). An OVP is the no-cell triangle's end:
 * charging goes off right here, not at the next poll (review major 2). */
static bool read_status(void) {
    uint8_t r[BQ_STAT_LEN];
    if (rd(BQ_REG_STAT0, r, sizeof(r)) != ESP_OK)
        return false;
    bq_status_t n;
    bq_decode_status(r, &n);
    log_changes(&s_st, &n, !s_st_ok);
    s_st = n;
    s_st_ok = true;
    for (int i = 0; i < 6; i++)
        s_flag_acc[i] |= n.flags[i];
    if (bq_ovp(&n)) {
        s_ovp_seen = true;
        bool was = s_want.chg;
        bq_policy_ovp(&s_pol);
        s_want.chg = false;
        esp_err_t e = chg_off();
        if (was)
            ESP_LOGW(TAG, "VBAT/VSYS OVP (fault %02X %02X, flags %02X %02X) — charging off "
                          "now (%s), no cell, detection held 10 min",
                     n.fault0, n.fault1, n.flags[4], n.flags[5], esp_err_to_name(e));
    }
    return true;
}

bool bq25798_poll(void) {
    if (!s_ready)
        return false;
    /* #211 debug poll_ms: poll less often than the 10 s tick (0 = every tick). */
    int64_t now_us = esp_timer_get_time();
    if (s_dbg.poll_ms && s_last_poll_us &&
        now_us - s_last_poll_us < (int64_t)s_dbg.poll_ms * 1000 - 500000)
        return s_st_ok;
    s_last_poll_us = now_us;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_in_poll = true;
    s_poll_ops = 0;
    s_poll_nerr = 0;
    bool ok = read_status();
    uint8_t ctl[BQ_REG_ADC_CTL_LEN];
    bool have_ctl = ok && rd(BQ_REG_ADC_CTRL, ctl, sizeof(ctl)) == ESP_OK;
    if (have_ctl) {
        s_diag.ctl = ctl[0];
        s_diag.dis0 = ctl[1];
        s_diag.dis1 = ctl[2];
    }
    if (have_ctl && s_adc_started) {
        /* One-shot: ADC_EN self-clears when the cycle is done. Continuous:
         * ADC_EN stays up and the registers hold the latest full cycle (the
         * poll is 10 s, a cycle ~0.1 s); a dropped EN means a reset. */
        bool done = s_adc_cont ? (ctl[0] & BQ_ADC_EN) : !(ctl[0] & BQ_ADC_EN);
        uint8_t r[BQ_ADC_LEN];
        esp_err_t er = ESP_OK;
        if (done && s_dbg.read_single) {   /* #211 debug: 2-byte reads */
            for (int i = 0; er == ESP_OK && i < BQ_ADC_LEN; i += 2)
                er = rd((uint8_t)(BQ_REG_ADC0 + i), r + i, 2);
        } else if (done) {
            er = rd(BQ_REG_ADC0, r, sizeof(r));
        }
        if (!done) {
            s_diag.wait++;
            if (bq_adc_watch_wait(&s_aw)) {   /* #225: stuck, in either mode */
                s_adc_restart = true;
                s_diag.restarts = s_aw.restarts;
                LOG_THROTTLED_W(TAG, 600000,
                                "ADC %s cycle unfinished %d polls in a row (CTRL 0x%02X) — "
                                "restart #%lu", s_adc_cont ? "continuous" : "one-shot",
                                BQ_ADC_BAD_RUN, ctl[0], (unsigned long)s_aw.restarts);
            }
        } else if (er == ESP_OK) {
            memcpy(s_diag.raw, r, sizeof(r));
            bq_adc_t n;
            bq_decode_adc(r, &n);
            /* Per channel (#211): a channel the conversion never reached
             * is dropped alone; garbage drops the bank. A channel REG2F
             * disables (ctl[1], read back this poll) holds a stale value
             * and never decides anything (review minor 6). */
            if (bq_adc_check(&s_st, &n, ctl[1])) {
                memcpy(s_diag.raw_good, r, sizeof(r));
                s_adc = n;
                s_adc_ok = true;
                s_diag.good++;
                s_last_good_us = esp_timer_get_time();
                s_wr_since_good = 0;
                (void)bq_adc_watch(&s_aw, true, s_adc_cont);
            } else {
                s_adc_ok = false;   /* show "--", not a fake 0 */
                s_diag.bad++;
                if (bq_adc_watch(&s_aw, false, s_adc_cont)) {
                    s_adc_restart = true;
                    s_diag.restarts = s_aw.restarts;
                    LOG_THROTTLED_W(TAG, 600000,
                                    "ADC stalled: %d bad banks in a row — restart #%lu",
                                    BQ_ADC_BAD_RUN, (unsigned long)s_aw.restarts);
                }
                /* What the bus did up to this read (#168). */
                s_diag.bad_wr_since_good = s_wr_since_good;
                s_diag.bad_ops = s_poll_ops;
                s_diag.bad_nerr = s_poll_nerr;
                for (int i = 0; i < s_poll_nerr; i++) {
                    s_diag.bad_err[i].op = s_poll_err[i].op;
                    s_diag.bad_err[i].reg = s_poll_err[i].reg;
                    s_diag.bad_err[i].err = s_poll_err[i].err;
                }
                LOG_THROTTLED_W(TAG, 600000,
                                "ADC %s gave no real conversion: CTRL 0x%02X DIS 0x%02X/0x%02X, "
                                "VBUS %u VSYS %u mV, TDIE raw 0x%02X%02X (PG %d)",
                                s_adc_cont ? "continuous" : "one-shot", ctl[0], ctl[1], ctl[2],
                                n.vbus_mv, n.vsys_mv, r[0x41 - 0x31], r[0x42 - 0x31], s_st.pg);
            }
        }
    }
    /* #225: no bank for too long (stuck cycle, failed ADC_CTRL read) — an
     * old good one must not stay "valid" for the policy and telemetry. */
    if (s_adc_ok && !bq_adc_fresh(s_last_good_us, esp_timer_get_time(), (int)s_dbg.poll_ms)) {
        s_adc_ok = false;
        LOG_THROTTLED_W(TAG, 600000, "ADC: last good bank %lld s old — readings marked invalid",
                        (long long)((esp_timer_get_time() - s_last_good_us) / 1000000));
    }
    if (ok) {
        bq_wants_t was = s_want;
        bool ovp = s_ovp_seen;
        s_ovp_seen = false;
        s_want = bq_allow(bq_policy_step(&s_st, &s_adc, s_adc_ok, ovp, &s_pol), chg_allowed());
        if (s_want.chg != was.chg)
            ESP_LOGI(TAG, "charging %s (%s)", s_want.chg ? "enabled: cell present" :
                     ovp ? "disabled: OVP — no cell, detection held 10 min" : "disabled: no cell",
                     s_adc_ok && bq_ch_ok(&s_adc, BQ_CH_VBAT) ? "ADC VBAT" : "VBAT_PRESENT, ADC not valid");
        if (s_want.mppt != was.mppt)
            ESP_LOGI(TAG, "MPPT %s (VBUS %d mV, %s)", s_want.mppt ? "on" : "off", s_adc.vbus_mv,
                     s_want.mppt ? "panel + cell" : "no cell, cell < VSYSMIN or 5 V input");
        uint8_t v;
        /* Both gates (#182): off = EN_CHG first, on = P6 first. */
        ce_step_t seq[2];
        ce_sequence(s_want.chg, seq);
        for (int i = 0; i < 2; i++) {
            if (seq[i] == CE_STEP_P6)
                ce_p6(s_want.chg);
            else if (rd(BQ_REG_CTRL0, &v, 1) == ESP_OK &&
                     (bool)(v & BQ_CTRL0_EN_CHG) != s_want.chg)
                (void)wr(BQ_REG_CTRL0,
                         s_want.chg ? (v | BQ_CTRL0_EN_CHG) : (v & ~BQ_CTRL0_EN_CHG));
        }
        if (rd(BQ_REG_MPPT, &v, 1) == ESP_OK && (bool)(v & BQ_MPPT_EN) != s_want.mppt)
            (void)wr(BQ_REG_MPPT, mppt_reg());
        if (s_ovr_vindpm > 0) {
            if (rd(BQ_REG_VINDPM, &v, 1) == ESP_OK && v != (uint8_t)s_ovr_vindpm) {
                s_vindpm_rw++;
                ESP_LOGW(TAG, "VINDPM override: chip has %u mV (re-qualified?) → %u mV again",
                         v * 100u, (unsigned)s_ovr_vindpm * 100u);
                (void)wr(BQ_REG_VINDPM, (uint8_t)s_ovr_vindpm);
            }
        } else if (s_want.vindpm && rd(BQ_REG_VINDPM, &v, 1) == ESP_OK && v != s_want.vindpm) {
            ESP_LOGI(TAG, "VINDPM %u mV → %u mV (VBUS %d mV, USB-like input)", v * 100u,
                     s_want.vindpm * 100u, s_adc.vbus_mv);
            (void)wr(BQ_REG_VINDPM, s_want.vindpm);
        }
    }
    if (ok && (s_st.wd_expired || !config_intact())) {
        ESP_LOGW(TAG, "charger lost its settings (watchdog/reset) — re-applying");
        (void)apply();
    }
    if (ok) {
        /* Continuous while an input is present, one-shot on battery. A
         * running ADC is left alone (rewriting it restarts the cycle); a
         * finished one-shot is re-armed every poll. */
        bool cont = s_st.pg;
        bool wait_stop = false;
        if (s_adc_restart) {
            /* #211: stop, then the normal start below. Rewriting the same
             * 0x90 into a running ADC may not restart anything (hw).
             * restart_mode 1 (debug): the datasheet's graceful exit — ADC_RATE
             * one-shot ends the cycle; the start comes at the next poll. */
            if (s_dbg.restart_mode == 1) {
                (void)wr(BQ_REG_ADC_CTRL, (uint8_t)(adc_ctl(true) | 0x40));
                wait_stop = true;
            } else {
                (void)wr(BQ_REG_ADC_CTRL, 0x00);
            }
            s_adc_started = false;
            s_adc_restart = false;
        }
        if (wait_stop) {
            /* the one-shot finishes this cycle; started next poll */
        } else if (cont && s_adc_cont && s_adc_started && have_ctl && ctl[0] == adc_ctl(true)) {
            /* keeps running */
        } else if (!cont && !s_adc_cont && s_adc_started && have_ctl && (ctl[0] & BQ_ADC_EN)) {
            /* #225: a one-shot still converting is left alone (rewriting it
             * restarts the cycle); a stuck one is restarted through
             * bq_adc_watch_wait() above */
        } else {
            s_adc_started = wr(BQ_REG_ADC_CTRL, adc_ctl(cont)) == ESP_OK;
            s_adc_cont = cont;
        }
        s_diag.cont = s_adc_cont;
    }
    s_in_poll = false;
    xSemaphoreGive(s_lock);
    if (!ok)
        LOG_THROTTLED_W(TAG, 60000, "status read failed");
    return ok;
}

void bq25798_service_irq(void) {
    if (!s_ready)
        return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ints++;
    (void)read_status();   /* the block read includes REG22..27 → clears them */
    xSemaphoreGive(s_lock);
    const uint8_t *f = s_st.flags;
    if (f[0] || f[1] || f[2] || f[3] || f[4] || f[5])
        ESP_LOGI(TAG, "INT flags %02X %02X %02X %02X | fault %02X %02X", f[0], f[1], f[2], f[3],
                 f[4], f[5]);
}

bool bq25798_snapshot(bq_status_t *st, bq_adc_t *adc, bool *adc_ok) {
    if (!s_st_ok)
        return false;
    if (st)
        *st = s_st;
    if (adc)
        *adc = s_adc;
    if (adc_ok)
        *adc_ok = s_adc_ok;
    return true;
}

bool bq25798_adc_diag(bq_adc_diag_t *d) {
    if (!s_ready || !d)
        return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_diag.wr = s_wr_total;
    s_diag.last_good_s = s_last_good_us < 0 ? -1
        : (int32_t)((esp_timer_get_time() - s_last_good_us) / 1000000);
    *d = s_diag;
    xSemaphoreGive(s_lock);
    return true;
}

esp_err_t bq25798_adc_override(int dis0, int sample, bool reset, int vindpm_mv) {
    if (!s_ready)
        return ESP_ERR_INVALID_STATE;
    if (dis0 > 0xFE || sample > 3 || (vindpm_mv >= 0 && (vindpm_mv < 3600 || vindpm_mv > 22000)))
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = ESP_OK;
    if (reset) {
        /* REG_RST (REG09 b6) brings back POR defaults — EN_CHG=1 among them,
         * which with no cell starts the BAT/SYS triangle. So, under the same
         * lock and whatever the REG09 write returned (it may have reset and
         * still NACKed): EN_CHG off first, then the full apply(), each
         * retried (review minor 3). */
        uint8_t r9;
        e = rd(0x09, &r9, 1);
        if (e == ESP_OK)
            e = wr(0x09, r9 | 0x40);
        if (!s_want.chg || !chg_allowed()) {
            esp_err_t e2 = chg_off();
            if (e == ESP_OK) e = e2;
        }
    }
    if (dis0 != -2)
        s_ovr_dis0 = dis0;
    if (sample != -2)
        s_ovr_sample = sample;
    if (vindpm_mv == -1) {
        s_ovr_vindpm = -1;   /* back to the chip / the 5 V policy */
    } else if (vindpm_mv >= 0) {
        s_ovr_vindpm = vindpm_mv / 100;
        esp_err_t ev = wr(BQ_REG_VINDPM, (uint8_t)s_ovr_vindpm);
        if (e == ESP_OK) e = ev;
    }
    esp_err_t ea = ESP_FAIL;
    for (int k = 0; k < 3 && ea != ESP_OK; k++)
        ea = apply();
    if (e == ESP_OK) e = ea;
    s_adc_started = false;   /* the next poll restarts the ADC with adc_ctl() */
    xSemaphoreGive(s_lock);
    ESP_LOGW(TAG, "ADC override: dis0 %s0x%02X, sample %d, reset %d, VINDPM %d mV → %s",
             s_ovr_dis0 < 0 ? "default " : "", s_ovr_dis0 < 0 ? 0 : s_ovr_dis0,
             s_ovr_sample < 0 ? 1 : s_ovr_sample, reset,
             s_ovr_vindpm < 0 ? -1 : s_ovr_vindpm * 100, esp_err_to_name(e));
    return e;
}

int bq25798_regs_json(char *out, size_t cap) {
    if (!s_ready || !out || cap < 2)
        return -1;
    /* The whole map in one read (the chip allows crossing register
     * boundaries, §7.3.14.7), plus REG31..42 again as single 2-byte reads:
     * if the block read were the problem the two would differ (#168). */
    uint8_t map[BQ_REG_PART + 1], adc[BQ_ADC_LEN];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = rd(0x00, map, sizeof(map));
    for (int i = 0; e == ESP_OK && i < BQ_ADC_LEN; i += 2)
        e = rd((uint8_t)(BQ_REG_ADC0 + i), adc + i, 2);
    xSemaphoreGive(s_lock);
    if (e != ESP_OK)
        return snprintf(out, cap, "{\"err\":\"%s\"}", esp_err_to_name(e));
    int n = snprintf(out, cap, "{\"map\":\"");
    for (size_t i = 0; i < sizeof(map) && n > 0 && (size_t)n + 3 < cap; i++)
        n += snprintf(out + n, cap - (size_t)n, "%02X", map[i]);
    if (n > 0 && (size_t)n < cap)
        n += snprintf(out + n, cap - (size_t)n, "\",\"adc_single\":\"");
    for (size_t i = 0; i < sizeof(adc) && n > 0 && (size_t)n + 3 < cap; i++)
        n += snprintf(out + n, cap - (size_t)n, "%02X", adc[i]);
    /* hw's A/B test: what happened since the last dump. Consumed here. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t fa[6];
    memcpy(fa, s_flag_acc, sizeof(fa));
    memset(s_flag_acc, 0, sizeof(s_flag_acc));
    uint32_t ints = s_ints, rw = s_vindpm_rw, good = s_diag.good, bad = s_diag.bad;
    s_ints = 0;
    /* #168 bus diagnostics: the last bad cycle's failed ops, and writes. */
    char errs[BQ_DIAG_ERRS * 12 + 1];
    errs[0] = '\0';
    for (int i = 0, o = 0; i < s_diag.bad_nerr && i < BQ_DIAG_ERRS; i++)
        o += snprintf(errs + o, sizeof(errs) - (size_t)o, "%s%c%02X=%04X", i ? "," : "",
                      s_diag.bad_err[i].op, s_diag.bad_err[i].reg, s_diag.bad_err[i].err);
    uint32_t wr = s_wr_total, wsg = s_wr_since_good, bwsg = s_diag.bad_wr_since_good;
    unsigned bops = s_diag.bad_ops;
    xSemaphoreGive(s_lock);
    if (n > 0 && (size_t)n < cap)
        n += snprintf(out + n, cap - (size_t)n,
                      "\",\"flags_acc\":\"%02X%02X%02X%02X%02X%02X\",\"ints\":%lu,"
                      "\"vindpm_rw\":%lu,\"good\":%lu,\"bad\":%lu,\"wr\":%lu,"
                      "\"wr_since_good\":%lu,\"bad_wr_since_good\":%lu,\"bad_ops\":%u,"
                      "\"bad_errs\":\"%s\"}",
                      fa[0], fa[1], fa[2], fa[3], fa[4], fa[5], (unsigned long)ints,
                      (unsigned long)rw, (unsigned long)good, (unsigned long)bad,
                      (unsigned long)wr, (unsigned long)wsg, (unsigned long)bwsg, bops, errs);
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

void bq25798_apply_config(void) {
    if (!s_ready)
        return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = wr16(BQ_REG_ICHG, ichg_want());
    /* bq_chg_allow OFF takes effect now, not at the next poll (#171). */
    bool allow = chg_allowed();
    esp_err_t ec = ESP_OK;
    if (!allow) {
        s_want.chg = false;
        ec = chg_off();
    }
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "ICHG → %d mA (%s), charging %s (%s)", (int)ichg_want() * 10,
             esp_err_to_name(e), allow ? "allowed" : "OFF by bq_chg_allow", esp_err_to_name(ec));
}

/* ── #211 debug tools (cmd/bq_debug, bq25798_dbg.h) ─────────────────────── */

static const uint8_t CFG_REGS[10] = {0x00, 0x0F, 0x10, 0x14, 0x17, 0x18, 0x2E, 0x2F, 0x30, 0x48};

/* Lock held. REG00 0F 10 14 17 18 2E 2F 30 48 (hw 5243). */
static void read_cfg(uint8_t out[10]) {
    for (int i = 0; i < 10; i++)
        if (rd(CFG_REGS[i], &out[i], 1) != ESP_OK)
            out[i] = 0xEE;
}

typedef struct {
    bool sample;   /* else: trace dump */
    int  n, ms, start;
} dbg_job_t;

static char s_dbg_out[1800];   /* one chunk; only one debug task at a time */

static void dbg_topic(char *t, size_t cap, const char *leaf) {
    snprintf(t, cap, "%s/diag/%s", mqtt_topic_base(), leaf);
}

static void dbg_dump(void) {
    char topic[80];
    dbg_topic(topic, sizeof(topic), "bq_trace");
    if (!s_trace) {
        mqtt_pub(topic, "{\"from\":0,\"total\":0,\"e\":[]}");
        return;
    }
    unsigned total;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    total = bq_trace_count(s_trace);
    xSemaphoreGive(s_lock);
    for (unsigned from = 0; from < total || from == 0; from += 16) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int n = bq_trace_json(s_trace, from, 16, s_dbg_out, sizeof(s_dbg_out));
        xSemaphoreGive(s_lock);
        if (n > 0)
            mqtt_pub(topic, s_dbg_out);
        vTaskDelay(pdMS_TO_TICKS(100));
        if (total == 0)
            break;
    }
}

static void dbg_sample(const dbg_job_t *j) {
    char topic[80];
    dbg_topic(topic, sizeof(topic), "bq_sample");
    bq_sample_t *buf = heap_caps_calloc((size_t)j->n, sizeof(bq_sample_t), MALLOC_CAP_SPIRAM);
    if (!buf) {
        mqtt_pub(topic, "{\"err\":\"nomem\"}");
        return;
    }
    uint8_t cfg[10];
    float t0 = diag_mcu_temp_c();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    read_cfg(cfg);
    xSemaphoreGive(s_lock);
    const int64_t t_start = esp_timer_get_time();
    for (int i = 0; i < j->n; i++) {
        bq_sample_t *x = &buf[i];
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (i == 0 && j->start >= 0) {
            (void)wr(BQ_REG_ADC_CTRL, (uint8_t)j->start);
            s_adc_cont = !(j->start & 0x40);
            s_adc_started = (j->start & BQ_ADC_EN) != 0;
        }
        esp_err_t e = rd(BQ_REG_ADC_CTRL, &x->ctl, 1);
        if (e == ESP_OK) e = rd(BQ_REG_ADC0, x->adc, BQ_SAMPLE_ADC);
        if (e == ESP_OK) e = rd(BQ_REG_STAT0, x->st, sizeof(x->st));   /* 1B..21: no FLAGs */
        xSemaphoreGive(s_lock);
        x->t_ms = (uint16_t)((esp_timer_get_time() - t_start) / 1000);
        x->edges = (uint16_t)board_irq_edges();
        x->err = e != ESP_OK;
        if (i + 1 < j->n)
            vTaskDelay(pdMS_TO_TICKS(j->ms));
    }
    float t1 = diag_mcu_temp_c();
    for (int from = 0; from < j->n; from += 16) {
        int cnt = j->n - from < 16 ? j->n - from : 16;
        if (bq_sample_json(&buf[from], (unsigned)from, (unsigned)cnt, (unsigned)j->n, j->start,
                           j->ms, cfg, t0, t1, s_dbg_out, sizeof(s_dbg_out)) > 0)
            mqtt_pub(topic, s_dbg_out);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    heap_caps_free(buf);
}

static void dbg_task(void *arg) {
    dbg_job_t j = *(dbg_job_t *)arg;
    free(arg);
    if (j.sample)
        dbg_sample(&j);
    else
        dbg_dump();
    s_dbg_busy = false;
    vTaskDelete(NULL);
}

static bool dbg_start(const dbg_job_t *j) {
    if (s_dbg_busy)
        return false;
    dbg_job_t *a = malloc(sizeof(*a));
    if (!a)
        return false;
    *a = *j;
    s_dbg_busy = true;
    /* Internal-RAM stack: I²C only, but never a PSRAM stack near the bus (#117). */
    if (xTaskCreatePinnedToCore(dbg_task, "bq_dbg", 4096, a, 3, NULL, tskNO_AFFINITY) != pdPASS) {
        free(a);
        s_dbg_busy = false;
        return false;
    }
    return true;
}

int bq25798_debug_cmd(const char *json, char *reply, size_t cap) {
    bq_dbg_cmd_t c = bq_dbg_parse(json, &s_dbg);
    const char *note = "";
    if (!s_ready) {
        note = "no BQ25798";
    } else if (c.bad) {
        note = "value out of range: nothing applied";
    } else {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (c.changed) {
            bool khz = c.set.i2c_khz != s_dbg.i2c_khz;
            bool dis1 = c.set.dis1 != s_dbg.dis1;
            s_dbg = c.set;
            i2c_bus0_set_quiet(s_dbg.bus0_quiet);
            if (khz) {
                i2c_xport_close(&s_x);
                uint32_t hz = s_dbg.i2c_khz ? s_dbg.i2c_khz * 1000u : 100000u;
                if (i2c_xport_open(&s_x, CB_BUS0, BQ25798_ADDR, hz, 0) != ESP_OK) {
                    (void)i2c_xport_open(&s_x, CB_BUS0, BQ25798_ADDR, 100000, 0);
                    s_dbg.i2c_khz = 0;
                    note = "i2c reopen failed: back at 100 kHz";
                }
            }
            if (dis1)
                (void)wr(BQ_REG_ADC_DIS1, s_dbg.dis1 >= 0 ? (uint8_t)s_dbg.dis1 : BQ_ADC_DIS1_ALL);
        }
        if (c.ctl >= 0) {
            (void)wr(BQ_REG_ADC_CTRL, (uint8_t)c.ctl);
            s_adc_cont = !(c.ctl & 0x40);
            s_adc_started = (c.ctl & BQ_ADC_EN) != 0;
        }
        if (c.trace == BQ_TRACE_ARM) {
            if (!s_trace)
                s_trace = heap_caps_calloc(1, sizeof(*s_trace), MALLOC_CAP_SPIRAM);
            if (s_trace) {
                s_trace->head = 0;
                uint8_t cfg[10];
                read_cfg(cfg);
                s_trace_on = true;
                trace('c', 0x00, cfg, sizeof(cfg), ESP_OK);
            } else {
                note = "trace: no memory";
            }
        } else if (c.trace == BQ_TRACE_OFF) {
            s_trace_on = false;
        }
        xSemaphoreGive(s_lock);
        if (c.trace == BQ_TRACE_DUMP || c.sample_n) {
            dbg_job_t j = {.sample = c.sample_n > 0, .n = c.sample_n, .ms = c.sample_ms,
                           .start = c.sample_start};
            if (!dbg_start(&j))
                note = "busy: a sample or dump is still running";
        }
        ESP_LOGW(TAG, "cmd/bq_debug: no_writes %d read_single %d quiet %d restart %u poll %lu ms "
                      "i2c %u kHz dis1 %d%s%s",
                 s_dbg.no_writes, s_dbg.read_single, s_dbg.bus0_quiet, s_dbg.restart_mode,
                 (unsigned long)s_dbg.poll_ms, s_dbg.i2c_khz, s_dbg.dis1, *note ? " — " : "", note);
    }
    return bq_dbg_json(&s_dbg, s_skipped_wr, board_irq_edges(), s_trace_on,
                       s_trace ? bq_trace_count(s_trace) : 0, note, reply, cap);
}
