/* bq25798_regs.h — BQ25798 register map + snapshot decode, pure C.
 *
 * Register numbers and fields from TI SLUSDV2C §7.5. 16-bit registers are
 * MSB first (lower address = high byte); multi-byte reads may cross
 * register boundaries (§7.3.14.7), so the driver fetches the status and
 * ADC blocks in one read each and this header decodes them. No ESP deps —
 * unit-tested on the host (tests/native/test_bq25798.c). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BQ25798_ADDR       0x6B
#define BQ_REG_ICHG        0x03   /* 16 bit, 10 mA/bit, 50..5000 mA */
#define BQ_REG_VINDPM      0x05   /* 8 bit, 100 mV/bit, 3600..22000 mV (§7.5.1.4) */
#define BQ_REG_IINDPM      0x06   /* 16 bit, 10 mA/bit, 100..3300 mA (§7.5.1.5) */
#define BQ_REG_CTRL0       0x0F
#define BQ_REG_CTRL1       0x10   /* WATCHDOG[2:0], WD_RST bit3 */
#define BQ_REG_CTRL5       0x14   /* REG14 Charger Control 5 */
#define BQ_CTRL5_EN_IBAT   0x20   /* b5: IBAT discharge sensing on battery only / HIZ (POR 0) */
#define BQ_REG_MPPT        0x15
#define BQ_REG_STAT0       0x1B   /* status block 0x1B..0x27 */
#define BQ_STAT_LEN        13
#define BQ_REG_MASK2       0x2A
#define BQ_REG_ADC_CTRL    0x2E
#define BQ_REG_ADC_DIS0    0x2F
#define BQ_REG_ADC_DIS1    0x30
#define BQ_REG_ADC0        0x31   /* ADC block 0x31..0x42 */
#define BQ_ADC_LEN         18
#define BQ_REG_PART        0x48

#define BQ_PN_BQ25798      3      /* REG48 PN[5:3] */
#define BQ_CTRL1_WD_MASK   0x07
#define BQ_MPPT_EN         0x01
#define BQ_CTRL0_EN_CHG    0x20   /* REG0F bit5 */
/* IINDPM set explicitly: with D+/D- floating, BC1.2 detection may pick SDP
 * (500 mA) and throttle the input (§7.5.1.5). 3000 mA = the POR value. */
#define BQ_IINDPM_MA       3000
#define BQ_MASK2_ADC_DONE  0x20
/* ADC, 14-bit effective (≈ half the 15-bit conversion time): continuous
 * while an input is present (≈540 µA, nothing on J1), one-shot on battery
 * (≈17 µA). #168: on board #2 the one-shot never left a real conversion. */
#define BQ_ADC_EN          0x80
#define BQ_ADC_ONESHOT     0xD0   /* ADC_EN | ADC_RATE | ADC_SAMPLE=1 */
#define BQ_ADC_CONT        0x90   /* ADC_EN | ADC_SAMPLE=1 */
#define BQ_REG_ADC_CTL_LEN 3      /* REG2E..REG30 read back for diag/charger */
#define BQ_ADC_DIS1_ALL    0xF0   /* D+, D-, VAC2, VAC1 off — not wired */
/* REG2F b2 TS_ADC_DIS (#224). Firmware never uses the TS reading, and with
 * the TS channel on the ADC works on battery only above VBAT 3.2 V (2.9 V
 * with it off, §7.3.10) and keeps REGN up there (§7.3.4.1, quiescent
 * current). TS protection (JEITA, the comparators) doesn't need the channel. */
#define BQ_ADC_DIS0_TS     0x04
#define BQ_ADC_DIS0_DEF    BQ_ADC_DIS0_TS

/* REG2F to write: the cmd/charger_adc override (#168) when set, else the
 * default (TS off). */
static inline uint8_t bq_dis0_want(int ovr) { return ovr >= 0 ? (uint8_t)ovr : BQ_ADC_DIS0_DEF; }
/* REG14 to write: EN_IBAT on, every other field kept (#224) — so ibat_ma
 * shows the real discharge current while the battery feeds the board. */
