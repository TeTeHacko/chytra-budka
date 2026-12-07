# Garden board — plan (drawing started 2026-10-30)

A balcony variant of the rev4 board: four soil probe ports, three pumps, no
battery. Planned 2026-10-30. Drawing starts now. **Order only after rev4
bring-up** has proved the shared blocks (XIAO, I²C, TCA9534, SHT40, Tokmas
pressure), so any fix found there lands here first.

## Decisions (2026-10-30)

| Question | Answer |
| --- | --- |
| Power | **12 V in, buck to 5 V on the board**; one cable to the balcony |
| Grove analog ports | **4** (3 plants + 1 spare) |
| On-board sensors | **pressure and SHT40** both stay |
| Pumps | 3× 12 V peristaltic (see below) |
| When | draw now, order after rev4 bring-up |

## Low-cost revision (2026-10-30)

Both variants now share one layout and one low-cost BOM.

**Layout:**

- 100 × 38 mm for both variants.
- Every part except the XIAO sits in the same place in tht and smd. Checked by
  comparing all 120 footprint positions: only U2 differs.
- The XIAO's PCB end is **flush with the left board edge**. Only its USB-C
  (≈ 1.5 mm) sticks out through the box wall, plus the Sense's microSD card,
  which sits above the USB at the same end.
- OLED socket in the strip above the module, AUX header below it, 5 V diode
  beside it. The back under the module stays empty in both variants.

**BOM.** JLC charges ≈ €2.75 per extended part type and order. Extended types
went from 13 to 6: Grove, inductor, TPS54202, TCA9534, SHT40, Tokmas, plus the
XIAO in smd.

| Was | Now | Why it is fine |
| --- | --- | --- |
| SMAJ24A input TVS | — | fed by a mains adapter; TPS54202 takes 28 V |
| Qwiic socket | — | the outdoor SHT41 uses the Grove I²C port (Grove ↔ Qwiic cable) |
| 200 mA polyfuse per Grove port | 47 Ω 0603 (basic) | a short draws ≤ 70 mA at 3V3 for the ~50 ms the port is on; a probe's few mA drop < 0.25 V |
| 1.1 A polyfuse per pump | — | a short is limited by the adapter (≤ 2 A), which the AO3400A carries (≈ 0.1 W); firmware run-time limit |
| SRV05-4 C2836319 | SRV05-4 C7420376 (preferred, no fee) | same part |
| 75 pF feed-forward | 68 pF C14441 (preferred) | within the datasheet's tolerance |
| 13k3 feedback | 13k 0603 C22797 (basic) | 5.18 V instead of 5.08 V |

**Kept on purpose:** TPS54202. A basic TPS5430 costs $0.63 instead of
$0.17, needs an external diode and is bigger: it saves only ≈ €0.6 per order.

## Dropped from rev4

BQ25798 + boost + inductors + cell + NTC + pogo pin, SC16IS740 + radio socket,
EXT header, buzzer, IR LEDs, PIR, reed.

## Kept

- XIAO ESP32-S3, **with or without Sense**. Same board; whoever wants the camera
  fits the Sense. The case gets two lid variants.
- Button, OLED socket (debug only; firmware skips a missing OLED).
- SHT40 (0x46) + Tokmas pressure (0x76), same as rev4. Keep the SHT40 away
  from the buck.
- TCA9534 (0x20) for the outputs.
- **Grove I²C port** (unswitched 3V3) for the outdoor SHT41 through a
  Grove ↔ Qwiic cable. No Qwiic socket of its own (low-cost revision).

## Power

