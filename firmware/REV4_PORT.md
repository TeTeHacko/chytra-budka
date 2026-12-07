# Firmware port to the rev4 all-in-one board

Everything the firmware must do differently on the rev4.3 board
(`firmware/hw/rev4/`, ordered 2026-10-30). Collected from four hardware review
rounds and the JLC order check so none of it has to be rediscovered.
Board docs: [hw/rev4/README.md](hw/rev4/README.md).

Status: **implemented and on main, not yet run on
a rev4 or garden board** — the boards ship ≈ 2026-11-05. Builds (bench + field)
and the native tests pass, and the classic bench boots and behaves as before.
Every register value comes from the datasheets (BQ25798 SLUSDV2C, Tokmas
C54582187, NXP SC16IS740, TI TCA9534); nothing has touched real silicon yet, so
bring-up (§8) is where the first bugs will show.

## 0. What the firmware does now

| Piece | Where | Notes |
| ----- | ----- | ----- |
| Board type | `board` knob (`auto`/`classic`/`rev4`/`garden`/`rev4.4`), `board.c` | `auto` (default) detects the board at boot by identity registers: BQ25798 part ID + SC16IS740 scratch echo + TCA9534 reset values = rev4 — TCA9534 at 0x20 = rev4.3 (`rev4`), at 0x21 = `rev4.4` (A0 strapped high, #182); TCA9534 at 0x20 alone = garden; expanders at both addresses = set by hand. A hit stores it, writes the pin preset (§1) and reboots once. Nothing found = classic wiring, re-checked next boot. Set by hand if detection can't see bus0 (e.g. a bench/debug build, whose default bus0 is D4/D5). |
| Pin preset | `app_config.c` `PRESET_REV4` / `PRESET_REV44` / `PRESET_GARDEN` | Written when `board` changes. `rev4.4` = `rev4` + x16 = `chg_ce` and `xp1_addr` 0x21. rev4 also sets `spkr_tone=ON` (passive buzzer). `classic` leaves the pin map alone. New pin functions `irq` and `level`; `soil` may now repeat. |
| Shared IRQ (D5) | `board.c` | Falling-edge ISR → task that services BQ25798 (flags read-to-clear), SC16IS740 (IIR/LSR) and TCA9534 (input port). If the line stays low it backs off (10 s) instead of spinning. Not a deep-sleep wake source: the BQ25798 only pulses INT for 256 µs. |
| BQ25798 | `bq25798.c`, `bq25798_regs.h` | §3 below. Polled every 10 s from the sensor tick. Self-heals: if the watchdog/a reset wiped the settings, the next poll re-applies them (logged). |
| Battery on rev4 | `battery.c` | No gauge: VBAT from the BQ25798 ADC, SOC from an OCV table (±10–15 %), "external power" = BQ PG. The gauge wins where fitted. |
| Low-battery cut-off | `battery_low_cutoff()` → `profile_tick()` | Hibernate below `bat_cut_mv` (3500) while a cell is present and no input is good; 150 mV hysteresis. Beats the manual `power_profile` too. |
| Charger telemetry | registry `chg` (solar_v/i/p, published on the INA226 solar path when no INA is fitted), `cbat` (`bat_i`, `v_sys`, `chg_tdie`), `state/charger` | `state/charger` = idle/trickle/precharge/fast/taper/topoff/done, `no battery`, or `fault`. |
| Radio link | `mc_link.c` + `sc16is740.c` | On rev4 the CB1 line goes through the bridge (115200, divisor 8). The bridge RX is drained and discarded. The socket 5 V (TCA P7) is a power rail (PINMAP_V2 §6): `cmd/power {"ch":1,"op":"on|off|cycle"}`, with the break-before-off rule from §4 as the rail's hooks (`on`/`off` override the mode until it changes or a reboot; `cycle` goes back to the mode). |
| Radio power | preset `x17 = power.1`, `pwr1_mode`, `mc_pwr = 1`; `power.c` + hooks in `board.c` | `on` (awake and asleep — e.g. a MeshCore repeater; the TCA9534 holds P7 through the ESP's deep sleep), `lowbat` (preset default: on, except in the low-battery cut-off), `awake` (off in every hibernate), `off` (never powered). Live. A hibernate wake keeps P7 at its mode's level (no off-then-on). Replaces `radio_power` / `cmd/radio` (#85). |
| Inside SHT40 | registry slot `shtin` (0x46) → `temp_in`, `humidity_in` | Binds before the generic SHT slot. **Unavailable while IR is lit and 120 s after** (§7). |
| Pressure | registry slot `spl` (0x76) → `temp_spl`, `pressure_spl`; `spl07.c`, `spl07_comp.c` | Binds before the Bosch slot (the BMP388 driver would read a data register as chip ID). The OLED, the photo caption and the MeshCore line fall back to it when no Bosch BMP is present. |
| Selftest | `diag/selftest` | rev4/garden add `board`, `sht40_in`, `spl07`, `charger` — outside the checks table, so the classic `N/15` summary is unchanged. |

New knobs: `board`, `bq_ichg_ma` (1000), `bat_cut_mv` (3500); the radio rail is `pwr1_mode` (`lowbat`) + `mc_pwr` (1), PINMAP_V2 §6.5; garden: see §9.

## 1. Pin preset "rev4.3"

| XIAO | GPIO | Function | Notes |
| ---- | ---- | -------- | ----- |
| D0 | 1 | reed | 10 k pull-up on board; RTC pad → wake |
| D1 | 2 | PIR | AM312 (or SR602) digital out, active high; RTC pad → wake |
| D2 | 3 | IR PWM → AO3400A | 6 LEDs, ~300 mA total while lit |
| D3 | 4 | buzzer PWM → AO3400A | passive MLT-8530, drive a square wave (`spkr_tone=ON`) |
| D4 | 5 | button | 10 k pull-up + 100 nF; RTC pad → wake |
| D5 | 6 | **shared IRQ**, open-drain, active low, 10 k pull-up | BQ25798 ~INT + SC16IS740 IRQ (+ TCA9534 ~INT if JP4 bridged); RTC pad → wake |
| D6 / D7 | 43 / 44 | I²C bus0 SDA / SCL | non-RTC pads |
| D8–D10 | 7–9 | Sense microSD | |

- Apply it as an **explicit preset** for rev4 boards. Don't flip the compile
  default: that would silently move bus0 on the field board.
- On a D5 wake or interrupt, poll **all** sources: the BQ25798 fault/status
  registers, the SC16IS740 IIR, and the TCA9534 input port if JP4 is bridged.
  The line stays low until every source is cleared.

## 2. I²C bus0

| Addr | Device | Driver status |
| ---- | ------ | ------------- |
| 0x20 | TCA9534 GPIO expander | new |
| 0x3C | SSD1306 OLED (socket) | exists |
| 0x44 | outdoor SHT41 (Qwiic) | exists |
| 0x46 | SHT40-CD1B (inside) | needs a **configurable SHT4x address** |
| 0x48 | SC16IS740 I²C→UART | new |
| 0x6B | BQ25798 charger | new |
| 0x76 | Tokmas "BMP388" pressure | **new driver** (see §6) |
| 0x77 | free — a plug-in Bosch BMP388 on Qwiic still works with `bmp388.c` | |

- There is one 4k7 pull-up pair on the board (JP2). Don't enable the internal
  pull-ups as well; stacked pull-ups bit the bench before. Done: `i2c_bus.c`
  turns bus0's internal pull-ups off when `board` is rev4 or garden (F1, #86).
- If a board's bus hangs, the first suspect is the pressure sensor: cut JP6 and
  JP7, which drop it off the bus.

## 3. Power: BQ25798 + XIAO on SYS

- The XIAO is fed from **SYS into its own BAT+ pad** (pogo pin or wire).
  JP5 is cut once that works.
- **Hibernate at VBAT < 3.5 V.** The XIAO's input PMOS (~0.5 Ω) drops ~0.25 V
  at Wi-Fi peaks. The cell has no hardware cut-off apart from its own
  protection.
- BQ25798 gotchas (datasheet SLUSDV2C):
  - **ADC:** continuous while an input is present (≈ 540 µA, nothing on J1),
    one-shot on battery (17 µA). A cycle that cannot be real (PG with VSYS or
    VBUS ≈ 0, TDIE outside −40…150 °C) is dropped. On board #2 the ADC never
    converts, one-shot or continuous, with ADC_EN reading back 1 (#168);
    `diag/charger` carries the raw REG2E–30 and REG31–42 bytes, and
    `cmd/charger_regs` → `diag/charger_regs` dumps the whole map.
  - **Cell detection without the ADC:** VBAT_PRESENT_STAT (VBAT > VBAT_UVLOZ,
    2.5–2.7 V without the ship FET) on 3 polls. The no-cell BAT sits at
    ~2.5 V, right at that threshold, so a VBAT/VSYS OVP while charging (the
    no-cell triangle) drops the cell and holds detection off for 10 min.
  - **Watchdog:** an expiry resets the registers. MPPT turns off and VINDPM
    falls back to VBUS−1.4 V, which kills solar harvest. Disable the watchdog,
    or re-assert EN_MPPT on every kick **and** on every boot.
  - **No cell = no charging, no MPPT** (#57, board #2; power review). With
    EN_CHG=0 and no cell the BQ holds BAT at ~2.5 V and SYS steady at VSYSMIN
    (§7.3.6 case 1); with charging on, BAT/SYS run a triangle up to
    BATOVP/SYSOVP with the converter off in between (case 2). During each
    MPPT VOC sample the converter stops and SYS runs from the battery
    (§7.3.6.3). So the driver starts with charging and MPPT off and decides
    per 10 s poll: **charging** once VBAT ≥ 3.0 V on 3 polls in a row (off at
    the first VBAT < 2.8 V); **MPPT** only with that cell above VSYSMIN
    (VSYS_STAT 0) **and** VBUS ≥ 6 V (a panel); a 5 V USB-like input gets
    **VINDPM 3.9 V** (the plug-in default VBUS−0.7 V leaves no room for the
    SS34). **IINDPM** is written explicitly (3000 mA), as BC1.2 on floating
    D+/D− may pick SDP 500 mA; VBUS_STAT is logged with the charger state.
  - **ICHG:** defaults to 1 A. Set it per cell.
  - **TS/NTC:** the thermistor sits on the board next to J2. It reads the cell
    only if the cell is strapped to the board there.
  - **QON test pad:** pulling it low exits ship mode.
- With USB plugged into the XIAO and JP5 cut, the XIAO's own SGM40567 charger
  tops up SYS and the cell (≤ 4.2 V). That is harmless.
- **No battery fitted** (bench, or a box on mains): the board runs from a 5 V
  supply on the SOLAR terminal through the BQ25798 power path. VBAT then
  means nothing, so the **3.5 V hibernate must not fire**. Gate it on the
  BQ25798 status (battery present / VBUS good) and not on the VBAT reading
  alone. The same goes for the SOC power ladder: with a good input (PG) it
  stays Active, whatever the phantom SOC from the BAT caps says (#57).
  A J1 supply without a cell is for light loads only on rev4.3: a weak 5 V
  (PC port, ~4.1 V after the SS34) sags under ICHG into the BAT caps. USB into the XIAO alone powers only the XIAO and the 3V3 parts (see
  [hw/rev4/README.md](hw/rev4/README.md)); the 5 V rail, IR, buzzer and radio
  stay off and the BQ25798 is unpowered.

## 4. Radio link: SC16IS740 (0x48) instead of XIAO UART pins

- mc_link moves from XIAO pins to the bridge. The bridge clock is a
  **14.7456 MHz oscillator** on XTAL1; compute the baud divisor from that.
- The bridge IRQ is open-drain on the shared D5 line.
- **Before switching the radio off** (MESH_EN low): set **LCR[6] (break)** so
  TX idles low. Otherwise TX high back-powers the unpowered nRF through R28
  (1 k, ~2–3 mA) and the power-cycle doesn't happen. Clear the break after
  power-on.
- Keep **IER = 0** while the radio is off or absent. RX now has a 100 k pull-up
  (R33, review 4), but don't arm interrupts on a dead line.
- The EXT header's TX/RX share this UART (each behind its own 1 k), for GPS or
  debug when no radio is plugged in. **Never both at once.**
- nRF side (MeshCore env for rev4): `BUDKA_LINK_RX_PIN=7`, `TX_PIN=6`, and
  move its Wire off D6/D7.

## 5. TCA9534 (0x20)

| Pin | Use |
| --- | --- |
| P0–P6 | EXT GP0–GP6 (3.3 V logic) |
| P7 | **MESH_EN**: low = radio 5 V off; 100 k pull-up = on while the pin is an input (power-on default) |

- Radio power-cycle: P7 output low, wait, then back high or to input.
  Do the SC16IS740 break first (§4).
- **JP4** (open by default) puts ~INT on the shared IRQ. Bridge it only when
  EXT inputs are actually wired; floating inputs keep firing.
- **Unmapped EXT GP pins are driven LOW** (#226, PINMAP_V2 §3.5 rule 7): the
  TCA has no pull-ups, so the firmware parks every pin without a function as
  an output LOW. Before wiring a device that **drives** an EXT GP line, map
  that pin as an input (`pin_x1N = reed.N` / `level.N`, reboot); otherwise
  the TCA output fights it. An output device (LED, relay driver) is fine
  either way. rev4.4: the expander is at 0x21, and P6 is `chg_ce`, not EXT.

## 6. Pressure sensor: Tokmas "BMP388" (LCSC C54582187)

It has the Bosch BMP388 **pinout** but **not** its registers. The register map
is **Goertek SPL07-003 style** (DPS310 family). `bmp388.c` probes the Bosch
chip-id and will not find it.

- **Address:** 0x76 (SDO tied to GND). CSB is tied high (I²C).
- **ID:** reg **0x0D = 0x11** (REV_ID 1, PROD_ID 1).
- **Data:** PSR_B2..B0 at 0x00–0x02 and TMP_B2..B0 at 0x03–0x05, both 24-bit
  two's complement.
- **Config:**
  - PRS_CFG 0x06 = PM_RATE[7:4] | PM_PRC[3:0]
  - TMP_CFG 0x07 = TMP_RATE[7:4] | TM_PRC[3:0], plus TMP_EXT
  - MEAS_CFG 0x08: COEF_RDY, SENSOR_RDY, TMP_RDY, PRS_RDY; MEAS_CTRL[2:0]
  - CFG_REG 0x09: INT_HL, INT_SEL, T_SHIFT, P_SHIFT, FIFO_EN, SPI_MODE.
    **Set T_/P_SHIFT when oversampling > 8×.**
  - RESET 0x0C: SOFT_RST = 0x9, plus FIFO_FLUSH
- **Coefficients 0x10–0x24:**

  | Coefficient | Width | Bytes |
  | ----------- | ----- | ----- |
  | c0 | 12 bit | 0x10–0x11 |
  | c1 | 12 bit | 0x11–0x12 |
  | c00 | 20 bit | 0x13–0x15 |
  | c10 | 20 bit | 0x15–0x17 |
  | c01, c11, c20, c21, c30 | 16 bit each | 0x18–0x21 |
  | c31 | 12 bit | 0x22–0x23 |
  | c40 | 12 bit | 0x23–0x24 |

  All are two's complement. Wait for COEF_RDY before reading them.
- **Scale factor kP/kT** by oversampling:

  | Oversampling | kP / kT |
  | ------------ | ------- |
  | 1× | 524288 |
  | 2× | 1572864 |
  | 4× | 3670016 |
  | 8× | 7864320 |
  | 16× | 253952 |
  | 32× | 516096 |
  | 64× | 1040384 |
  | 128× | 2088960 |

- **Compensation:**
  - `Praw_sc = Praw/kP`, `Traw_sc = Traw/kT`
  - `P = c00 + Praw_sc·(c10 + Praw_sc·(c20 + Praw_sc·(c30 + Praw_sc·c40))) + Traw_sc·(c01 + Praw_sc·(c11 + Praw_sc·(c21 + Praw_sc·c31)))` [Pa]
  - `T = c0·0.5 + c1·Traw_sc` [°C]
- **Never enable INT_FIFO / INT_TMP / INT_PRS.** SDO doubles as the INT
  output, and it is tied to GND. The reset value 0x00 is safe.
- Datasheet: <https://datasheet.lcsc.com/datasheet/pdf/e156d137bd51fe206f617940366f250a.pdf>
- If the clone misbehaves, the existing `bmp388.c` handles a Bosch BMP388
  module on Qwiic at 0x77.

## 7. Sensors and housekeeping

- **SHT40 at 0x46** (the inside one).
- IR resistor R21 sits 5.3 mm from the SHT40 and warms it while the IR LEDs are
  lit. **Skip or tag humidity/temperature readings taken during or right after
  IR.**
- The red check LED next to the IR LEDs (JP3) lights with them. Cut JP3 to keep
  it dark.

## 8. Bring-up order (rev4.3, one board, one afternoon)

One sequence, hardware and firmware interleaved. The hardware steps
(measurements, jumpers, the cell) are [hw/BRINGUP.md](hw/BRINGUP.md); each
step below says which of them come first. Stop at the first step that doesn't
match, write what you saw into #57 and fix it before going on.

- **Boot log:** USB into the XIAO, `idf.py -p /dev/esp32-<mac> monitor` (opening
  the port resets the chip, so you see the boot from the start).
- **Readback script:** `tools/rev4_bringup.sh cb-<id> [--host <ip>]` reads back
  steps 4–9 from the live board (selftest, `/i2c`, `state/pins`,
  `state/power`, `state/charger`). It refuses the fleet's ids.
- **MQTT:** `tools/mqtt.sh` from the main checkout; `<id>` = `cb-` + the last
  6 hex digits of the WiFi MAC.
- **Inputs without a meter:** `cmd/inputs` (any payload) → `diag/inputs` with
  the live level of every mapped input (button, PIR, reed, irq, level) and the
  XIAO BOOT key; `rev4_bringup.sh` step 7 does it. Button holds log their
  source: `BOOT …` (XIAO key) or `BTN d4 …`.
- **More log without a reflash:** `cmd/log` `"<tag>=debug"` (e.g. `mc_link`,
  `pins`, `bq25798`; `*` = all) raises one module's log level until the next
  reboot; `"<tag>=info"` puts it back.

| # | Step | Command / topic | Expect | If not |
| - | ---- | --------------- | ------ | ------ |
| 1 | Hardware, unpowered and charger-only | hw/BRINGUP.md §0–§1 | U8 marked `PW534`, JP2 bridged, no rail shorted, +5V ≈ 4.95 V on J1 | stop; tell hw |
| 2 | XIAO on, SYS not shorted | hw/BRINGUP.md §2.1–2.2 | SYS–GND not a short; SYS ↔ BAT+ continuity | refit the pogo pin |
| 3 | Flash a **field** build (bus0 on D6/D7; a bench build puts bus0 on D4/D5 and auto-detect sees nothing) | add the MAC to `tools/devices.txt` (the udev symlink appears on plug-in), `tools/build.sh field`, `tools/flash_safe.sh -p /dev/esp32-<mac> -B build-field erase-flash flash` | flash OK, boots | port missing: replug, check `/dev/esp32-*`; refused: the MAC isn't in `devices.txt` |
| 4 | Provision + enrol | SoftAP + phone, or `CB_BENCH_PORT=/dev/esp32-<mac> tests/hil/run.sh test_provision.py` | `state/availability` = `online`; TLS enrol + DNS happen by themselves | no SoftAP: boot log; no MQTT: `diag/boot`, enrol log |
| 5 | Power-on and I²C, **USB only** (J1 off) | boot log; `rev4_bringup.sh` step 3 (`/i2c`) | `bus0 on GPIO43/44, internal pull-ups on` (`board` is still `auto`; off from step 6); `/i2c` found **0x20 0x46 0x48 0x76** (+0x3c OLED, 0x44 Qwiic SHT41); **0x6b missing** (BQ25798 unpowered); `TCA9534 at 0x20 (config 0xFF)`, `board auto-detect: partial match (TCA9534 1, BQ25798 0, SC16IS740 1) — set board by hand` | nothing found: JP2, then the bus hangs → cut JP6/JP7 (pressure sensor off the bus, §2) |
| 6 | Board knob | `tools/mqtt.sh publish cb-<id>/cmd/cfg/board rev4`: the preset is stored and the board reboots by itself 10 s after the last cfg change (`board=rev4: pin preset written — rebooting 10 s after the last cfg change`; firmware before #163 needs a `cmd/reboot`). Or J1 5 V now and let auto-detect take it | `board auto-detect: rev4 — pin preset stored, rebooting onto it`, or the echo on `state/cfg/board` = `rev4`; after the reboot `bus0 … internal pull-ups off`, `state/pins` d5 = `irq`, d3 = `buzzer` | `partial match` on J1 power too: read the counts in the log line — the chip that answers 0 is the suspect |
| 7 | Charger, **J1 5 V / 1 A** + USB | boot log; `state/charger`; `rev4_bringup.sh` | `BQ25798 rev N ready: watchdog off, charging + MPPT off until a cell shows, IINDPM 3000 mA, ICHG 1000 mA, ADC one-shot`; on 5 V `VINDPM … → 3900 mV`; with a cell ~30 s later `charging enabled: cell present` (and `MPPT on` only from a ≥ 6 V panel); `charger: …, input …, battery …`; `/i2c` now also **0x6b**; `state/charger` = `no battery` (no cell yet) | `rev4: BQ25798 missing`: 0x6b absent → J1 polarity, VBUS on TP1; `FAULT status …`: note the two bytes in #57 |
| 8 | Sensors | boot log; `diag/selftest` | `SPL07 ready (bus0 0x76), c0=… c1=… c00=…`; selftest `sht40_in` and `spl07` true, `board` = `rev4` | SPL07: `coefficients not ready` / `failed reads — marked absent` → JP6/JP7, the part marking; SHT40 missing → 0x46 on `/i2c` |
| 9 | Expander | `state/pins` (`rev4_bringup.sh` step 4) | `expander 1 (0x20) ok — outputs at their safe state`; `xp1 tca9534 0x20: ok` | `absent` → no ACK at 0x20 (A2..A0, 3V3 on U8); `type-mismatch` → `xp1_type` knob |
| 10 | Rails: the radio 5 V on TCA P7 | `state/power`; `tools/mqtt.sh publish cb-<id>/cmd/power '{"ch":1,"op":"off"}'`, then `"on"`, then `"cycle"` | `state/power` lists `ch 1` on slot x17, mode `lowbat`, on; `radio supply on power.1: on` at boot; `off` → `power.1 off (lowbat, forced off, …)` and TP4-fed radio 5 V gone; `cycle` → back to `lowbat` | rail stays on when forced off → measure Q4/Q5 gate, P7 level; hw/BRINGUP.md §3 |
| 11 | Outputs safe at reset | hw/BRINGUP.md §3 (power-up, RESET, blank XIAO, hibernate) | IR dark, buzzer silent, radio as `pwr1_mode` | stop; a strapping-pin IR flash on D2 at reset is worth a note, not a stop |
| 12 | Radio bridge | boot log; with a radio XIAO on J9 | `SC16IS740 ready: 115200 baud 8N1 (divisor 8)`; `MeshCore link via SC16IS740 (115200 baud, every N s)`; the radio receives the CB1 line; radio off → J9 pin 8 ≈ 0 V (break), also after a hibernate wake (hw/BRINGUP.md §3) | `rev4: SC16IS740 bridge not found` → 0x48 on `/i2c`, the 14.7456 MHz oscillator; `configure failed` → divisor; `bridge write: … (radio off / held in break?)` while the radio is on → the break wasn't cleared |
| 13 | Shared IRQ (D5) | boot log | `shared IRQ armed on GPIO6`; plugging J1 in/out logs `INT flags …` | `no pad mapped to "irq"` → the preset didn't apply (`board`); line stuck low → which source holds it (BQ fault bytes, bridge IIR) |
| 14 | Camera + SD | boot log; `diag/selftest`; `cmd/photo` | `camera ready (PID=0x…`; `mounted /sdcard — …MB`; selftest `camera` and `sd` true; a photo on `event/photo` | as on any classic board (Sense module, card) |
| 15 | Cell, ICHG, low-battery cut-off, hibernate current | set `cmd/cfg/bq_ichg_ma` for the cell **before** J1; then hw/BRINGUP.md §4 | `ICHG → N mA (ESP_OK)`; `state/charger` fast → done; hibernate at 3.45 V on J2, back at 3.7 V | charger `fault`: TS (NTC strap, `TS out of the normal range`); no hibernate: `bat_cut_mv`, battery-present gating (§3) |
| 16 | Done for board 1 | write the results into #57 | — | — |

The other four boards: steps 1–9 and 14 (+ 15 for any that goes into a box).

**Pumps and water level** are garden-only (rev4 has none): the garden list is
at the end of §9 and starts once that board is ordered. `rev4_bringup.sh
--pump N` does one 3 s dose there and watches `state/pumpN` go ON → OFF.

### 8a. Checks no bench test can make (the bench has no BQ25798)

The project rule wants a test for every fix. These charger fixes need the
chip, so they are checked on a rev4 board after each release that touches
`bq25798.c` (all remote, no hands, unless noted):

| Fix | Check | Pass |
| --- | ----- | ---- |
| ADC plausibility + continuous on input (#168, 0c8690c) | `read-one <id>/diag/charger` | with PG: `adc_ok` true and `vsys_mv` ≈ 3.5–4.2 V, or `adc_ok` false with `adc.bad` counting. Never a 0 V value shown as real |
| No charging without a cell (#57, 064b178) | `diag/charger` with no cell on J1 | `chg` idle, `bat_present` false; charger LED dark |
| VBAT_PRESENT cell detection + OVP hold (#168, 46901e9/33ce97a) | fit a cell (hands), then `diag/charger` after ≥ 30 s | `chg` precharge/fast; remove it: back to idle with no reboot loop (`diag/boots`) |
| OVP → charging off at once, also from the IRQ path (33ce97a) | log `VBAT/VSYS OVP … charging off now` | only appears with a false "present"; afterwards no charging for 10 min |
| `cmd/charger_adc` REG_RST re-apply (33ce97a) | `publish <id>/cmd/charger_adc '{"reset":true}'` | `diag/charger_regs` REG0F EN_CHG (bit 5) 0 with no cell; REG10 watchdog bits 0; ICHG = min(`bq_ichg_ma`, 1200)/10 |
| Power-on reset-loop low-power start (#180) | a weak supply (or J1 replugged 4× within a minute, no cell), then `diag/boot`, `diag/boots` | `"power_loop":true` and the `POWER-ON RESET LOOP` line in `diag/log`; camera/audio/I²C sensors off in `diag/selftest`; the board stays up and reaches MQTT |
| ICHG cap 1.2 A (#171; 1.5 A before rev4.4's F1 note) | `publish <id>/cmd/cfg/bq_ichg_ma 2000`, then `cmd/charger_regs` | log `bq_ichg_ma 2000 mA capped to 1200 mA`; REG03/04 = 0x0078 (120 × 10 mA). HIL: `test_rev4.py::test_charger_ichg_capped` |
| rev4.4 /CE through the Q6 inverter (#182, `ce_policy.h`) | `board` = `rev4.4` (auto-detected by the TCA9534 at 0x21; its preset maps x16 = `chg_ce`; boot log `rev4.4 /CE gate: chg_ce on x16`); with VBUS: `cmd/cfg/bq_chg_allow OFF`, measure CE (U1 pin 13); then `ON` | OFF: P6 low, CE ≈ REGN (JP8 bridged); ON: P6 HIGH, CE low. **JP8 cut → EN_CHG 0 is the only off gate**: R34 holds CE low whatever P6 does, so check REG0F bit 5 = 0 with OFF. Power-on (TCA all inputs, OUTPUT 0xFF): CE high, no charging until the firmware writes OUTPUT bit 6 = 0 and then makes P6 an output. **On `board` = `rev4` (no `chg_ce`) a rev4.4 never charges** (fail-safe) |
| `bq_chg_allow` kill switch (#171; **default OFF** until v0.21 — every rev4 board needs `cmd/cfg/bq_chg_allow ON` once to charge, and again after a factory reset) | `publish <id>/cmd/cfg/bq_chg_allow OFF`, then `cmd/charger_regs`; reboot; then `ON` | REG0F bit 5 (EN_CHG) 0 at once and after the reboot; with a cell, back to 1 within a poll after ON |
| `cmd/charger_regs` block vs single reads (46901e9) | `publish <id>/cmd/charger_regs 1` | `adc_single` equals `map` bytes 0x31..0x42 |

## 9. Garden board (`board=garden`)

Same code. The garden board shares the I²C blocks with rev4 (SHT40 0x46,
Tokmas 0x76, TCA9534 0x20), so those parts of the port apply unchanged.

| Piece | Where | Notes |
| ----- | ----- | ----- |
| Pins | `PRESET_GARDEN` | d0/d1/d2/d5 `soil.1`–`soil.4` (= ports A–D) with `pin_<slot>_pwr` 1–4, d3 `button`, d4 `level.1` with `pin_d4_pwr` 5, x14–x16 `pump.1`–`pump.3`, d6/d7 bus0 (PINMAP_V2 §8, #85/#86). |
| Soil ports A–D | `soil.c` | One ADC1 channel per `soil.N` pad; channel N is fixed by the pin knob, not slot order (#86). Each probe's supply is the rail on its slot (`pin_<slot>_pwr`, demand), held only for the reading (50 ms settle). Calibration per channel: `soilN_dry` / `soilN_wet` in the probe's mV; `soilN_5v` = the port's 5 V jumper (10k/13k divider, the firmware scales ×23/13 back up). Topics: soil.1 on `state/soil_mv`/`soil_moist`, 2–4 with a `_b`/`_c`/`_d` suffix. Still gated by `soil_enabled`. |
| Pumps 1–3 | `pump.c` | `pump.1`–`pump.3` on x14–x16 (TCA9534 P4–P6 via the pin layer). All off at boot (the expander survives an ESP reboot). One at a time; every run capped at `pump_max_s` (60). A failed OFF write is retried every second. `cmd/pump` `{"n":1,"s":10}`, `{"stop":true}`, `{"unlock":1}`; `state/pumpN`, `state/pumpN_lock`, `event/pump`. |
| Auto-watering | `pump.c` + `water_model.c` | `pump.N` follows `soil.N`. Off until `pumpN_on` > 0. Below `pumpN_on` %: one `pump_dose_s` dose (10 s) per `pump_gap_min` (60), continuing until `pumpN_off` % (hysteresis). Three doses without a ≥ 2 pp moisture rise lock that pump out (`state/pumpN_lock`) until `{"unlock":n}` or a reboot. Safety (#88): no automation on a port whose `soilN_dry` **and** `soilN_wet` the operator hasn't written (schema defaults don't count), and never on a reading under `soil_min_mv` (50) — an unplugged port (1 M pull-down) and a bone-dry fork both read ~0 V. The rules are pure logic with a native test (`test_water_model`). Needs `soil_enabled`. |
| Water level | `pump.c` | `level_enabled` (OFF). `level.N` guards `pump.N`, else `level.1` (§4.3). The rail on the level slot (power.5, demand) excites the probe for ~20 ms per reading; at or above `level_thr_mv` (1000) = water. Checked before every run and once a minute; empty = no pumping, `state/water` = `empty`. A float switch must be mounted so that it **closes when there is water**. |

Open: nothing on the garden board has been run yet (not ordered). The pump
safety rules are the PLAN.md ones; dose sizes and thresholds need real pots.

Garden bring-up checklist. These are the parts of #86/#87 the classic bench
can't reach; everything else in those issues is HIL-covered on the bench.

1. Boot log: `board auto-detect: garden — pin preset stored` (first boot),
   `bus0 on GPIO… internal pull-ups off`, `TCA9534 at 0x20`; `/debug/pins` shows x14–x16 as `pump.1`–`pump.3`, all OFF.
2. Soil ports A–D: each rail (power.1–4) is off at idle and on only around a
   reading; a probe on port N lands on channel N (`soil_mv`, `_b`…`_d`); the
   5 V jumper reads ×23/13 back to the probe's mV.
3. Pumps over the expander: `cmd/pump {"n":N,"s":5}` for N = 1–3 (timed run,
   then OFF), the `pump_max_s` cap, `{"stop":true}`, and a reboot mid-run
   leaves the pump OFF (the expander outlives an ESP reset — §9 pumps row).
4. Water level: power.5 rail pulses only for the reading; float closed =
   `state/water` full, open = `empty` and no pump runs.
5. Auto-watering with a real pot: calibrate `soilN_dry`/`_wet`, set
   `pumpN_on`/`_off`, watch one dose cycle and the 3-dose lockout with the
   hose out of the pot; tune `pump_dose_s` / `pump_gap_min`.
6. Electrical proof of a demand rail (#87, opt-in on the bench too):
   manifest `soil1 = { slot = …, probe = true }` (tests/hil/boards, #131) with a probe on a rail-fed port — real value through
   the rail, ~0 with the rail forced off.
7. Pump safe-off over the expander (#88; the native-pad part is HIL
   `test_pump_safe_off.py` on the bench): start a 60 s run, then
   (a) `cmd/reboot`, (b) `power_profile hibernate` — the pump must stop at
   once and stay off from boot on, Grove supplies P0–P3 off too;
   (c) expander missing at boot: lift the TCA9534's SDA (or hold its bus) with
   a pump latched on, boot — log `expander 1 (0x20): absent — its functions
   are unavailable` and `pumps forced off not confirmed, retry in N s`, no
   `cmd/pump` accepted; reconnect it — `expander 1 (0x20) ok — outputs at their
   safe state`, then `pumps ready, all off`, and the pump is off.