static inline uint8_t bq_ctrl5_want(uint8_t cur) { return (uint8_t)(cur | BQ_CTRL5_EN_IBAT); }

/* MPPT: VINDPM = 81.25 % of the panel's open-circuit voltage (a crystalline
 * panel's Vmp/Voc is ~0.8; TI's default 87.5 % sits above the knee),
 * VOC measured after 300 ms every 2 min, MPPT on. */
#define BQ_MPPT_CFG        ((4u << 5) | (1u << 3) | (1u << 1) | BQ_MPPT_EN)

typedef enum {
    BQ_CHG_IDLE = 0, BQ_CHG_TRICKLE, BQ_CHG_PRE, BQ_CHG_FAST, BQ_CHG_TAPER,
    BQ_CHG_RSVD, BQ_CHG_TOPOFF, BQ_CHG_DONE,
} bq_chg_t;

typedef struct {
    bool     pg;            /* power good: a usable input on VBUS */
    bool     vbus_present;
    bool     vbat_present;
    bool     wd_expired;
    bool     vindpm, iindpm, treg;
    bool     vsys_stat;     /* REG1E bit4: SYS in VSYSMIN regulation (BAT < VSYSMIN) */
    uint8_t  vbus_stat;     /* REG1C[4:1]: 0 none, 1 SDP 500 mA, 2 CDP, 3 DCP, 5 unknown 3 A, 6 non-std, 8 not qualified */
    bq_chg_t chg;
    uint8_t  ts;            /* REG1F: cold/cool/warm/hot bits */
    uint8_t  fault0, fault1;
    uint8_t  flags[6];      /* REG22..27, read-to-clear */
} bq_status_t;

/* ADC channels, as bits of bq_adc_t.bad (#211). */
#define BQ_CH_IBUS 0x01
#define BQ_CH_IBAT 0x02
#define BQ_CH_VBUS 0x04
#define BQ_CH_VBAT 0x08
#define BQ_CH_VSYS 0x10
#define BQ_CH_TDIE 0x20
#define BQ_CH_ALL  0x3F

typedef struct {
    int16_t ibus_ma, ibat_ma;   /* ibat > 0 charging, < 0 discharging */
    uint16_t vbus_mv, vbat_mv, vsys_mv;
    float   tdie_c;
    uint8_t bad;                /* BQ_CH_* not to be believed (#211); 0 = all good */
} bq_adc_t;

/* Is this channel of the bank a real reading? */
static inline bool bq_ch_ok(const bq_adc_t *a, uint8_t ch) { return !(a->bad & ch); }

#define BQ_DIAG_ERRS 6

/* Raw ADC read-back for diag/charger (#168): REG2E..30 as last read, the
 * last REG31..42 block, and how many cycles were good / implausible / not
 * finished at a poll. */
typedef struct {
    uint8_t  ctl, dis0, dis1;
    bool     cont;
    uint32_t good, bad, wait;
    uint32_t restarts;               /* stall restarts since boot (#211) */
    int32_t  last_good_s;            /* age of the last good bank, -1 = none this boot */
    uint8_t  raw[BQ_ADC_LEN];        /* the last cycle read */
    uint8_t  raw_good[BQ_ADC_LEN];   /* the last cycle that passed the gate */
    /* Bus diagnostics for the last BAD cycle (#168, hw: tell a NACKed or
     * stretched read into a zero buffer from a corrupted BQ write that
     * resets the ADC): every failed read/write of that poll and how many
     * writes the chip took since the last good cycle. */
    uint32_t wr;                     /* BQ writes since boot */
    uint32_t bad_wr_since_good;      /* writes between the last good and the last bad cycle */
    uint8_t  bad_ops;                /* bus operations in the bad cycle's poll, up to the ADC read */
    uint8_t  bad_nerr;
    struct { char op; uint8_t reg; uint16_t err; } bad_err[BQ_DIAG_ERRS];
} bq_adc_diag_t;

