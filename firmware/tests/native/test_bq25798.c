/* bq25798_regs.h decode (status + ADC snapshots, SLUSDV2C §7.5) and the
 * SC16IS740 baud divisor for the rev4 14.7456 MHz oscillator. */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "bq25798_regs.h"
#include "sc16is740.h"

int main(void) {
    /* REG1B..REG27: PG + VBUS present, CHG_STAT=3 (fast), VBAT present,
     * TS warm, a VBUS_OVP fault, one charger flag. */
    uint8_t st[BQ_STAT_LEN] = {0};
    st[0x1B - 0x1B] = 0x08 | 0x01 | 0x40;   /* PG, VBUS present, VINDPM */
    st[0x1C - 0x1B] = 3 << 5;               /* fast charge */
    st[0x1D - 0x1B] = 0x01;                 /* VBAT present */
    st[0x1F - 0x1B] = 0x02;                 /* TS warm */
    st[0x20 - 0x1B] = 0x40;                 /* VBUS_OVP */
    st[0x22 - 0x1B] = 0x80;                 /* a charger flag */
    bq_status_t s;
    bq_decode_status(st, &s);
    assert(s.pg && s.vbus_present && s.vindpm && !s.iindpm && !s.wd_expired);
    assert(s.chg == BQ_CHG_FAST && s.vbat_present && s.ts == 0x02);
    assert(s.fault0 == 0x40 && s.fault1 == 0 && s.flags[0] == 0x80);
    assert(!s.vsys_stat);

    /* VBUS_STAT decode: REG1C[4:1] */
    st[0x1C - 0x1B] = (3 << 5) | (1 << 1);   /* fast charge, SDP */
    bq_decode_status(st, &s);
    assert(s.chg == BQ_CHG_FAST && s.vbus_stat == 1);
    st[0x1C - 0x1B] = 3 << 5;
    bq_decode_status(st, &s);


    /* REG31..REG42, MSB first; IBAT negative = discharging. */
    uint8_t adc[BQ_ADC_LEN] = {0};
    adc[0x31 - 0x31] = 0x01; adc[0x32 - 0x31] = 0x2C;   /* IBUS 300 mA */
    adc[0x33 - 0x31] = 0xFF; adc[0x34 - 0x31] = 0x38;   /* IBAT -200 mA */
    adc[0x35 - 0x31] = 0x46; adc[0x36 - 0x31] = 0x50;   /* VBUS 18000 mV */
    adc[0x3B - 0x31] = 0x0F; adc[0x3C - 0x31] = 0xA0;   /* VBAT 4000 mV */
    adc[0x3D - 0x31] = 0x0E; adc[0x3E - 0x31] = 0x74;   /* VSYS 3700 mV */
    adc[0x41 - 0x31] = 0x00; adc[0x42 - 0x31] = 0x55;   /* TDIE 42.5 C */
    bq_adc_t a;
    bq_decode_adc(adc, &a);
    assert(a.ibus_ma == 300 && a.ibat_ma == -200);

    /* Charger policy (#57). A cell at 4.0 V on an 18 V panel: charging and
     * MPPT after BQ_CELL_POLLS polls, VINDPM left to MPPT. */
    {
        bq_policy_t p = {0};
        bq_status_t ps = s;
        ps.vsys_stat = false;
        bq_adc_t pa = a;   /* VBUS 18 V, VBAT 4.0 V */
        bq_wants_t w;
        for (int k = 1; k < BQ_CELL_POLLS; k++) {
            w = bq_policy_step(&ps, &pa, true, false, &p);
            assert(!w.chg && !w.mppt && w.vindpm == 0);
        }
        w = bq_policy_step(&ps, &pa, true, false, &p);
        assert(w.chg && w.mppt && w.vindpm == 0);
        /* the cell below VSYSMIN: charge on, MPPT off */
        ps.vsys_stat = true;
        w = bq_policy_step(&ps, &pa, true, false, &p);
        assert(w.chg && !w.mppt);
        ps.vsys_stat = false;
        /* 5 V USB on J1 (4.6 V at VBUS): no MPPT, VINDPM 3.9 V */
        pa.vbus_mv = 4600;
        w = bq_policy_step(&ps, &pa, true, false, &p);
        assert(w.chg && !w.mppt && w.vindpm == BQ_VINDPM_USB_REG);
        /* the no-cell triangle dips to ~2.5 V: charging off at once */
        pa.vbat_mv = 2500;
        w = bq_policy_step(&ps, &pa, true, false, &p);
        assert(!w.chg && !w.mppt);
        /* charging off, no cell: BAT sits at ~2.5 V, stays off */
        for (int k = 0; k < 10; k++)
            assert(!bq_policy_step(&ps, &pa, true, false, &p).chg);
        /* 2.9 V (between the thresholds) neither enables nor drops */
        pa.vbat_mv = 2900;
        for (int k = 0; k < 10; k++)
            assert(!bq_policy_step(&ps, &pa, true, false, &p).chg);
        /* no ADC reading yet: nothing changes, nothing switched on */
        bq_policy_t q = {0};
        w = bq_policy_step(&ps, &pa, false, false, &q);
        assert(!w.chg && !w.mppt && w.vindpm == 0);
    }
    assert(a.vbus_mv == 18000 && a.vbat_mv == 4000 && a.vsys_mv == 3700);
    assert(fabsf(a.tdie_c - 42.5f) < 1e-6f);
    adc[0x41 - 0x31] = 0xFF; adc[0x42 - 0x31] = 0xEC;   /* TDIE -10 C */
    bq_decode_adc(adc, &a);
    assert(fabsf(a.tdie_c + 10.0f) < 1e-6f);

    /* No valid ADC (#168, board #2): the cell comes from VBAT_PRESENT_STAT,
     * and an OVP while charging (the no-cell triangle) drops it and holds
     * detection off for BQ_NOCELL_HOLD_POLLS. */
    {
        bq_status_t ps = {0};
        bq_adc_t za = {0};
        bq_policy_t p = {0};
        ps.pg = true;
        ps.vbat_present = true;
        for (int k = 1; k < BQ_CELL_POLLS; k++)
            assert(!bq_policy_step(&ps, &za, false, false, &p).chg);
        assert(bq_policy_step(&ps, &za, false, false, &p).chg);
        /* no VINDPM / MPPT from a dead ADC (VBUS reads 0) */
        bq_wants_t w = bq_policy_step(&ps, &za, false, false, &p);
        assert(w.chg && !w.mppt && w.vindpm == 0);
        /* the bit clears: off at once */
        ps.vbat_present = false;
        assert(!bq_policy_step(&ps, &za, false, false, &p).chg);
        /* back, charging again, then an OVP seen (live VBAT_OVP) → off + hold */
        ps.vbat_present = true;
        for (int k = 0; k < BQ_CELL_POLLS; k++) (void)bq_policy_step(&ps, &za, false, false, &p);
        assert(p.cell);
        ps.fault0 = 0x20;
        assert(bq_ovp(&ps));
        assert(!bq_policy_step(&ps, &za, false, true, &p).chg);
        ps.fault0 = 0;
        /* held: VBAT_PRESENT keeps reading 1 (the triangle), still off */
        for (int k = 0; k < BQ_NOCELL_HOLD_POLLS - 1; k++)
            assert(!bq_policy_step(&ps, &za, false, false, &p).chg);
        /* hold over: detection resumes (needs BQ_CELL_POLLS again) */
        for (int k = 1; k < BQ_CELL_POLLS; k++)
            assert(!bq_policy_step(&ps, &za, false, false, &p).chg);
        assert(bq_policy_step(&ps, &za, false, false, &p).chg);
        /* the latched flags count too: REG26 b5 VBAT_OVP, REG27 b6 VSYS_OVP */
        bq_status_t f = {0};
        f.flags[4] = 0x20; assert(bq_ovp(&f));
        f.flags[4] = 0; f.flags[5] = 0x40; assert(bq_ovp(&f));
        f.flags[5] = 0; f.fault1 = 0x40; assert(bq_ovp(&f));
        f.fault1 = 0; f.fault0 = 0x40; assert(!bq_ovp(&f));   /* VBUS_OVP is not ours */
        /* review major 1: an OVP with no cell decided still holds — a reboot
         * after the triangle finds only the latched flag, cell is false then */
        bq_policy_t q = {0};
        assert(!bq_policy_step(&ps, &za, false, true, &q).chg);
        assert(q.hold == BQ_NOCELL_HOLD_POLLS - 1);
        for (int k = 0; k < BQ_NOCELL_HOLD_POLLS - 1; k++)
            assert(!bq_policy_step(&ps, &za, false, false, &q).chg);
        /* bq_policy_ovp: the IRQ path's immediate reaction */
        bq_policy_t r = {.cell = true, .cell_polls = 3};
        bq_policy_ovp(&r);
        assert(!r.cell && r.cell_polls == 0 && r.hold == BQ_NOCELL_HOLD_POLLS);
    }

    /* ADC plausibility (#168), per channel (#211). Board #2 on J1: all
     * zeros + TDIE 0xF800 — nothing written: the whole bank goes. */
    {
        uint8_t z[BQ_ADC_LEN] = {0};
        z[0x41 - 0x31] = 0xF8;
        bq_adc_t za;
        bq_decode_adc(z, &za);
        bq_status_t pg = s;
        pg.pg = true;
        assert(!bq_adc_check(&pg, &za, 0) && za.bad == BQ_CH_ALL);
        z[0x41 - 0x31] = 0;
        bq_decode_adc(z, &za);
        assert(!bq_adc_check(&pg, &za, 0) && za.bad == BQ_CH_ALL);   /* PG but VSYS/VBUS 0 */
        bq_status_t nopg = pg;
        nopg.pg = false;
        bq_decode_adc(z, &za);
        assert(!bq_adc_check(&nopg, &za, 0));   /* on battery VSYS 0 is still impossible */
        bq_adc_t ok = {.vbus_mv = 12000, .vsys_mv = 3700, .vbat_mv = 2500, .tdie_c = 31.5f};
        assert(bq_adc_check(&pg, &ok, 0) && ok.bad == 0);
        ok.vbus_mv = 0;
        assert(!bq_adc_check(&pg, &ok, 0));            /* PG with VBUS 0 */
        ok.vbus_mv = 0;
        assert(bq_adc_check(&nopg, &ok, 0) && ok.bad == 0);   /* battery: VBUS 0 is real */
        ok.vbus_mv = 12000;
        ok.tdie_c = 151.0f;                            /* written, impossible: garbage */
        assert(!bq_adc_check(&pg, &ok, 0) && ok.bad == BQ_CH_ALL);
        ok.tdie_c = 31.5f;
        /* a REG2F-disabled channel is stale: dropped alone (VBAT + IBAT = 0x50) */
        assert(bq_adc_check(&pg, &ok, 0x50) && ok.bad == (BQ_CH_VBAT | BQ_CH_IBAT));
        /* VSYS disabled: no bank */
        assert(!bq_adc_check(&pg, &ok, 0x08));
        assert(BQ_ADC_CONT == 0x90 && BQ_ADC_ONESHOT == 0xD0);
        assert((BQ_ADC_CONT & BQ_ADC_EN) && !(BQ_ADC_CONT & 0x40) && (BQ_ADC_ONESHOT & 0x40));
    }

    /* #211: ex04's real bank after an ESP reboot (11-11 23:33, v0.19.19):
     * the conversion stopped before TDIE. VBUS/VSYS/IBUS are kept, TDIE is
     * null, adc_ok — not the whole bank thrown away. */
    {
        static const uint8_t r[BQ_ADC_LEN] = {0x00, 0x93, 0x00, 0x00, 0x2E, 0xCE, 0x00, 0x00, 0x00,
                                              0x00, 0x02, 0x2E, 0x0F, 0x0E, 0x01, 0xF7, 0xF8, 0x00};
        bq_adc_t a;
        bq_decode_adc(r, &a);
        bq_status_t pg = s;
        pg.pg = true;
        assert(a.vbus_mv == 11982 && a.vsys_mv == 3854 && a.ibus_ma == 147 && a.tdie_c == -1024.0f);
        assert(bq_adc_check(&pg, &a, 0));
        assert(a.bad == BQ_CH_TDIE);
        assert(bq_ch_ok(&a, BQ_CH_VBUS) && bq_ch_ok(&a, BQ_CH_VSYS) && !bq_ch_ok(&a, BQ_CH_TDIE));
        /* the cell detection still sees VBAT from it (558 mV: no cell) */
        bq_policy_t pol = {0};
        pol.cell = true;
        (void)bq_policy_step(&pg, &a, true, false, &pol);
        assert(!pol.cell);
        /* with VBAT dropped (REG2F 0x50) the cell falls back to VBAT_PRESENT */
        bq_decode_adc(r, &a);
        assert(bq_adc_check(&pg, &a, 0x50) && !bq_ch_ok(&a, BQ_CH_VBAT));
        bq_status_t pv = pg;
        pv.vbat_present = true;
        bq_policy_t p2 = {0};
        for (int i = 0; i < BQ_CELL_POLLS; i++)
            (void)bq_policy_step(&pv, &a, true, false, &p2);
        assert(p2.cell);   /* VBAT 558 mV did not decide "no cell" */
    }

    /* #211: board #3's real stalled bank (11-11, v0.19.18): VBUS 23.8 V,
     * VSYS 24.0 V, TDIE 338 °C — written garbage, nothing is believed,
     * not even VBUS (in its own range). */
    {
        static const uint8_t r[BQ_ADC_LEN] = {0x14, 0x54, 0x00, 0x00, 0x5C, 0xEE, 0x00, 0x00, 0x00,
                                              0x00, 0x14, 0x2E, 0x5D, 0xA2, 0x02, 0x53, 0x02, 0xA5};
        bq_adc_t a;
        bq_decode_adc(r, &a);
        bq_status_t pg = s;
        pg.pg = true;
        assert(a.vbus_mv == 23790 && a.vsys_mv == 23970 && a.tdie_c > 150.0f);
        assert(!bq_adc_check(&pg, &a, 0) && a.bad == BQ_CH_ALL);
        /* ex02 11-11 23:15:07 (v0.19.19): VBUS 20262, VSYS 21996, TDIE 418 */
        static const uint8_t r2[BQ_ADC_LEN] = {0x14, 0x58, 0x00, 0x00, 0x4F, 0x26, 0x00, 0x00, 0x00,
                                               0x00, 0x18, 0x27, 0x55, 0xEC, 0x02, 0xFF, 0x03, 0x45};
        bq_decode_adc(r2, &a);
        assert(a.vbus_mv == 20262 && !bq_adc_check(&pg, &a, 0) && a.bad == BQ_CH_ALL);
    }

    /* #211: a stalled continuous ADC is restarted after 3 bad banks in a
     * row, with no cap (v0.19.19's one-shot fallback never gave a good
     * cycle in the field and is gone). */
    {
        bq_adc_watch_t w = {0};
        /* 2 bad + good: no restart, the run starts over */
        assert(!bq_adc_watch(&w, false, true) && !bq_adc_watch(&w, false, true));
        assert(!bq_adc_watch(&w, true, true) && w.bad_run == 0);
        assert(!bq_adc_watch(&w, false, true) && !bq_adc_watch(&w, false, true));
        assert(bq_adc_watch(&w, false, true) && w.restarts == 1);   /* 3rd in a row */
        /* a good cycle resets the run, not the restart count */
        assert(!bq_adc_watch(&w, true, true) && w.bad_run == 0 && w.restarts == 1);
        /* one-shot bad cycles (battery only) never ask for a restart */
        for (int i = 0; i < 10; i++)
            assert(!bq_adc_watch(&w, false, false));
        assert(w.restarts == 1);
        /* ex04's case: bad forever → it keeps restarting, never gives up,
         * exactly every BQ_ADC_BAD_RUN polls (the rate limit) */
        bq_adc_watch_t z = {0};
        int last = 0, n = 0;
        for (int i = 1; i <= 300; i++) {
            if (bq_adc_watch(&z, false, true)) {
                assert(i - last == BQ_ADC_BAD_RUN);
                last = i;
                n++;
            }
        }
        assert(n == 300 / BQ_ADC_BAD_RUN && z.restarts == (uint32_t)n);
        /* the field pattern after POR (11-11): 1 good after each restart,
         * then stalls — still restarting after 20 stalls, never two
         * restarts closer than BQ_ADC_BAD_RUN polls apart */
        bq_adc_watch_t f = {0};
        int fr = 0, poll = 0, prev = -100;
        for (int stall = 0; stall < 20; stall++) {
            poll++;
            assert(!bq_adc_watch(&f, true, true));
            for (int i = 0; i < BQ_ADC_BAD_RUN; i++) {
                poll++;
                if (bq_adc_watch(&f, false, true)) {
                    assert(poll - prev >= BQ_ADC_BAD_RUN);
                    prev = poll;
                    fr++;
                }
            }
        }
        assert(fr == 20 && f.restarts == 20);
    }

    /* #225: a cycle still unfinished at the poll (one-shot ADC_EN still set
     * after 10 s, or a continuous EN dropped) is stuck: restarted after
     * BQ_ADC_BAD_RUN polls in a row, in either mode — the one-shot is no
     * longer blindly re-armed, so this is its only recovery. */
    {
        bq_adc_watch_t w = {0};
        assert(!bq_adc_watch_wait(&w) && !bq_adc_watch_wait(&w));
        assert(bq_adc_watch_wait(&w) && w.restarts == 1 && w.wait_run == 0);
        /* a finished cycle (good OR bad) ends the run */
        assert(!bq_adc_watch_wait(&w) && !bq_adc_watch_wait(&w));
        assert(!bq_adc_watch(&w, false, false) && w.wait_run == 0);
        assert(!bq_adc_watch_wait(&w) && !bq_adc_watch_wait(&w));
        assert(!bq_adc_watch(&w, true, false) && w.wait_run == 0);
        /* stuck forever: one restart every BQ_ADC_BAD_RUN polls, no cap */
        bq_adc_watch_t z = {0};
        int n = 0;
        for (int i = 1; i <= 30; i++)
            if (bq_adc_watch_wait(&z)) {
                assert(i % BQ_ADC_BAD_RUN == 0);
                n++;
            }
        assert(n == 30 / BQ_ADC_BAD_RUN);
        /* both runs share the restart count but not each other's run */
        bq_adc_watch_t m = {0};
        assert(!bq_adc_watch(&m, false, true) && !bq_adc_watch_wait(&m));
        assert(m.bad_run == 1 && m.wait_run == 1);
    }

    /* #224: REG2F defaults to TS_ADC_DIS (ADC down to VBAT 2.9 V on battery,
     * no REGN kept up for a channel nobody reads); the cmd/charger_adc
     * override still wins. REG14 gets EN_IBAT, every other bit kept. */
    {
        assert(bq_dis0_want(-1) == 0x04 && (bq_dis0_want(-1) & BQ_ADC_DIS0_TS));
        assert(bq_dis0_want(0x00) == 0x00 && bq_dis0_want(0x7E) == 0x7E);
        assert(bq_ctrl5_want(0x00) == 0x20);
        assert(bq_ctrl5_want(0x96) == 0xB6);      /* other fields untouched */
        assert(bq_ctrl5_want(0xB6) == 0xB6);      /* already on: no change → no write */
        /* a discharge reads negative and passes the range check */
        uint8_t r[BQ_ADC_LEN] = {0};
        r[0x33 - 0x31] = 0xFF, r[0x34 - 0x31] = 0x38;   /* IBAT −200 mA */
        bq_adc_t a;
        bq_decode_adc(r, &a);
        assert(a.ibat_ma == -200);
    }

    /* #225: a good bank goes stale BQ_ADC_BAD_RUN polls + 5 s after it was
     * read, so a stuck cycle or failed ADC_CTRL read can't keep it valid */
    {
        const int64_t S = 1000000;
        assert(!bq_adc_fresh(-1, 0, 0));                       /* never had one */
        assert(bq_adc_fresh(100 * S, 100 * S, 0));
        assert(bq_adc_fresh(100 * S, 135 * S, 0));             /* 3 × 10 s + 5 s */
        assert(!bq_adc_fresh(100 * S, 135 * S + 1, 0));
        assert(bq_adc_max_age_us(0) == bq_adc_max_age_us(5000));   /* never under 10 s */
        /* a longer #211 debug poll_ms stretches it: 60 s polls → 185 s */
        assert(bq_adc_fresh(0, 185 * S, 60000) && !bq_adc_fresh(0, 186 * S, 60000));
    }

    /* #171: rev4 charge-current cap and the kill switch */
    assert(bq_ichg_clamp_ma(1000) == 1000);
    assert(bq_ichg_clamp_ma(1200) == 1200);
    /* rev4.4 F1 won't trip on a 2 Ω U2 fault: hw asks for ≤ 1.2 A (64ba4cf) */
    assert(BQ_ICHG_MAX_REV4_MA <= 1200);
    assert(bq_ichg_clamp_ma(1500) == 1200);
    assert(bq_ichg_clamp_ma(2000) == BQ_ICHG_MAX_REV4_MA);
    /* review: also while board=auto probes (the driver runs only on rev4) */
    assert(bq_ichg_clamp_ma(3000) == 1200);
    assert(bq_ichg_reg(bq_ichg_clamp_ma(3000)) == 120);
    /* review: charging held off by default after any config reset */
    assert(BQ_CHG_ALLOW_DEFAULT == false);
    {
        bq_wants_t w = {.chg = true, .mppt = true, .vindpm = 39};
        bq_wants_t o = bq_allow(w, false);
        assert(!o.chg && o.mppt && o.vindpm == 39);   /* only charging is held off */
        o = bq_allow(w, true);
        assert(o.chg && o.mppt);
        /* with a cell decided, OFF still wins on every poll */
        bq_status_t ps = {0};
        ps.vbat_present = true;
        bq_policy_t pp = {0};
        bq_adc_t za = {0};
        for (int k = 0; k < 5; k++)
            assert(!bq_allow(bq_policy_step(&ps, &za, false, false, &pp), false).chg);
        assert(pp.cell);   /* detection itself still ran */
    }

    /* ICHG: 10 mA/bit, clamped to 50..5000 mA. */
    assert(bq_ichg_reg(1000) == 100 && bq_ichg_reg(10) == 5 && bq_ichg_reg(9000) == 500);
    /* MPPT register: VOC_PCT=4 (81.25 %), 300 ms, 2 min, enabled. */
    assert(BQ_MPPT_CFG == 0x8B);

    /* 14.7456 MHz / (16 × baud) is exact for the standard rates. */
    assert(sc16is740_divisor(SC16IS740_XTAL, 115200) == 8);
    assert(sc16is740_divisor(SC16IS740_XTAL, 9600) == 96);
    assert(sc16is740_divisor(SC16IS740_XTAL, 921600) == 1);
    assert(sc16is740_divisor(SC16IS740_XTAL, 0) == 0);
    assert(sc16is740_divisor(SC16IS740_XTAL, 10) == 0);   /* > 16 bit */

    printf("test_bq25798: OK\n");
    return 0;
}