- **Input 7–15 V on a screw terminal** (12 V supply on the balcony).
  - No input TVS (fed by a mains adapter; the TPS54202 takes 28 V). Keep it
    ≤ 15 V: hot-plugging into ceramic input caps can ring to ~2 × VIN.
  - SS34 series diode for reverse polarity. That is 0.45 V at 1 A, so
    firmware runs **one pump at a time**.
  - The EXT PWR LED (on the buck's +5V) shows the adapter is in.
- **Buck TPS54202 (4.5–28 V, 2 A)** → +5V. Loads: the XIAO + camera, Grove
  ports in 5 V mode, and the pumps when VPUMP = 5 V.
- The XIAO is fed from +5V through a Schottky diode on its 5V pin (the D4 role
  on rev4). USB-C in the XIAO is for the desk and flashing; the diode stops USB
  from back-feeding +5V.
- Everything except the pumps and 5 V-mode Grove ports runs from the XIAO's 3V3.

## Grove ports A/B/C/D (analog, user's resistive forks)

Per port:

- **Switched supply.** AO3401A high side, driven by an AO3400A. Gate pull-up to
  the port's selected supply, so the port is off at power-on.
  - A P-FET driven straight from 3.3 V logic would not switch off at 5 V,
    hence the pair.
  - Firmware powers the port only for a reading (~20–50 ms every ~10 min).
    That is ~0.01 % duty and keeps the forks from electrolysing.
- **3V3/5V selection** on a 2×3 THT header with two jumpers, always on the same
  side (silk "3V3 | 5V"):
  - Row 1: 3V3 – port VCC – 5V.
  - Row 2: direct – ADC – divider.
  - 5 V mode routes SIG through a 10k/13k divider (5.18 V → 2.93 V, max 3.0 V).
  - 3 V mode goes direct through 1k. A permanent divider would pull a digital
    Grove high below the 3.3 V threshold.
  - Default: 3V3. The forks were bench-tested at 3V3.
- Signal: 1k + 1 nF RC (τ = 1 µs), ESD diode (the cable leaves the box).
- **What a port takes:** one signal (yellow) + switched VCC + GND; white
  (pad 3) is not connected — no XIAO pins left. Fine: analog sensors (forks,
  capacitive probes, light), slow digital inputs (button, float, reed, PIR) and
  — since the cap is 1 nF, not 100 nF — single-wire timing sensors like the
  Grove ultrasonic ranger or a DHT on the direct 3V3 path. Not: two-signal
  modules, I²C/UART modules (use the Grove I2C port), outputs (relay, LED).
- Supply limiter: 47 Ω 0603 in series. A shorted cable outside draws
  ≤ 70 mA (3V3) / ≈ 110 mA (5V) for the ~50 ms the port is on, so it doesn't
  brown out the XIAO; a probe's few mA drop < 0.25 V.
- Pin order (CAX numbering, opposite to Seeed's): pad 4 = yellow SIG,
  3 = white (not connected), 2 = red VCC, 1 = black GND.

## Pumps: three outputs

**Decision: three 12 V peristaltic pumps in one bucket** (see Open for the
market check). One pump plus valves loses on every count:

- Small solenoid valves mostly need line pressure.
- Valves draw current for as long as they are open.
- Three small pumps are cheaper than one pump and three valves.

Per output:

- AO3400A low side, flyback diode (B5819W), 2-pin terminal; FET and diode
  sit right above their own terminal.
- 100k gate pull-down, so the pump stays off at boot, without firmware and
  while the TCA9534 is still in its power-on input state.
- A red "pump on" LED by the terminal (night mode: see Firmware).
- No polyfuse (low-cost revision): a shorted pump cable is limited by the
  adapter (≤ 2 A), which the AO3400A carries; firmware's run-time cap ends it.

Pump supply VPUMP is chosen with a jumper:

- **VIN** (12 V pumps, default), or
- the board's 5 V (5 V pumps).

Firmware safety (checked on the first board with a dummy load: [../BRINGUP.md](../BRINGUP.md#garden-when-ordered-58-the-88-pump-checks)):

- All pump outputs off first thing at boot.
- A hard maximum run time per start.
- Lock watering out when the moisture doesn't rise after watering (empty
  bucket, a hose fell out).
- Never run a pump while the level input reports empty.

Plumbing note: **put the bucket below the pots**, or drill a small hole in each
hose above the water line. Otherwise the hose keeps siphoning after the pump
stops.

## Water level input

- 2-pin terminal, works with **either** two stainless wires in the bucket
  **or** a float switch.
- Excitation is pulsed from a TCA pin through 10k. The sense input is on D4
  (ADC), with a 100k pull-down.
- Measured only around a watering decision, for the same anti-corrosion reason
  as the forks.

## Pins

| Pin | Use |
| --- | --- |
| D0 / D1 / D2 / D5 | Grove A / B / C / D signal (ADC1) |
| D3 | button (RTC pad, wake) |
| D4 | water level sense (ADC) |
| D6 / D7 | I²C bus0: Grove I²C, OLED, TCA9534, sensors (= UART0 pins: console off) |
| D8–D10 | AUX header (silk "AUX (no SD card)" on tht). Free on a plain XIAO S3; on the Sense they are the microSD's SCK/MISO/MOSI (free without a card, or cut J3). Camera pins exist only on the Sense B2B connector and cannot be brought out. |
| D9 | also the TCA9534 ~INT, only if JP4 is bridged (open by default) |
| D10 | also the night-mode LED gate (100k pull-up: LEDs on; low: dark) |
| TCA P0–P3 | Grove A/B/C/D power enable |
| TCA P4–P6 | pumps 1–3 |
| TCA P7 | water level excitation |

## Firmware

- `soil.c` → four channels, each with its own dry/wet calibration.
- Measurement cycle: power on → settle → read → power off.
- New pump module with the safety rules above.
- New water-level reading.
- Pin preset "garden".
- **First I²C action at boot: TCA9534 output register 0x01 = 0x00, then the
  config register 0x03.** The TCA9534 has no reset pin and its 3V3 survives an
  ESP panic, watchdog or OTA reboot, so a pump that was on stays on until the
  firmware rewrites the latch (review 2026-10-30). The 100k gate pull-downs
  only cover a real power-up.
- Keep the console off UART0: I²C uses D6/D7 = GPIO43/44, the UART0 pins.
- **Night mode = D10 low.** D10 gates the common cathode of all LEDs (3 "pump
  on" + EXT PWR) through an AO3400A with a 100k pull-up, so they are lit by
  default and firmware darkens the board by driving D10 low. D10 is still on
  the AUX header; on the Sense it is the microSD MOSI, so the LEDs flicker
  during card writes (only while a pump runs).

## Indicators and front labels (2026-10-30, user request)

- **Pump LEDs:** one red LED (C2286) + 1k per pump, beside its flyback diode
  right above its terminal, driven straight from the expander pin (≈ 1.4 mA).
  Lit while that pump runs.
- **EXT PWR LED** (D3, the one by the pump-supply jumper, no silk label — no
  room by it in both variants): the old power LED, moved next to the VIN
  terminal. It hangs on the buck's +5V, which USB cannot reach (D_XIAO5V blocks
  it), so it shows "12 V adapter present", and stays dark when the board runs
  from USB alone.
- No new part types: the LEDs, 1k, 100k and AO3400A are already in the BOM.
- Known blemish: the input diode D_VIN (SS34, SMA) found no room by the VIN
  terminal — the corner holds the buck, the pump jumper and the LED — so the
  12 V path makes a detour to it on 1 mm tracks. Electrically harmless.
- They are on the parts side (back) — JLC's economic PCBA is single-sided.
- **Pump supply jumper** sits right above the VIN terminal, labelled
  "5V PUMP VIN" on the front (the jumper joins PUMP to one side).
- **3V3 / 5V** labels above every Grove selector, same spot on all four.
- **AUX** pins named on the front (3V3 D8 D9 D10 GND); on tht "AUX (no SD card)".
- **Silkscreen rules** (2026-10-31): connector and jumper refs hidden (their
  name label carries them); jumper labels on the back right by the jumper,
  rotated if needed (JP1 I2C PULL-UP, JP2/3 PRESS = the pressure sensor's I²C
  link, JP4 INT-D9); pin-name rows (OLED, AUX, 3V3/5V) placed exactly, never
  nudged; "VIN 7-15V" under the VIN terminal by the edge; the board name
  bottom right. `generate_pcb.py --silk-only` redoes the silkscreen on the
  routed board without re-placing or re-routing.
- **JP4 "INT-D9"** (open solder jumper): the TCA9534 ~INT to D9 on AUX. Every
  expander pin is an output here, so ~INT never fires and stays unconnected by
  default; bridge JP4 only if a pin becomes an input (e.g. a digital float
  switch on P7). Open-drain: firmware enables D9's internal pull-up.
- **Logo** = the OLED boot logo's artwork (house + bird + "CHYTRÁ BUDKA",
  traced from `images/logo_bw.jpg` → `images/chytra-budka-house-mono.svg` →
  `../logo_footprint.py`, 14 mm wide: the smallest with every line ≥ 0.15 mm),
  on the free side of the XIAO: tht on the back between its header
  rows, smd on the front where the module would be. That and U2 are the only
  differences between the two layouts.
- The camera and timelapse work unchanged. The OLED light bar
  (exposure × gain) doubles as a rough "how much light the plants got".

## Using the board: free pins, spare power, Sense SD

**AUX header (3V3 D8 D9 D10 GND).**
- **Plain XIAO S3 (smd):** D8–D10 are free GPIOs.
- **XIAO Sense:** D8/D9/D10 = the expansion board's microSD SCK/MISO/MOSI (CS
  is GPIO21, not on a pad). The camera does **not** use them. So:
  - Sense with camera, **no card** and SD switched off in firmware → AUX is
    free. With no card the slot is just an unloaded stub.
  - To take the slot off the pins for good, **cut J3** on the Sense board
    (Seeed: "turn on/off the microSD card function by connecting/cutting the
    pads of J3"; default bridged = SD on).
  - Sense with a card in use → AUX D8–D10 are taken.
  - Unverified: whether the Sense board has pull-ups on those lines. Harmless
    here (D10 has its own pull-up for night mode, D9 wants one for ~INT); for
    anything sensitive, measure D8/D9/D10 to 3V3 on an unpowered XIAO.
- **D10** gates the LEDs (night mode, see Firmware); **D9** is where JP4 puts
  the expander's ~INT if bridged. D8 is the truly free one.

**Spare 5 V / 3V3 for add-ons ("MacGyver").**
- **Pumps on VIN** (jumper on "PUMP–VIN"): the jumper's **5V pin** is free
  +5V from the buck. There is no GND pin next to it; take GND from AUX or a
  terminal "−". Budget: the TPS54202 gives 2 A, the XIAO and the rest use
  ≈ 0.3–0.6 A (camera streaming included).
- **Test points** TP1 VIN, TP2 +5V, TP3 +3V3, TP4 GND (1 mm pads on the back)
  take a soldered wire.
- **Grove ports A–D in 5V mode** give 5 V, but switched by firmware and
  through 47 Ω — fine for a sensor, not for powering things.
- **Grove I2C port**: 3V3, unswitched. **AUX**: 3V3 + GND.
- The XIAO's 3V3 regulator is quoted at 700 mA; forum users see it sag and get
  warm under load, so keep big 3V3 loads off it.

**Seeed wiki and other carriers: gotchas checked against this board.**

| Gotcha | Here |
| --- | --- |
| External 5 V into the XIAO 5V pin needs a Schottky (Seeed: "anode on the external source"), so USB and the board don't fight | D_XIAO5V SS34 (3 A), USB wins when both are present |
| The XIAO S3 underside has bare pads (8 test/JTAG, VBAT ±, a large one) | smd: no vias and **no B.Cu pour** under them (keepouts); tht sits 2.5 mm up on headers |
| Sense microSD shares D8–D10 | AUX labelled "no SD card"; J3 note above |
| GPIO43/44 (D6/D7) are UART0 | I²C there; console off UART0 |
| Sense + camera runs hot (forum: 55–62 °C streaming; spec −40…65 °C) | in a closed balcony box: vent the lid, keep the camera duty low |
| Deep-sleep current: attached modules dominate (forum: 9 µA bare vs mA with breakouts) | switched Grove ports, LEDs off in night mode; the always-on items are the TCA9534, sensors and the buck's quiescent current |
| The XIAO S3 has no battery-voltage GPIO | not used (mains powered) |

Sources: [Seeed wiki: XIAO ESP32S3 Sense microSD / J3](https://wiki.seeedstudio.com/xiao_esp32s3_sense_filesystem/),
[Seeed wiki: pin multiplexing](https://wiki.seeedstudio.com/xiao_esp32s3_pin_multiplexing/),
[Seeed blog: Schottky against backfeeding](https://www.seeedstudio.com/blog/2025/11/24/designing-a-xiao-expansion-board-using-a-schottky-diode-to-prevent-power-backfeeding/),
[Core Electronics forum: diodes for powering the XIAO S3](https://forum.core-electronics.com.au/t/diodes-for-powering-esp32s3-xiao/21715),
[openelab wiki: 3V3 700 mA](https://wiki.openelab.io/seeed-studio/xiao-esp32s3),
[Seeed forum: XIAO S3 regulator](https://forum.seeedstudio.com/t/xiao-s3-low-performance-voltage-regulator/280201),
[Seeed forum: Sense camera overheating](https://forum.seeedstudio.com/t/my-xiao-esp32s3-with-camera-attached-is-overheating/276523),
[Seeed forum: deep sleep current](https://forum.seeedstudio.com/t/xiao-esp32-c3-and-esp32-s3-deep-sleep-current-high/284207).

## Similar projects on GitHub (checked 2026-10-31)

No public XIAO-S3 carrier with pumps turned up. The closest:
- **marianobilli/plant-watering-system**: ESP32-S3, 6 × 12 V peristaltic
  pumps + capacitive probes, KiCad 10. Not yet built (its own note).
- **Arjunren/SmartPlantWateringSystem**, **Chiara2804/Plant-Watering-System**,
  **nohren/Sprinkletron**, **Joghurt/Plantcare**: hobby builds with
  troubleshooting notes.
- **XIAO-S3 carriers**: Seeed's OPL KiCad library (our SMD land pattern comes
  from it), laurigates/mcu-tinkering-lab, brockventures/gotchi (a Sense
  soldered flat at JLC, spec only).

| Their lesson | This board |
| --- | --- |
| Resistive probes corrode within weeks; power them only for the reading | Ports are switched per reading (≈ 50 ms). Still DC, so the forks will wear: capacitive probes fit the same port (3V3 or 5V) when they do. Alternating polarity would need a second pin per port, which we don't have. |
| **A disconnected or shorted probe must stop its plant, not water it** | **Firmware rule (new):** an unplugged port reads 0 V through the 1M pull-down, and a dry fork also reads near 0 V. So "0 V" must never mean "dry → water". Require a plausible band, and keep the existing "no moisture rise after a dose → lock out". |
| Plants start disabled until calibrated | Firmware: a port's auto-watering stays off until its dry/wet calibration exists. |
| One pump at a time, hard run cap (2 min), lock out on an empty reservoir | Same: `pump_max_on` = 1, `pump_max_s`, level input. |
| ESP resets when a pump starts on a shared supply | Pumps on **VIN** (default) keep the motor off the buck. 5V pumps share the TPS54202: use them only if they're small, or add a bulk electrolytic on VPUMP. |
| Capacitor across the pump motor against brush noise | Optional, at the pump: 100 nF ceramic across its terminals. Nothing on the board needed. |
| Hysteresis (two thresholds) against rapid cycling | Firmware: per-port on/off thresholds plus the dose gap (`pump_gap_min`). |
| Reservoir below the plants (no siphon); opaque tubing (algae); swap peristaltic tubing yearly; closed hose with ~1 mm holes beats Y-splitters | Install notes for the balcony. Peristaltic pumps don't siphon anyway. |

Sources: [marianobilli/plant-watering-system](https://github.com/marianobilli/plant-watering-system),
[Arjunren/SmartPlantWateringSystem](https://github.com/Arjunren/SmartPlantWateringSystem),
[Chiara2804/Plant-Watering-System](https://github.com/Chiara2804/Plant-Watering-System),
[nohren/Sprinkletron](https://github.com/nohren/Sprinkletron),
[Joghurt/Plantcare](https://github.com/Joghurt/Plantcare),
[Seeed OPL KiCad library](https://github.com/Seeed-Studio/OPL_Kicad_Library/tree/master/Seeed%20Studio%20XIAO%20Series%20Library),
[laurigates/mcu-tinkering-lab #767](https://github.com/laurigates/mcu-tinkering-lab/issues/767),
[brockventures/gotchi #57](https://github.com/brockventures/gotchi/issues/57).

## Status (2026-10-31)

- **Designed, reviewed (three reviewers, fixes applied) and routed. Not
  ordered: order after rev4 bring-up (#57) confirms the shared blocks.**
- Schematic: `generate_sch.py` → `chytra-budka-garden(.smd).kicad_sch`,
  136 symbols. ERC clean apart from the Tokmas SDO-on-GND warning (as rev4).
  rev4's libraries through `../rev4`; garden-only footprints in `garden.pretty`.
- Board: a 100 × 38 mm strip, 4 layers, every SMD part on the back.
  - Both variants share the placement; only U2 (the XIAO) and the logo's side
    differ (checked by diffing all footprint positions).
  - Layout, front view: XIAO at the left end, PCB flush with the edge (only
    USB-C and the Sense's microSD stick out); OLED socket above it, AUX header
    below; Grove I2C/A/B/C/D along the top with the 3V3|5V headers under A–D;
    terminals VIN/P1/P2/P3/LEVEL along the bottom, each pump's FET, diode and
    LED right above its terminal; pump-supply jumper and EXT PWR LED above
    VIN; buck next to VIN; SHT40 and pressure at the far right.
  - Routing: `generate_pcb.py` places, `route.py` runs Freerouting + GND
    pours, stitching and dangling-via cleanup, `best_of.py N` keeps the best
    of N. The few nets Freerouting leaves get A* bridges (scratch tool), then
    DRC; dangling stubs are removed one at a time with a DRC check.
  - **DRC: 0 errors, 0 unconnected on both variants.**
  - Silkscreen: `generate_pcb.py --silk-only` redoes it on the routed board.
  - 3D: Seeed's XIAO STEPs via `../rev4/xiao_model.py` (FreeCAD; not in git).
- Fab outputs (`fab.py` → `fab/`, `fab-smd/`): gerbers zip, BOM (tht 27
  lines / 104 parts, smd 28 / 105), CPL. Hand-soldered: terminals, headers,
  OLED socket, the XIAO in tht; solder jumpers aren't assembled.
- JLC quotes (2026-10-31, not ordered): tht €70.85, smd €119.02 for 5, no
  shipping, no VAT; all BOM lines matched. Gerber renders and placement
  previews in `jlc/` and `jlc-smd/`.
  - Rotations checked in JLC's placement preview against KiCad pad 1 / the
    silk pin-1 marks: everything matches; the TPS54202 (C191884) needed
    `ROT_CORRECTION` 270° (its EasyEDA footprint has the pin rows along X).

## Review (2026-10-30, three independent reviewers)

Electrical, footprints/BOM/assembly, layout/mechanics. No reviewer found a
board-killer in their own lane except the Grove pin order.

| Finding | Done |
| --- | --- |
| **Grove contacts numbered opposite to Seeed** (CAX vs Seeed's OPL footprint): yellow would land on GND | Net mapping flipped: pad 4 SIG/SCL, 3 SDA, 2 VCC, 1 GND (see Open: one manual check) |
| 5 V divider was 15k over 10k → 5 V read as 2.0 V | 10k over 13k: 5.18 V → 2.93 V, 3.0 V at the 5.31 V worst case |
| Buck output: 2 × 22 µF 0805 X5R keep only ≈ 22 µF at 5 V, datasheet wants 44 µF | Third 22 µF (same part, no new fee) |
| Hot-plugging 20 V into ceramic input caps can ring past the TPS54202's 28 V | Input labelled 7–15 V |
| Pump / VIN current on 0.6 mm (one 0.45 mm) In2 tracks, 0.5 oz | Power netclass 1.0 mm |
| Pump FETs at x 75–81 and flyback diodes by the XIAO, 60 mm from their terminals | Each pump's diode + FET anchored right above its terminal |
| L1 placed backwards: SW took an 8 mm In2 detour; 100 nF input cap loop closed through In1 | L1 turned 180° (SW pad at U1); 100 nF next to U1's VIN/GND pins |
| TCA9534 has no reset: a pump that is on survives an ESP reboot | Firmware rule (see Firmware) |
| BOM value strings ("10uF 35V", "22uF 10V") | Now 10uF 50V / 22uF 25V, as JLC fits them |
| Silk: BTN off the edge, AUX label over pads | Moved |
| OLED module over hole H1 | Noted under Open |

Accepted as is: the 47 Ω port limiter's short-circuit heat (fuses benignly);
inductor Isat below the buck's current limit (cycle limit + hiccup); DC level
probe (low duty); no thermal slot round the SHT40 (heat sources far and
small); B.Cu tracks under the SMD XIAO; SRV05-4 C7420376 pinout assumed
standard (check its PDF once); XIAO stock at JLC (193) — recheck on order day.

## Open

- **Before ordering:** open the SRV05-4 (C7420376) datasheet once (pinout
  assumed standard); recheck JLC stock of the XIAO (C20467913, ≈ 200) on the
  day; carry over anything rev4 bring-up finds in the shared blocks.
- Grove pin order — **resolved**: CAX numbers the HY2.0-4P-WT contacts
  opposite to Seeed, so the net mapping is pad 4 = yellow (SCL/SIG),
  3 = white (SDA), 2 = red (VCC), 1 = black (GND). Confirmed by the user
  against JLC's preview on 2026-10-31 (pad 1 with the pink dot = GND, yellow
  at the other end).
- **OLED over hole H1** (top-left): the plugged module covers it at ≈ 11 mm.
  Put the standoff on the front there, or leave the OLED (debug only) off in
  the case. Without its header spacer the module sits at 8.5 mm and touches
  the VIN terminal (9.2 mm tall).

- Pump type. Market check 2026-10-30:
  - **Preferred: 12 V peristaltic dosing pumps**, ~20–100 ml/min, a few
    hundred mA.
    - Self-priming and dry-run safe.
    - They clamp the hose when stopped, so there is **no siphoning**.
    - Volume = run time, so firmware can water in ml.
    - Price: ~400–540 Kč at Kaufland CZ, less from China.
  - **Fallback: 5 V mini submersible**, ~120 L/h, 0.3–1 A, tens of Kč.
    - Too fast to dose small pots.
    - Must not run dry.
    - Siphons.
  - **Not supported: a car washer pump.** It draws ~4 A at ~1 bar, which is
    over the AO3400A's comfortable range and would wash the soil out.
  - Design target: a few hundred mA per pump, **one pump at a time**
    (1.0 mm power tracks, SS34 input diode, adapter ≤ 2 A); VIN 7–15 V.

## Two variants from one source (`GARDEN_VARIANT`)

| | `tht` (default) | `smd` |
| --- | --- | --- |
| XIAO | ESP32-S3 **Sense** on 2.5 mm headers, front side, hand-fitted | plain ESP32-S3 (LCSC C20467913), **soldered flat by JLC** on the back with the rest |
| Camera / microSD | yes (Sense) | no |
| D8–D10 on AUX | only without a microSD card | always free |
| Board | 100 × 38 mm, same layout | 100 × 38 mm, same layout. Wider than 100 mm costs a ~€22 JLC engineering fee (quoted at 106 mm). |
| Logo (OLED boot artwork, 14 mm) | back, between the header rows | front, where the module would be |
| Files | `chytra-budka-garden.*`, `fab/`, `jlc/` | `chytra-budka-garden-smd.*`, `fab-smd/`, `jlc-smd/` |

The SMD land pattern is `garden.pretty/XIAO_ESP32S3_SMD`, built from Seeed's
OPL footprint in the XIAO_DIP14 frame.

- **Only the 14 castellations get soldered.** The module's underside pads
  (VBAT, USB D+/D−, JTAG, EN, GND, thermal) have no land.
- **Rule areas keep vias out from under the module, and pour and tracks off
  its bare underside pads** (VBAT ±, test/JTAG, the large pad): only solder
  mask would separate them from the GND plane (2026-10-31).
- **The trade:** no hand soldering at all, but the XIAO can no longer be
  swapped.

**JLC placement for the XIAO (smd).** JLC places its EasyEDA footprint
(113991114), which differs from ours in two ways. `fab.py` corrects both, and
the JLC placement preview of 2026-10-30 shows the castellations on their
lands:

- It is turned 90°: pins along Y, USB at −Y. Fixed with
  `ROT_CORRECTION` 90°.
- Its origin is 0.51 mm toward the USB end. Fixed with `ORIGIN_OFFSET`.

**smd quote, 2026-10-31 (with indicator LEDs):** €119.02 for 5, without shipping and VAT.

| Item | EUR |
| --- | ---: |
| PCB | 7.13 |
| Components, incl. 5 × XIAO at €9.04 | 80.67 |
| Extended fee (7 types) | 19.27 |
| Setup + stencil + SMT + nitrogen | 11.95 |

Per board: **€27.98 excl. VAT**, **≈ €35.36 incl. VAT**, shipping in.
(Before the low-cost swap: €139.79 → €40.61 per board.)
Compared in [../BOARDS.md](../BOARDS.md#cost-per-board).

Run either variant with `GARDEN_VARIANT=smd python3 generate_sch.py` (likewise
`generate_pcb.py`, `best_of.py`, `fab.py`). Without the variable you get `tht`.

## Cost (JLC quote 2026-10-31, with indicator LEDs, not ordered)

5 assembled boards: economic PCBA, bottom side, 4 layers, 38 × 100 mm.

| Item | EUR |
| --- | ---: |
| PCB, 5 pcs | 7.13 |
| Setup fee | 7.34 |
| Stencil | 1.38 |
| Components (27 lines) | 35.45 |
| Extended components fee (6 types) | 16.52 |
| SMT assembly | 2.22 |
| Nitrogen reflow | 0.81 |
| **Quote total (no shipping, no VAT)** | **70.85** |

**Per board (5 boards, shipping included):**

- **€18.35 excl. VAT**: the quote plus the €20.88 DHL estimate JLC shows.
- **≈ €23.18 incl. VAT**: VAT, duty and the DDP fee in the same ratio as the
  rev4 order (×1.264).

No coupon, no XIAO, no hand-solder parts. Compared with rev4 in
[../BOARDS.md](../BOARDS.md#cost-per-board).

**Cheapest lever was the extended components fee** (the first quote, €92.06,
before the low-cost swap): €35.79, more than the parts themselves — JLC charges
≈ €2.75 per extended part type, and 13 of the 30 BOM lines were extended.
The swap above brought it to €16.52 (6 types).

| Group | Parts |
| --- | --- |
| Passives | 75 pF, 13k3 |
| Protection | SMAJ24A, both polyfuses, SRV05-4 |
| Connectors | Qwiic, Grove |
| Power | 15 µH inductor, TPS54202 |
| ICs and sensors | TCA9534, SHT40, Tokmas |

The passives are the easy swaps. A basic 13k instead of 13k3 gives 5.18 V,
which is fine.

## JLC parts new on this board (checked 2026-10-30/31; all economic-OK)

| Part | LCSC | Note |
| --- | --- | --- |
| TPS54202DDCR buck | C191884 | 290k stock; ROT_CORRECTION 270° (checked in the preview) |
| SWPA5040S150MT 15 µH 2 A (datasheet Table 7-2: 15 µH for 5 V) | C44888 | 13.7k |
| 68 pF C0G feed-forward | C14441 | preferred, no fee (was 75 pF C107010) |
| 13k 1 % 0603 (FB and the 5 V Grove divider) | C22797 | basic |
| 47 Ω 0603 Grove port limiter | C23182 | basic (replaced the 200 mA polyfuse) |
| 1 nF 0402 Grove ADC filter | C1523 | basic, 2.4M |
| HY2.0-4P-WT Grove, SMD right angle | C722729 | 7.5k; land pattern from EasyEDA, body from the CAX drawing; pad 1 = GND (CAX numbering) |
| SRV05-4 ESD | C7420376 | preferred, no fee; pinout assumed standard — open its PDF once before ordering |
| TCA9534PWR | C783615 | 10.7k (as rev4) |
| SS34 | C8678 | basic, 3.4M |
| XIAO ESP32-S3 (smd only) | C20467913 | ≈ 200 in stock: recheck on order day; rotation + origin correction |

Dropped in the low-cost revision: SMAJ24A TVS (C113962), polyfuses
0603L020 (C7472523) and 1206L110/24V (C49318382), Qwiic socket.