static inline uint16_t bq_u16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* REG1B..REG27 snapshot → status. */
static inline void bq_decode_status(const uint8_t r[BQ_STAT_LEN], bq_status_t *s) {
    s->iindpm       = r[0] & 0x80;
    s->vindpm       = r[0] & 0x40;
    s->wd_expired   = r[0] & 0x20;
    s->pg           = r[0] & 0x08;
    s->vbus_present = r[0] & 0x01;
    s->chg          = (bq_chg_t)(r[1] >> 5);
    s->vbus_stat    = (r[1] >> 1) & 0x0F;
    s->treg         = r[2] & 0x04;
    s->vbat_present = r[2] & 0x01;
    s->vsys_stat    = r[3] & 0x10;
    s->ts           = r[4] & 0x0F;
    s->fault0       = r[5];
    s->fault1       = r[6];
    for (int i = 0; i < 6; i++)
        s->flags[i] = r[7 + i];
}

/* Which channels of a "finished" bank can be real (#168, #211).
 *
 * Each channel has its own range for this board (rev4: 1S cell, J1 up to a
 * 24 V panel). A channel outside its range is one of two things:
 *  - still its POR default (0, TDIE 0xF800 = -1024 °C): the conversion
 *    stopped before it — ex04 after a restart gave VBUS 11982 mV, VSYS
 *    3854 mV and an unwritten TDIE. Only that channel is dropped;
 *  - any other value (ex02: VSYS 18-22 V, TDIE 353-418 °C, climbing):
 *    the ADC is converting garbage, so nothing in the bank is believed.
 * With PG the chip runs the system, so VBUS and VSYS cannot read ~0; on
 * battery VBUS 0 is real. adc_ok (the return) = VBUS and VSYS are good;
 * without them the whole bank is dropped (an all-zero stalled bank has
 * IBUS/IBAT/VBAT 0 "in range", but nothing was written). A channel the
 * REG2F override disabled (dis0, b7 IBUS … b1 TDIE) holds a stale value
 * and is dropped too. */
#define BQ_ADC_MIN_RAIL_MV 2500
#define BQ_ADC_VBUS_MAX_MV 26000
#define BQ_ADC_VSYS_MAX_MV 5500
#define BQ_ADC_VBAT_MAX_MV 5000
#define BQ_ADC_IBUS_MAX_MA 3500
#define BQ_ADC_IBAT_MAX_MA 5000
#define BQ_ADC_TDIE_POR_C  (-1024.0f)

static inline bool bq_adc_check(const bq_status_t *s, bq_adc_t *a, uint8_t dis0) {
    uint8_t bad = 0, garbage = 0;
    int vbus_min = s->pg ? BQ_ADC_MIN_RAIL_MV : 0;
#define BQ_RANGE_(ch, v, lo, hi, por) \
    if ((v) < (lo) || (v) > (hi)) { bad |= (ch); if ((v) != (por)) garbage = 1; }
    BQ_RANGE_(BQ_CH_IBUS, a->ibus_ma, -BQ_ADC_IBUS_MAX_MA, BQ_ADC_IBUS_MAX_MA, 0)
    BQ_RANGE_(BQ_CH_IBAT, a->ibat_ma, -BQ_ADC_IBAT_MAX_MA, BQ_ADC_IBAT_MAX_MA, 0)
    BQ_RANGE_(BQ_CH_VBUS, (int)a->vbus_mv, vbus_min, BQ_ADC_VBUS_MAX_MV, 0)
    BQ_RANGE_(BQ_CH_VBAT, (int)a->vbat_mv, 0, BQ_ADC_VBAT_MAX_MV, 0)
    BQ_RANGE_(BQ_CH_VSYS, (int)a->vsys_mv, BQ_ADC_MIN_RAIL_MV, BQ_ADC_VSYS_MAX_MV, 0)
    BQ_RANGE_(BQ_CH_TDIE, a->tdie_c, -40.0f, 150.0f, BQ_ADC_TDIE_POR_C)
#undef BQ_RANGE_
    if (dis0 & 0x80) bad |= BQ_CH_IBUS;
    if (dis0 & 0x40) bad |= BQ_CH_IBAT;
    if (dis0 & 0x20) bad |= BQ_CH_VBUS;
    if (dis0 & 0x10) bad |= BQ_CH_VBAT;
    if (dis0 & 0x08) bad |= BQ_CH_VSYS;
    if (dis0 & 0x02) bad |= BQ_CH_TDIE;
    if (garbage || (bad & (BQ_CH_VBUS | BQ_CH_VSYS)))
        bad = BQ_CH_ALL;
    a->bad = bad;
    return bad != BQ_CH_ALL;
}

