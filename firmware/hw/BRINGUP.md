# Bring-up: rev4.3 (and garden, once ordered)

What to do on the day the boards arrive, in order, with what each step should
measure. Bring up **one board completely** before touching the other four.

**First power-up of rev4.3 boards #2–#5: use the one-page Czech sheet
[rev4/bringup/RYCHLY_START.md](rev4/bringup/RYCHLY_START.md)**: one power
source at a time, J1 from a USB charger instead of the cell, the cell only
with an inline fuse (#57). This file is the full reference.
Stop at the first step that doesn't match and write down what you saw.

- Hardware steps are here. The firmware side (which build to flash, what the
  boot log must show, the knobs to set) is in
  [REV4_PORT.md §8](../REV4_PORT.md); this file says *when* to do it.
- Board facts: [rev4/README.md](rev4/README.md) (jumpers, connectors, power
  paths), garden: [garden/PLAN.md](garden/PLAN.md).
- The table at the end lists every pin and address the firmware relies on,
  each with where it comes from on the board. If the firmware disagrees with
  it, the board wins.
- **Names:** "XIAO D3" is always the XIAO's pin; a bare designator is
  written with its part type ("LED D3", "diode D4"). Both boards have
  parts D1…D13, so "D3" alone is ambiguous on the bench.

You need: a multimeter, a current-limited lab supply (0–20 V), a protected 1S
18650 cell, the XIAO ESP32-S3 Sense with the BAT+ pogo pin, the hand-solder
parts from [rev4/PARTS_ORDER.md](rev4/PARTS_ORDER.md). Test pads: TP1 VBUS,
TP2 SYS, TP3 VBAT, TP4 +5V, TP5 +3V3, TP6 GND, TP7 QON.

## rev4.3

### 0. Unpowered, nothing fitted

1. **Look at the assembly** against the JLC placement preview
   ([rev4/jlc/](rev4/jlc/)): pin 1 of U1 (BQ25798), U2 (TPS61023), U7
   (SC16IS740), U8 (TCA9534); the bars on diodes D1, D2, D4, D12, D13; no
   solder bridges on the BQ25798's QFN pins.
   **Read U8's top marking: it must say `PW534`** (TI's code for TCA9534PWR,
   SCPS197D package option addendum). The pin-compatible TCA9554/PCA9554
   has 100 k internal pull-ups and would put every released garden pump
   gate at ~1.6 V (100 k internal vs the 100 k gate pull-down), enough to half-open a logic-level MOSFET.
   Any other code: stop and tell hw. (BOM part C783615 = LCSC "TCA9534PWR,
   TI, TSSOP-16", checked 2026-10-31; the garden U6 is the same part.)
2. **Solder jumpers as delivered:** JP1 and JP4 **open**; JP2, JP3, JP5, JP6
   and JP7 bridged ([rev4/README.md](rev4/README.md#solder-jumpers-labelled-on-the-back-silkscreen)).
   Measure JP1: VBAT (TP3) to SYS (TP2) must **not** be a short. That
   jumper was once a copper short by mistake.
   **JP2 must be bridged:** it connects the bus0 4k7 pull-up pair, and the
   rev4/garden presets switch the ESP's internal I²C pull-ups **off**
   (F1, #86; boot log `bus0 … internal pull-ups off`). With JP2 open the bus
   has no pull-ups at all; the fallback is a classic board preset or bridging
   JP2. hw confirms the pair at bring-up (scope: SDA/SCL idle high, edges).
3. **No rail shorted to GND:** measure VBUS, SYS, VBAT, +5V and +3V3 against
   TP6. Write the values down per board. None should be near 0 Ω, and the
   five boards should agree with each other, so an outlier is suspect.
4. **R5 (PROG) = 3.0 kΩ** to GND. That sets the BQ25798 to 1S and 1.5 MHz at
   power-on (SLUSDV2C Table 7-1). A wrong value means a wrong cell count.

### 1. Charger and boost alone (no XIAO, no cell)

Without the XIAO the +3V3 rail is dead (it comes from the XIAO's regulator).
So the sensors, TCA9534, SC16IS740 and CHG LED stay off. The radio 5 V is off
too, because the MESH_EN pull-up sits on +3V3.

1. Lab supply **5.0 V, limit 100 mA** on SOLAR (J1), + to +. Record the
   current. It should be small and the same on every board; near the limit,
   stop.
2. Expect: VBUS (TP1) ≈ 4.5 V (after the SS34), **+5V (TP4) ≈ 4.95 V**
   (732k/100k divider), +3V3 (TP5) ≈ 0 V.
3. **SYS and VBAT wander, and that is normal with no cell.** With charging
   enabled and only the 2 × 10 µF on BAT, the BQ25798 charges those caps as if
   they were a battery. BAT then ramps between ~2.5 V and BATOVP and SYS
   between VSYSMIN (3.5 V) and SYSOVP, as a triangle wave (SLUSDV2C §7.3.6,
   case 2). A meter shows an unsteady value somewhere in 3.5–4.x V on SYS.
   That is not a fault.
4. Raise to **12 V, limit 300 mA**: VBUS ≈ 11.5 V, the same +5V. **Never above
   20 V** on J1 (BQ25798 VBUS max, panel Voc rule).

### 2. XIAO on (the pogo pin first)

1. Solder the **BAT+ pogo pin first** (it sits under the XIAO), then the
   XIAO's headers and the XIAO itself.
2. **Before any power: SYS (TP2) to GND (TP6) must not be a short.** The
   XIAO's GND pad is 0.89 mm from BAT+, so a misplaced pogo pin shorts SYS.
   Before seating the XIAO, also check the pogo pin's tip to SYS (TP2) ≈ 0 Ω:
   that proves it is soldered. Whether it touches the XIAO's BAT+ pad can't
   be measured once the XIAO is seated (the pad is under it). Step 5 proves
   it: the XIAO must boot from SYS with JP5 cut.
   **No pogo pin or wire fitted** (board #1 of rev4.3): skip this. The XIAO
   then runs from +5V through D4 and JP5, so JP5 stays bridged.
3. **USB into the XIAO only** (J1 off): the XIAO boots, +3V3 (TP5) ≈ 3.3 V,
   **+5V (TP4) stays ≈ 0 V** (diode D4 blocks the USB 5 V). Flash the firmware now
   (REV4_PORT §8: a field/release build, so bus0 is on XIAO D6/D7).
   - `/i2c` should show **0x20, 0x46, 0x48, 0x76** (+ 0x3C with the OLED, 0x44
     with a Qwiic SHT41). **0x6B (BQ25798) is missing on USB alone**; it is
     unpowered.
   - Auto-detect therefore logs a *partial match* and stays `auto`. Set
     `board=rev4` by hand (that is the REV4_PORT §8 step) or redo it at step 4.
   - If bus0 won't come up at all on USB alone but works at step 4, suspect
     the unpowered BQ25798 loading the bus (unverified, just the first
     suspect).
4. **J1 5 V, limit 1 A, plus USB data:** now 0x6B appears. Do the REV4_PORT §8
   boot-log checks (`BQ25798 rev … ready`, `SPL07 ready`, `SC16IS740 ready`,
   `state/charger`, `cbat`, selftest). Then watch the charger ADC for 10 min
   (`diag/charger` good/bad cycle counters), starting 2 min after power-up:
   **0 bad cycles**. Board #2's BQ25798 had 48 bad / 9 good with a bare bus0;
   board #3 on the same supply 0 bad, with a Qwiic module on J5 too (#168).
5. **Cut JP5**, unplug USB, power-cycle J1. The XIAO must still boot from SYS
   through its BAT+ pad. A dead board here = the pogo pin doesn't touch, so
   bridge JP5 again and refit it. This step is deliberately **after** the board
   has been proven on JP5: both paths at once is wasteful but harmless
   ([rev4/README.md](rev4/README.md), "XIAO power").
6. Still without a cell: light the IR (300 mA on +5V) and run the buzzer. The
   XIAO must not brown out on the wandering no-cell SYS (step 1.3). If it
   does, note it. On a cell it should be fine; on a cell-less mains box it
   would matter.

### 3. Outputs safe at reset (the rev4 side of #88)

rev4 has no pumps, but three outputs must stay off when the firmware is not
in control. Check each one through power-up, the XIAO's RESET button, a boot
with a blank XIAO, and a hibernate:

| Output | Held off by | Expect |
| ------ | ----------- | ------ |
| IR LEDs (Q2, from XIAO D2) | R16 10 k gate pull-down | dark (the red check LED D11 shows it) |
| Buzzer (Q3, from XIAO D3) | R25 10 k gate pull-down | silent |
| Radio 5 V (Q4/Q5, TCA P7) | R32 100 k pull-up = **on** when released | on at power-up, then as `pwr1_mode` says (preset `lowbat`); held through a hibernate by the expander |

- XIAO D2 is GPIO3, a strapping pin: watch for a flash of IR at reset.
- **Radio back-powering** (REV4_PORT §4, and the open bug on #57): with a
  radio XIAO plugged in, switch the radio off (`cmd/power {"ch":1,"op":"off"}`). Then measure
  J9 pin 8 (the nRF's RX, fed through R28 1 k from the bridge TX). It must be
  ≈ 0 V (break). Measure it again **after a hibernate wake with the radio
  off**. With #85 the radio rail's init hook re-asserts the break after a
  wake with the rail off; this measurement confirms it.

### 4. The cell

1. **Check the cell's plug with a meter before plugging it:** board pin 1 = +
   (the "+" at the plug's mouth). JST-PH pinouts differ between vendors. A
   reversed cell is blocked by Q1, but don't test that on purpose.
2. Strap the cell against the board next to J2. The NTC (TH1) there decides
   the charge temperature window.
3. J1 off, plug the cell: the board runs from the cell.
4. Set `bq_ichg_ma` for the cell (power-on default is 1 A) **before** turning
   J1 on. Then J1 at 12 V / 0.5 A: the CHG LED (LED D3) is lit while charging
   (STAT low), off when done, and **blinks on a fault** (SLUSDV2C, STAT pin).
5. Low-battery cut-off: J1 **off** (a charger would push current into the
   supply), lab supply on J2 at 3.8 V instead of the cell. Lower it to 3.45 V
   and the firmware hibernates (`bat_cut_mv` 3500). Raise it to 3.7 V and it
   runs again after the next wake (150 mV hysteresis).
6. Hibernate current from that supply: record it. The TCA9534's EXT inputs
   P0–P6 float when nothing is wired; floating CMOS inputs draw extra
   current, so they are the first suspect if the number is high.

### 5. Done for board #1

The other four boards: steps 0–2 (and the cell steps for any that go into a
box). Write the results into #57.

## Garden (when ordered, #58): the #88 pump checks

Do these with a **dummy load** (a 12 V bulb or a resistor) on PUMP 1–3, never
a pump in water, on the first day. The red LED next to each pump terminal
(LED D5/D7/D9) shows the expander pin. Measure the gates themselves on Q9,
Q10, Q11 (pin 1 = G) to GND: an LED stays dark well above a MOSFET's
threshold, so "dark" alone does not prove "off".

0. **U6's marking is `PW534`** (TCA9534PWR), as rev4.3 step 0.1. A TCA9554
   (100 k internal pull-ups) here is the one part swap that can switch a
   pump on by itself.
1. **Power-up without the XIAO:** the pump LEDs stay dark, gates Q9–Q11
   ≈ 0 V.
   The TCA9534 is unpowered (its 3V3 comes from the XIAO) and the 100 k gate
   pull-downs hold every pump off.
2. **Power-up with the XIAO, blank firmware:** still dark. The TCA9534
   powers up with every pin an input, glitch-free, and has **no internal
   pull-ups** (TI SCPS197D §8.1). So a released pin leaves the gate on its
   100 k pull-down: **gates Q9–Q11 ≈ 0 V** (well under 0.5 V). ~1.6 V means
   the wrong expander (step 0).
3. Pump 1 running → `cmd/reboot`: off **before** the restart (shutdown
   handler).
4. Pump 1 running → the XIAO's RESET button (no shutdown handler runs, the
   expander keeps its latch): the pump stays on until the boot path's early
   pump-off. **Time it.** That is the worst case after a crash.
5. Pump 1 running → hibernate: off before the sleep.
6. Pump 1 running → pull the XIAO's power (USB or VIN): the expander loses
   3V3, resets to inputs, and the pump goes off by hardware.
7. Each Grove port's supply (P0–P3) is off between readings and after each
   of steps 3–5.

## Hardware facts the firmware relies on

From the KiCad netlists (`kicad-cli sch export netlist`), rev4.3 = tag
`hw/rev4.3` (89 nets, identical to the rev4.4 files), garden = tht and smd
(identical netlists). XIAO pin N = D(N−1) for N = 1…11, 12 = 3V3, 13 = GND,
14 = 5V (`rev4/generate_sch.py:350`). Checked against `feat/pinmap-v2`
868eb33 on 2026-10-31; findings went to #86.

### rev4.3

| What | Board (net, parts) | Source |
| ---- | ------------------ | ------ |
| XIAO D0 GPIO1 | REED: R27 10 k pull-up, SRV05 ESD | `rev4/generate_sch.py:364` |
| XIAO D1 GPIO2 | PIR_OUT (AM312, push-pull) | `:365` |
| XIAO D2 GPIO3 | IR_PWM → Q2 gate, R16 10 k pull-down | `:366` |
| XIAO D3 GPIO4 | BUZ_PWM → Q3 gate, R25 10 k pull-down; BZ1 passive MLT-8530 → tone drive | `:367` |
| XIAO D4 GPIO5 | BUTTON: R12 10 k pull-up + C24 100 nF, to GND = pressed | `:368` |
| XIAO D5 GPIO6 | IRQ: R8 10 k pull-up; BQ25798 ~INT, SC16IS740 ~IRQ, TCA9534 ~INT via JP4 (open) — all open-drain | `:369`, `:727` |
| XIAO D6 / D7 | I2C_SDA / I2C_SCL; 4k7 pair via JP2 (bridged) | `:370-371`, `:421-423` |
| XIAO D8–D10 | not connected on the board (Sense microSD) | |
| TCA9534 | 0x20 (A2..A0 = GND); P0–P6 = EXT GP0–6 (no pull-ups); **P7 = MESH_EN**, R32 100 k pull-up → released = radio on, low = off | `:696-727`, `:669` |
| SC16IS740 | 0x48 (A1 = A0 = 3V3, NXP Table 32); 14.7456 MHz oscillator on XTAL1; RX R33 100 k pull-up; TX → R28 1 k → nRF RX | `:607-642` |
| BQ25798 | 0x6B (fixed); PROG 3k0 = 1S/1.5 MHz; ILIM_HIZ on REGN = max input limit (SLUSDV2C pin table) | U1 |
| SHT40-CD1B | 0x46 | U4 |
| Tokmas "BMP388" | 0x76 (SDO = GND, also its INT — never enable its interrupts), SPL07 registers | U5 |

### garden (tht = smd)

| What | Board (net, parts) | Source |
| ---- | ------------------ | ------ |
| XIAO D0 / D1 / D2 GPIO1/2/3 | GA / GB / GC_ADC: Grove A/B/C signal, 1 k series, 1 M pull-down, 1 nF | `garden/generate_sch.py:282-284`, `:499-503` |
| XIAO D3 GPIO4 | BUTTON: R4 10 k pull-up | `:285` |
| XIAO D4 GPIO5 | LVL_ADC: level probe return, R46 100 k pull-down, 1 k series | `:286` |
| XIAO D5 GPIO6 | GD_ADC: Grove D signal | `:287` |
| XIAO D6 / D7 | I²C, 4k7 pair via JP1 (bridged) | `:329-331` |
| XIAO D9 GPIO8 | TCA9534 ~INT only if JP4 is bridged (open by default) | `:444` |
| XIAO D10 GPIO9 | Q12 gate = the cathode switch of **all** LEDs, R44 100 k pull-up → LEDs on unless driven low | `:557-558` |
| TCA9534 | 0x20; **P0–P3 = Grove A–D supply** (EN high = on; 100 k pull-down); **P4–P6 = pump 1–3** (high = on; 100 k gate pull-down); **P7 = level excitation** (10 k to the probe) | `:428-436`, `:491-492` |
| Port ↔ ADC ↔ supply | A: GPIO1 ↔ P0 · B: GPIO2 ↔ P1 · C: GPIO3 ↔ P2 · D: GPIO6 ↔ P3 — fixed by copper | |
| SHT40-CD1B / Tokmas | 0x46 / 0x76, as rev4 | |