/* A continuous ADC that stalls stays stalled (#211): both rev4.3 boards
 * gave good cycles after boot, then only bad banks (all zero + TDIE 0xF800
 * on #2, impossible, climbing values on #3) for hours, and the driver never
 * touched REG2E again. Field read-out of v0.19.19 (#211, 11-11): the fault
 * is inside the chip — a POR gives 1 good cycle, each REG2E restart 0-4,
 * then it stalls within seconds; one-shot never gave a single good cycle
 * (0 of ~130 on both boards), so the v0.19.19 one-shot fallback is gone.
 * Instead: after BQ_ADC_BAD_RUN bad continuous banks in a row, restart it
 * (REG2E 0x00, then the normal start), with no cap. The run of bad banks
 * IS the rate limit: at most one restart per BQ_ADC_BAD_RUN polls, and the
 * first cycle after each restart is the one that tends to be good.
 * One-shot bad cycles (battery only, no PG) never ask for a restart. */
#define BQ_ADC_BAD_RUN     3

typedef struct {
    uint8_t  bad_run;    /* bad continuous banks in a row */
    uint8_t  wait_run;   /* polls in a row that found the cycle unfinished (#225) */
    uint32_t restarts;   /* since boot, for diag/charger */
} bq_adc_watch_t;

/* Feed one finished cycle; true = restart the ADC now. */
static inline bool bq_adc_watch(bq_adc_watch_t *w, bool good, bool cont) {
    w->wait_run = 0;   /* it finished: not stuck */
    if (good) {
        w->bad_run = 0;
        return false;
    }
    if (!cont)
        return false;
    if (++w->bad_run < BQ_ADC_BAD_RUN)
        return false;
    w->bad_run = 0;
    w->restarts++;
    return true;
}

/* #225: a poll found the cycle NOT finished (one-shot: ADC_EN still set;
 * continuous: ADC_EN dropped). A 14-bit cycle takes ~84 ms against a 10 s
 * poll, so BQ_ADC_BAD_RUN such polls in a row = stuck: true = restart it
 * (REG2E 0x00, then the start), in either mode. Before #225 a one-shot was
 * blindly re-armed every poll, finished or not — that was its only recovery;
 * now a running one-shot is left alone and this is the recovery. */
static inline bool bq_adc_watch_wait(bq_adc_watch_t *w) {
    if (++w->wait_run < BQ_ADC_BAD_RUN)
        return false;
    w->wait_run = 0;
    w->restarts++;
    return true;
}

/* #225: how old the last good bank may be and still count as valid. A bad
 * bank already clears it; this covers the paths that never produce a bank
 * (a stuck cycle, an ADC_CTRL read that fails while the status read works),
 * which used to leave an old bank "valid" forever — and bq_policy_step
 * (MPPT, VINDPM, cell detection), telemetry and the OLED trusted it.
 * BQ_ADC_BAD_RUN polls + 5 s margin; poll_ms = the poll period (10 s, or
 * the #211 debug poll_ms when longer). */
#define BQ_POLL_MS 10000
static inline int64_t bq_adc_max_age_us(int poll_ms) {
    int p = poll_ms > BQ_POLL_MS ? poll_ms : BQ_POLL_MS;
    return (int64_t)p * 1000 * BQ_ADC_BAD_RUN + 5000000;
}
/* last_good_us < 0 = never had a good bank. */
static inline bool bq_adc_fresh(int64_t last_good_us, int64_t now_us, int poll_ms) {
    return last_good_us >= 0 && now_us - last_good_us <= bq_adc_max_age_us(poll_ms);
}

/* What the driver wants from the charger, decided per poll from status +
 * ADC (#57, the rev4.3 bring-up and the power review):
 * - Charging only with a cell: with EN_CHG=0 and no cell the BQ holds BAT
 *   at ~2.5 V and SYS steady at VSYSMIN (§7.3.6, case 1); with charging on
 *   and no cell BAT/SYS run a triangle up to BATOVP/SYSOVP with the converter
 *   off in between (case 2). With a valid ADC: a cell = VBAT ≥ BQ_CELL_MV on
 *   BQ_CELL_POLLS polls in a row; VBAT < BQ_NOCELL_MV once (the triangle
 *   dips to ~2.5 V) drops it again. A cell below 3.0 V isn't charged.
 * - Without a valid ADC (board #2's ADC never converts, #168): a cell =
 *   VBAT_PRESENT_STAT (VBAT > VBAT_UVLOZ, 2.5–2.7 V without the ship FET,
 *   §7.5.1.29) on BQ_CELL_POLLS polls in a row, dropped when it clears. The
 *   no-cell BAT sits at ~2.5 V, right at that threshold, so a false "present"
 *   is possible: charging into no cell runs the case-2 triangle, which ends
 *   in VBAT_OVP / VSYS_OVP (REG20 b5 / REG21 b6, flags REG26 b5 / REG27 b6).
 *   ANY OVP seen — charging or not, so also the latched flag a reboot finds
 *   after the triangle dropped the board (the BQ stays powered from J1 and
 *   keeps it) — drops the cell and holds detection off for
 *   BQ_NOCELL_HOLD_POLLS (10 min at the 10 s poll). The driver also reacts
 *   at once in the IRQ path (bq_policy_ovp), not only at the next poll.
 * - MPPT only with a cell above VSYSMIN (VSYS_STAT 0) and a panel-like input
 *   (VBUS ≥ BQ_MPPT_MIN_VBUS_MV): during each VOC sample the converter stops
 *   and SYS runs from the battery (§7.3.6.3).
 * - A 5 V USB-like input (VBUS < BQ_MPPT_MIN_VBUS_MV) gets VINDPM 3.9 V; the
 *   plug-in default VBUS−0.7 V leaves no room for the SS34 drop (§7.5.1.4). */
#define BQ_CELL_MV           3000
#define BQ_NOCELL_MV         2800
#define BQ_CELL_POLLS        3
#define BQ_NOCELL_HOLD_POLLS 60
#define BQ_MPPT_MIN_VBUS_MV  6000
#define BQ_VINDPM_USB_REG    39      /* 3.9 V */

typedef struct {
    int  cell_polls;
    bool cell;
    int  hold;        /* polls left with cell detection off after an OVP */
} bq_policy_t;

/* The no-cell triangle's end (§7.3.6 case 2): VBAT or VSYS over-voltage, as
 * live status or as a latched flag (REG26/27, read-to-clear). */
static inline bool bq_ovp(const bq_status_t *s) {
    return (s->fault0 & 0x20) || (s->fault1 & 0x40) || (s->flags[4] & 0x20) ||
           (s->flags[5] & 0x40);
}

typedef struct {
    bool    chg, mppt;
    uint8_t vindpm;   /* register value to hold, 0 = leave it to the chip / MPPT */
} bq_wants_t;

/* An OVP: no cell, detection held off (see above). */
static inline void bq_policy_ovp(bq_policy_t *p) {
    p->cell = false;
    p->cell_polls = 0;
    p->hold = BQ_NOCELL_HOLD_POLLS;
}

/* ovp_seen: bq_ovp() on any status read since the last step (the IRQ path
 * reads — and so clears — the flags too). */
static inline bq_wants_t bq_policy_step(const bq_status_t *s, const bq_adc_t *a, bool adc_ok,
                                        bool ovp_seen, bq_policy_t *p) {
    if (ovp_seen)
        bq_policy_ovp(p);
    if (p->hold > 0) {
        p->hold--;
    } else if (adc_ok && bq_ch_ok(a, BQ_CH_VBAT)) {
        if (a->vbat_mv >= BQ_CELL_MV) {
            if (p->cell_polls < BQ_CELL_POLLS) p->cell_polls++;
            if (p->cell_polls >= BQ_CELL_POLLS) p->cell = true;
        } else {
            p->cell_polls = 0;
            if (a->vbat_mv < BQ_NOCELL_MV) p->cell = false;
        }
    } else if (s->vbat_present) {
        if (p->cell_polls < BQ_CELL_POLLS) p->cell_polls++;
        if (p->cell_polls >= BQ_CELL_POLLS) p->cell = true;
    } else {
        p->cell_polls = 0;
        p->cell = false;
    }
    bq_wants_t w = {.chg = p->cell, .mppt = false, .vindpm = 0};
    if (adc_ok && a->vbus_mv > 0) {
        bool panel = a->vbus_mv >= BQ_MPPT_MIN_VBUS_MV;
        w.mppt = panel && p->cell && !s->vsys_stat;
        if (!panel) w.vindpm = BQ_VINDPM_USB_REG;
    }
    return w;
}

/* REG31..REG42 snapshot → ADC values. IBUS/IBAT/TDIE are two's complement. */
static inline void bq_decode_adc(const uint8_t r[BQ_ADC_LEN], bq_adc_t *a) {
    a->ibus_ma = (int16_t)bq_u16(&r[0x31 - 0x31]);
    a->ibat_ma = (int16_t)bq_u16(&r[0x33 - 0x31]);
    a->vbus_mv = bq_u16(&r[0x35 - 0x31]);
    a->vbat_mv = bq_u16(&r[0x3B - 0x31]);
    a->vsys_mv = bq_u16(&r[0x3D - 0x31]);
    a->tdie_c  = (int16_t)bq_u16(&r[0x41 - 0x31]) * 0.5f;
    a->bad     = 0;
}

/* The charge current is capped whatever the knob says. rev4.3 (#171, hw #161
 * 4215): no current limit between cell and SYS, J2 is a 2 A JST-PH, and a 2 Ah
 * cell at 2 A is ~1 C — 1.5 A then. rev4.4 (hw/rev4.4 64ba4cf README): F1, the
 * 2 A-hold PTC, won't trip on a ~2 Ω U2 fault (1.85–2.1 A from a cell), so hw
 * asks for ICHG ≤ 1.2 A — one cap for every rev4 board (the knob's default is
 * 1000 mA, so nothing at the default changes). */
#define BQ_ICHG_MAX_REV4_MA 1200

/* Applied whatever `board` says: the driver only runs on rev4 — and on an
 * undecided board while board_detect probes, when app_config_board() is
 * still AUTO (review of 4cc8d90). */
static inline int bq_ichg_clamp_ma(int ma) {
    return ma > BQ_ICHG_MAX_REV4_MA ? BQ_ICHG_MAX_REV4_MA : ma;
}

/* `bq_chg_allow` defaults OFF until the v0.21 freeze: every config reset
 * (factory reset, BOOT hold, HIL, an NVS-init fallback) must come back with
 * charging held off — no rev4 board runs unattended yet, and enabling is one
 * cmd/cfg per board (review of 4cc8d90). */
#define BQ_CHG_ALLOW_DEFAULT false

/* The operator's kill switch (`bq_chg_allow`, #171): OFF holds charging off
 * whatever the cell detection decided. MPPT and VINDPM stay as decided. */
static inline bq_wants_t bq_allow(bq_wants_t w, bool allow) {
    if (!allow) w.chg = false;
    return w;
}

/* ICHG register value for a charge current, clamped to the chip's range. */
static inline uint16_t bq_ichg_reg(int ma) {
    if (ma < 50) ma = 50;
    if (ma > 5000) ma = 5000;
    return (uint16_t)(ma / 10);
}

static inline const char *bq_chg_name(bq_chg_t c) {
    static const char *const N[8] = {"idle", "trickle", "precharge", "fast",
                                     "taper", "reserved", "topoff", "done"};
    return N[(unsigned)c & 7];
}

#ifdef __cplusplus
}
#endif
