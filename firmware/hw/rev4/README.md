# Chytrá Budka rev4 — all-in-one board

One JLC-assembled board replacing the breadboard harness: XIAO ESP32-S3 Sense
with the camera looking out, six IR LEDs around the lens, PIR on board, inside
T/RH/pressure sensors, solar + 1S Li-ion charger and 5 V rail on board, a
radio socket (MeshCore XIAO or any XIAO) with a full UART — only the panel and the cell get
plugged in.

Status:
- **rev4.3 — ordered at JLC on 2026-10-30.** The exact ordered design is git tag
  `hw/rev4.3` (fab data = commit 0114330). The `jlc/` images and the costs below
  are that order.
- **rev4.4 — the files here now: silkscreen-only changes, not ordered** (copper,
  BOM and CPL are identical to rev4.3; only the silk layers in the gerbers
  differ):
  - the OLED boot logo (house + bird + "CHYTRÁ BUDKA", 14 mm, front) replaces
    the bird mark. The back has no free 14 mm spot, so no logo there.
  - every jumper is labelled on the back, right by it: the nearest spot wins,
    with the clearest text that fits there, down to just "JPn" (meanings in
    the table above): JP1, JP2 PULLUP, JP3 IR LED, JP4 INT, JP5 5V,
    JP6/7 PRESS (the pressure sensor's I²C link, was "BARO").
  - "- BAT +" sits at the board edge by the battery plug's mouth, "+" at the
    VBAT pin's end (pin 1; checked three ways: pad nets, the label's glyph
    shapes, and a back-side render with the pads marked). It replaces the
    separate +/- marks inside the board.
  - **The cell's plug:** board pin 1 = "+". JST-PH cells don't agree on their
    pinout between vendors. Check the plug before the first connection. A
    reversed cell is blocked by the reverse-polarity FET, not destroyed.
  - all vertical text follows the usual convention: it reads bottom → top
    ("readable from the bottom or right edge"), on both sides.
  - the LEDs are named: CHG, IR ON.
  - the PIR socket is named.
  - connector and jumper references are hidden (their name labels carry them).
  - pin-name rows are exact: the OLED's GND no longer sits off its row.
  - the partial back-side EXT pin row is gone (the full row is on the front).
  - no BTN label.
  - `generate_pcb.py --silk-only` redoes all of this on the routed board.
- Nothing of rev4.0–4.2 was built.

| File | What |
| ---- | ---- |
| `schematic/*.svg` | **readable schematic**, one drawing per block — start here |
| `chytra-budka-rev4.kicad_sch` / `.pdf` | the netlist sheet the board is generated from (pins tied by net labels, no wires — correct, not for reading) |
| `chytra-budka-rev4.kicad_pcb` | the board: 58 × 60.5 mm, 4 layers, In1 = GND plane, 4 × M2.5 holes |
| `rev4.kicad_sym`, `rev4.pretty/` | local symbol (TPS61023) and footprints (XIAO pins / sockets) |
| `fab/` | JLCPCB order: `chytra-budka-rev4-gerbers.zip`, `bom.csv`, `cpl.csv` |
| `render/` | 3D renders, local only (`*.png` is git-ignored) |

Pipeline (each step regenerates the next):

```
python3 generate_sch.py                     # parts, nets, tags, LCSC numbers
python3 generate_pcb.py                     # placement, hand-laid charger, pre-routes, silkscreen
python3 best_of.py 20                       # 20 × (Freerouting 2.5 + GND stitching) in parallel, keep the best
python3 fab.py                              # gerbers/drill zip, BOM, CPL
~/projects/home-scripts/.venv/bin/python draw_schematic.py   # readable block schematics
```

Which parts are fitted on each built board (PIR, IR or white LEDs, known
faults) is in [BOARDS.md → Built units](../BOARDS.md#built-units).

## What the board has

| Block | Parts | Notes |
| ----- | ----- | ----- |
| Solar input | screw terminal, SMAJ24A TVS, SS34, 2.2 Ω + 2.2 µF snubber on the VBUS side | **Voc(STC) ≤ 20 V — 12 V-class panel only**: a 20 V panel reaches ~23 V in frost, the BQ25798 limit is 24 V (datasheet 8.2.2.1) |
| Charger | BQ25798 (1S, 1.5 MHz, MPPT, I²C 0x6B), 1 µH | values per datasheet SLUSDV2C; layout per 8.4.1 / EVM SLUUCB5 |
| Battery | JST-PH 2-pin, AO3400A low-side reverse-polarity FET in the cell's minus lead (gate 100k/1M, 3 µA) | use cells/holders with a protection circuit; **strap the cell against the board next to J2** — the charger's NTC (TH, 0 °C charge stop) sits there and measures the board, not the cell |
| 5 V | TPS61023 boost from SYS, 732k/100k → 4.95 V | hand-placed hot loop next to the charger's SYS caps |
| MCU | XIAO ESP32-S3 Sense on 2×7 pins (header plastic = 2.5 mm gap), front side | Seeed land pattern, pin 1 = D0 at the USB end, lower row; lens 2.0 mm in from the USB edge (the printed faceplate's value; Seeed's 3D model says ~3.5) — the IR LEDs centre on it |
| XIAO power | SYS → the XIAO's **BAT+ pad** (underside) through a 2 mm SMD pogo pin on the front (BWCD-L3W2.0H1.0, LCSC **C2988082**, hand-fit — order it with the LCSC parts) or a wire through the hole beside it; JP5 (bridged) = the old 5 V-pin path | the XIAO's own battery input (PMOS → SGM6029 buck): skips the boost and two Schottkys, ≈ 0.2–0.25 W ≈ 20 % of the daily budget. **Cut JP5 in the same sitting as fitting the pogo pin / wire.** Both at once is not dangerous, but wasteful: the XIAO's VBUS keeps its PMOS off (it still runs from 5 V) while its SGM40567 charger pumps 50–100 mA from VBUS into SYS — a SYS → boost → charger → SYS loop that eats about what the BAT+ path saves (review 4). Don't ship JP5 open: a board without the pogo pin would be dead. Firmware: hibernate at VBAT < 3.5 V — the XIAO's PMOS (~0.5 Ω) drops ~0.25 V at Wi-Fi peaks |
| IR | 6 × 3 mm 940 nm THT, 75 Ω (1206) each, AO3400A | ~50 mA each, ~300 mA while lit |
| Buzzer | MLT-8530 (passive, 16 Ω coil, 2.7 kHz), 33 Ω (1210, 0.5 W), AO3400A | plays tones; drive as a square wave — a stuck-high pin (0.33 W) no longer cooks the resistor |
| Sensors | SHT40-CD1B (0x46), Tokmas BMP388 (0x76), AM312 PIR | SHT41 exists only at 0x44, so the inside one is an SHT40 variant. Every Bosch pressure sensor is Standard-PCBA-only at JLC; the Tokmas "BMP388" (C54582187) has the Bosch **pinout but DPS310/SPL06-style registers** (ID reg 0x0D = 0x11) — firmware needs its own driver. It hangs off the bus behind JP6/JP7 |
| Radio socket | 2×7 socket for any XIAO (MeshCore nRF52840 + Wio-SX1262 today), SC16IS740 I²C→UART (0x48) + 14.7456 MHz osc | full TX/RX without a XIAO pin; only D6 (its TX), D7 (its RX), 5V, GND wired — D1–D5/D8–D10 drive the SX1262 and MeshCore/Meshtastic sensor builds are I²C masters, so no I²C to the socket; 5 V switched by an AO3401A (TCA9534 P7 low = off, on by default) then a B5819W (no USB back-feed); bridge IRQ on the shared D5 line |
| Button | TS-1187A to GND on D4 | tap = next OLED page, 10 s = factory reset, wakes deep sleep |
| Protection | SRV05-4 ESD on SDA/SCL/REED | the lines that leave the box on cables |
| Bring-up | test pads VBUS, SYS, VBAT, +5V, +3V3, GND, QON | QON pulled low = exit ship mode; none under the radio XIAO |
| Expansion | 1×14 header (2.54 mm, hand-fit) + TCA9534 (I²C 0x20) | 5V · 3V3 · GND · TX · RX · GP0–GP6 · GND · GND (P7 switches the radio); 3.3 V logic (header body on the back; labelled per pin on the front, on the back where room allows); TX/RX = the bridge UART, each behind its own 1k, for GPS/debug when no MeshCore radio is plugged in (never both at once) |

### Running without a battery / on USB only

- **USB into the XIAO only:** the XIAO and the 3V3 parts run: sensors, OLED,
  UART bridge, GPIO expander, PIR. The XIAO's 3V3 regulator feeds them.
  D4 blocks the XIAO's USB 5 V from back-feeding the board's +5V rail, so the
  BQ25798, boost, IR, buzzer and radio socket stay off. With the pogo pin
  fitted and JP5 cut, the XIAO's own charger pushes ~50–100 mA into SYS. That
  is not enough for IR or the radio, so don't rely on it.
- **J1 without a cell is not a stable mode on rev4.3.** CE is tied to GND and
  the NTC TH1 is fitted, so with no cell the BQ25798 charges its own BAT caps:
  BAT and SYS ramp in a triangle up to OVP with the converter switching off
  (SLUSDV2C §7.3.6, case 2). MPPT makes it worse: during each VOC sample the
  converter stops and "the system is powered by the battery discharging"
  (§7.3.6.3). A 5 V USB supply also leaves little VINDPM headroom (~4.1 V on
  VBUS after the SS34). Board #2 (#57): the XIAO came up and dropped, or never
  came up. Fine for light loads with no XIAO (+5V check); **for the XIAO, use
  a cell.** Workarounds on a cell-less board:
  - remove TH1, so the TS cold fault disables charging. SYS is then regulated
    at VSYSMIN (§7.3.6, case 1);
  - feed 9–12 V into J1 instead of 5 V.
  - Firmware can't help reliably: the BQ is only reachable while the XIAO runs.
- **First power-up with a cell:** always with a 1–2 A fuse in the cell's +
  lead (rev4.3 has no cell current limit; the BQ's battery OCP needs a ship
  FET, §7.3.13.1.7). Or use a lab supply at 3.8 V / 0.5 A on J2 instead of the
  cell. One power source at a time, see
  [bringup/RYCHLY_START.md](bringup/RYCHLY_START.md).
- **EXT J10 "5V" is the +5V rail.** Don't feed 5 V into it while U2 is alive:
  above 101 % of its target U2 goes into pass-through and back-feeds SYS
  (TPS61023 §7.3.5).
- **Charging tests on the bench:** use a lab supply on J1, e.g. 15–18 V with a
  0.3–0.5 A limit, which behaves like a panel and shows MPPT working. A 12 V
  adapter also works. Never exceed 20 V. The charger works without firmware on
  its defaults (1S, 1 A, 4.2 V).
- **More cells:** parallel only (1S2P/1S3P). Use matched cells, equalised to
  within ~0.1 V before joining, each protected, with one strapped next to J2
  (NTC). No series: SYS would reach ~8 V and kill the XIAO and the boost.

### XIAO pin map (rev4.3)

| Pin | GPIO | Function | Why there |
| --- | ---- | -------- | --------- |
| D0 | 1 | reed (10 k pull-up) | RTC pad → wake |
| D1 | 2 | PIR | RTC pad → wake |
| D2 | 3 | IR PWM → AO3400A | |
| D3 | 4 | buzzer PWM → AO3400A | |
| D4 | 5 | button (10 k pull-up, 100 nF) | RTC pad → wake |
| D5 | 6 | shared IRQ (10 k pull-up): BQ25798 ~INT + SC16IS740 IRQ, TCA9534 ~INT via JP4 | RTC pad → charger fault / radio data can wake; all open-drain |
| D6 / D7 | 43 / 44 | I²C SDA / SCL | non-RTC pads, the firmware's "optimal" map |
| D8–D10 | 7, 8, 9 | Sense microSD | internal |

**Full firmware checklist: [firmware/REV4_PORT.md](../../REV4_PORT.md).**
**Day-one bring-up, step by step: [../BRINGUP.md](../BRINGUP.md).**
The firmware needs a rev4.3 pin preset (button D4, irq D5, i2c0 D6/D7,
buzzer D3 with `spkr_tone=ON`) plus new pieces: a BQ25798 driver, the SC16IS740
UART driver for mc_link, TCA9534 (P7 = radio power), a configurable SHT4x
address (0x46). BQ25798 gotchas (datasheet): run its ADC one-shot (continuous
≈ 540 µA vs 17 µA); a watchdog expiry resets the registers — MPPT off and
VINDPM back to VBUS−1.4 V, which kills harvest — so disable the watchdog or
re-assert EN_MPPT on every kick and boot; default ICHG is 1 A, set it per cell;
no hardware low-battery cut-off besides the cell's protection — hibernate at
VBAT < 3.5 V (the XIAO's input PMOS drops ~0.25 V at Wi-Fi peaks). The nRF's MeshCore env for rev4 must use
`BUDKA_LINK_RX_PIN=7 / TX_PIN=6` and move its Wire off D6/D7.

### I²C bus0 addresses

0x20 TCA9534 · 0x3C OLED · 0x44 outdoor SHT41 (Qwiic) · 0x46 SHT40-CD1B · 0x48 SC16IS740 ·
0x6B BQ25798 · 0x76 BMP388 (Tokmas). 0x77 is left free for a plug-in Qwiic BMP388/BME280.
One 4k7 pull-up pair on the board (JP2).

### Connectors (three families — nothing fits the wrong socket)

| What | Type |
| ---- | ---- |
| SOLAR + / − (Voc(STC) ≤ 20 V) | 3.5 mm screw terminal, right edge |
| BATTERY 1S + / − | JST-PH 2-pin, right edge |
| REED | JST-SH 2-pin, top edge |
| Qwiic / μŠup (outdoor SHT41) | JST-SH 4-pin, top edge |
| OLED (seen from the back, left → right: **VCC GND SCL SDA**, labelled per pin) | 1×4 socket — check the module's own order first (GND VCC SCL SDA modules exist too) |
| Radio XIAO (MeshCore nRF52840) | 2 × 1×7 sockets, back, its USB toward the left edge; silk "RADIO / UART" |
| EXT (5V 3V3 GND TX RX GP0–7 GND) | 1×14 pin header 2.54 mm, bottom edge, back |

### Solder jumpers (labelled on the back silkscreen)

| JP | Default | Function |
| -- | ------- | -------- |
| JP1 | **open** | emergency bypass VBAT → SYS, only if the rev-A charger misbehaves |
| JP2 | bridged | I²C pull-ups — cut if an external module brings its own |
| JP3 | bridged | red IR check LED — cut to keep it dark |
| JP4 | **open** | TCA9534 ~INT onto the shared IRQ — bridge only if EXT inputs are wired (floating ones keep firing) |
| JP5 | bridged | XIAO 5V pin from the boost — **cut** once the pogo pin / wire feeds the XIAO's BAT+ |
| JP6, JP7 | bridged | pressure sensor's SDA / SCL — **cut both** if the clone sensor holds the shared bus (it can't be desoldered by hand) |

## Review round 1 (2026-10-30) — what changed

Three independent reviews (electrical, layout/DFM, BOM/assembly) blocked rev4:

- **XIAO footprint was mirrored** (both the XIAO and the MeshCore socket) — 5 V
  would have hit GPIO1. Now copied pad-for-pad from Seeed's OPL footprint.
- **JP1 used the "Bridged" footprint** (a copper net-tie) although drawn open
  → VBAT hard-shorted to SYS. Footprint now follows the symbol.
- **No JLC stock** for TPS61022, BMP280, the JST-PH 2-pin and two resistors
  → TPS61023, BME280, XYECONN PH, FOJAN resistors (stock checked through JLC's
  own parts API, not LCSC).
- **Same connector for panel, battery and reed** → three connector families.
- IR and buzzer resistors overloaded → 1206; buzzer coil is 16 Ω, not 38.
- No battery reverse-polarity protection → AO3401A; no input snubber → 2 Ω +
  2.2 µF per datasheet Fig. 8-1; "6–24 V" label dangerous → "Voc ≤ 22 V".
- Thin power copper: SYS/battery now a 0.6 mm class and the boost sits next
  to the SYS caps (was a 33 mm, 0.3 mm, 4-via path); BAT pins and PROG
  pre-routed; the charger's power-GND pin gets a 0.5 mm trace and three vias.
- Stitching vias were landing in SMD pads → kept ≥ 0.2 mm away from any pad.
- CPL rotation for bottom parts now `180 − θ` (kikit/KiBot convention).
- Requested on top: button, MeshCore RX+TX (I²C UART bridge), mounting holes,
  battery reverse protection, test points, ESD/TVS, silkscreen labels, and an
  expansion header with the UART + 8 GPIOs (TCA9534) for future peripherals.

## Review round 2 (2026-10-30) — what changed in rev4.2

Electrical, layout/DFM and BOM reviews of rev4.1; no electrical blocker, one
layout blocker:

- **UART/oscillator/GPIO decoupling caps were in a corner under a screw head**,
  40–55 mm from their chips: the packer placed them before their ICs. Parts
  now pack after whatever they home on, and the holes carry a 3 mm keep-out
  (parts, tracks, vias) on both sides.
- **Battery FET blocked charging** (high-side P-FET) → low-side AO3400A in the
  cell's minus lead.
- **Boost hot loop** was ~10 mm with vias → hand-placed: inductor SW pad level
  with pin 5, 100 nF + 22 µF straight above VOUT, GND vias at every cap and at
  pin 4, input cap at pins 2/3.
- **BTST1 cap** reached SW1 over a 15 mm detour → a via under the IC and ~6 mm
  on In2. Every decoupling cap now has its own GND via(s) into the In1 plane.
- **CPL rotation for JLC's bottom side** is now corrected per package (TPS61023
  and the buzzer looked right in the preview but were rotated wrongly) — see
  `ROT_CORRECTION` in `fab.py`.
- Snubber moved to the VBUS side of the SS34; buzzer resistor 1210; EXT RX gets
  its own 1k; nRF 5 V Schottky; R4 3k0 swapped for a part JLC actually has.
- Silkscreen: per-pin labels on the OLED and EXT connectors, polarity marks
  outside the connector bodies, every text nudged off pads and other texts,
  connector mouths kept clear (a diode sat in front of the reed plug), a
  `JLCJLCJLCJLC` spot for the order number.

After the review (2026-10-30): every connector now sits on the back — the EXT
header moved there too (only the PIR module and the XIAO stay on the front,
both have to see out). The charger crowds the back next to it, so its pin
labels are complete on the front and partial on the back; the Voc label moved
next to the solar terminal's joints on the front. The XIAO block schematic had
its right column upside down (5V belongs at the top, D7 at the bottom, opposite
D6) — drawing only, the footprint and netlist were right. Parts without a shipped KiCad 3D model (battery JST-PH, button, buzzer, charger,
oscillator, SHT40) render as body-sized boxes from `rev4.3dshapes/`.

Known and accepted: the charger's SW1/SW2 run on B.Cu, so pin 27 (PGND) returns
through vias rather than a B-side pour (datasheet prefers SW on In2); the I²C
lines pass under the charger; the SC16IS740 oscillator runs all the time
(~1–2 mA).

## Review round 3 (2026-10-30) — what changed in rev4.3

Three reviews (architecture/expandability, electrical/power, mechanical/DFM)
before re-routing. No electrical defect found; changes:

- **Radio socket stays UART-only.** The planned "I²C to socket D4/D5 via
  jumpers" was refuted: on the XIAO nRF52840 + Wio-SX1262 D4/D5 are the radio's
  NSS/RXEN, and MeshCore's sensor build scans 0x08–0x77 as an I²C master (it
  would hit our TCA9534 0x20, SHT41 0x44, BME280 0x77). Silk "RADIO / UART".
- **Socket 5 V switchable** (AO3401A high side, AO3400A + 100k pull-up from
  TCA9534 P7, on by default) — a wedged radio can be power-cycled remotely.
  EXT loses GP7 (that pin is GND now).
- **Shared IRQ on D5**: BQ25798 ~INT + SC16IS740 IRQ, TCA9534 ~INT via JP4
  (open) — all open-drain (datasheets), D5 stays a wake pin.
- Battery-FET gate divider 100k/1M (34 → 3 µA); 3 extended parts swapped for
  basic ones (2.2 Ω snubber, 5k1 TS — T1 ~+1 °C / T5 ~59 °C, red IR check LED).
- Test pads kept out from under the radio XIAO; radio socket turned so its USB
  faces the left edge; "SOL+"/"SOL−" and battery "+"/"−" marks no longer share a
  gap (solar both on the front, "SOL+" on the back); OLED pin labels on the
  edge side; silk keeps off tall bodies (connector/buzzer/button courtyards).
- Logo (`images/chytra-budka-mono.svg` → `rev4.pretty/Logo_ChytraBudka_*`):
  11 mm on the front, 7 mm on the back (the largest free spot left there).
- Rounded corners R2.
- Considered and dropped: a crystal instead of the canned oscillator (would stop
  in the bridge's sleep mode) — the 5032 part found no room near the chip.
- XIAO power from SYS: the reviewer's "3V3 buck-boost, ≈ 0.37 W" assumed an LDO in
  the XIAO; its schematic (v1.2) has an SGM6029 buck, and back-feeding its 3V3 pin
  is unsupported. Instead SYS feeds the XIAO's own BAT+ input (position/net from
  Seeed's `ESP32S3.kicad_pcb` in OPL_Kicad_Library: BAT0 = VBAT, GND0 1.9 mm
  toward USB) — pogo pin, wire hole, JP5 fallback; see the table above.
- Routing (final): best of 30 runs left one +3V3 link open; it was closed after
  routing with one clearance-checked 4.96 mm B.Cu track, two dangling vias removed,
  zones refilled, DRC 0/0. The XIAO footprint's courtyard is now its two header
  strips (like the radio socket), so the BAT+ pogo/wire under it is legal.

XIAO orientation (questioned in review 3) checked against Seeed's 3D model: the
Sense camera board sits on the shield/USB side, the underside (heatsink, BAT pads)
faces the carrier — the land pattern is right. Lens offset now 2.0 mm from the USB
edge (was 5.5) — the IR LEDs moved 3.5 mm toward the USB end with it.
OLED socket remapped to VCC GND SCL SDA (left → right from the back).

## Review round 4 (2026-10-30) — before ordering

Three reviews (electrical, layout/DFM, BOM/assembly) of what changed after round 3
(XIAO fed via BAT+, Tokmas BMP388 + JP6/JP7, re-route, Q4 rotation). No blocker.
Board changes:

- **SC16IS740 RX pull-up** (R33 100k to 3V3): RX has no internal pull-up and
  floated with no radio plugged in / radio off → noise characters, IRQ wakes.
- Power vias stay 0.3/0.6 mm: 0.4 mm vias on the SYS/5 V classes made the board
  unroutable. A single 0.3 mm via (~1.5–2 A) carries the full boost input only
  while JP5 is bridged; once the XIAO runs from BAT+ the SYS current is far lower.
- **No tracks under the pressure sensor body** (rule area inside the pad ring).
- Back-side EXT pin labels are placed only exactly over their pin (a nudged
  "G" had landed on GP6); the full set stays on the front. Order-number
  placeholder removed.

Firmware / bring-up notes from the review:

- **Before powering the radio off** (MESH_EN low): set SC16IS740 LCR[6] (break
  → TX low), otherwise TX idles high and back-powers the nRF through R28 (1k),
  defeating the power-cycle. Clear it after power-on. Keep IER = 0 while the
  radio is off/absent.
- **Pressure sensor:** SDO is tied to GND (address 0x76) but doubles as its INT
  output — never enable INT_FIFO/INT_TMP/INT_PRS in CFG_REG (0x09). Register map
  is DPS310/SPL06-style, ID reg 0x0D = 0x11 — needs its own driver.
- **Bring-up:** with the XIAO seated on the pogo pin and before connecting the
  cell, measure SYS–GND on the test pads: the XIAO's GND pad is 0.89 mm from
  BAT+, a misplaced pogo would short SYS.
- SHT40 sits 5 mm from an IR resistor: skip/tag humidity readings taken while
  the IR LEDs are on.
- JP4 is under the plugged radio XIAO — unplug it to reach JP4.
- U7 SC16IS740 had only ~60 pcs in JLC stock on 2026-10-30 — order soon.

## Ordering at JLCPCB

PCB: upload `fab/chytra-budka-rev4-gerbers.zip` — 4 layers, 1.6 mm. Choose
**1 oz inner copper** (the default is 0.5 oz): +5V and VBUS run partly on In2.
Order number: **"Remove Mark"** (free) — the board carries no `JLCJLCJLCJLC` placeholder, which JLC would otherwise print literally.
Assembly: **economic, bottom side only**, `fab/bom.csv` + `fab/cpl.csv`.
**Check every polarized part in JLC's placement preview** (pin 1 of the ICs,
diode bars, connectors) — JLC has changed its bottom-side rotation convention
before. Hand-soldered: the XIAO BAT+ pogo pin (first — it sits under the XIAO),
XIAO pins, 6 IR LEDs, PIR, OLED socket, MeshCore sockets, EXT header, solar screw
terminal. JP1–JP7 are solder jumpers. A few THT pins sit
0.4–0.8 mm from back-side SMD pads (EXT ↔ TCA9534, the XIAO SDA pin ↔ the battery
connector) — use a fine tip and little solder there.

Hand-solder parts (LCSC, stock checked 2026-10-30, ≈ $1.2 per board):

| Qty/board | LCSC | Part | Where |
| --------- | ---- | ---- | ----- |
| 6 | C98863 | Everlight IR204C-A-L, 940 nm 3 mm | D5–D10 |
| 2 | C2932700 | 1×7 male header 2.54 | XIAO (skip if it came with pins) |
| 2 | C22438157 | 1×7 female socket 2.54, 8.5 mm | MeshCore radio XIAO |
| 1 | C2718488 | 1×4 female socket 2.54 | OLED |
| 1 | C146243 | 1×3 female socket 2.54 | AM312 PIR |
| 1 | C2905490 | 1×14 male header 2.54 | EXT |
| 1 | C474892 | KF350-3.5-2P screw terminal | SOLAR |
| 1 | C2988082 | BWCD-L3W2.0H1.0 pogo pin | XIAO BAT+ |

### What the order cost (ordered 2026-10-30)

JLC order W2026103022269243: PCB Y2-13975367A + economic PCBA
SMT026103063148, 5 assembled boards, DHL Express DDP (duties prepaid). Ships
≈ 2026-11-05.

| Item | USD |
| --- | ---: |
| PCB, 5 pcs (4 layers, 60.5 × 58 mm) | 24.69 |
| Economic PCBA, 5 pcs (parts + assembly, bottom side) | 154.75 |
| **Merchandise** | **179.44** |
| Shipping, DHL Express | 25.25 |
| Customs duties and VAT (DDP) | 45.70 |
| Duty and tax disbursement fee | 8.27 |
| **Order total** | **258.66** |

Per board, in EUR at JLC's own rate (goods + shipping $204.69 = the €180.75
quote, so 1 USD = 0.883 EUR):

- **€36.15 excl. VAT**
- **€45.68 incl. VAT**, duty and the DDP fee

The XIAO and the hand-solder parts in the table above are not included; the
hand-solder parts add about €1 per board. Side-by-side with the garden board:
[../BOARDS.md](../BOARDS.md#cost-per-board).

## Manufacturing rules (JLCPCB)

All SMD parts are on the back: JLC economic PCBA is single-sided
([PCBA capabilities](https://jlcpcb.com/capabilities/pcb-assembly-capabilities));
double-sided needs standard PCBA (≥ 70 × 70 mm, rails, fiducials). Board rules
in `generate_pcb.py` (`RULES`) keep margin over the 4-layer limits
([PCB capabilities](https://jlcpcb.com/capabilities/pcb-capabilities)):

| Rule | JLC min | ours |
| ---- | ------- | ---- |
| track / space (1 oz outer) | 0.09 / 0.09 mm | 0.1 / 0.127 (default 0.2 / 0.13) |
| via hole / Ø | 0.15 / 0.25 mm | 0.25 / 0.45 |
| via hole-to-hole | 0.2 mm | 0.25 |
| copper to board edge | 0.2 mm | 0.3 |
| silkscreen line / text | 0.15 / 1.0 mm | 0.15 / 1.0 |

Net classes: Default 0.2 mm · Charger 0.3 mm (panel side, BQ pins at 0.4 mm
pitch) · Wide 0.6 mm (SYS, VBAT, BAT_N) · Power5V 0.4 mm (+5V, IR, buzzer).

## Implementation notes

- **Tags**: every part the layout cares about has a `tag` in `generate_sch.py`;
  `generate_pcb.py` places by tag, so refs can renumber freely.
- **Charger**: `CHARGER_LOCAL` places the BQ25798 block in the IC's own frame,
  `CHARGER_TRACKS` pre-routes and locks the power stage.
- **Routing**: Freerouting 2.5.0 (AUR `freerouting-bin`), two rounds with a
  stall watchdog; `best_of.py` runs N in parallel and keeps the best result.
- **Rules/net classes** live in the `.kicad_pro`, written by
  `write_project_rules()` — the Python API doesn't, and `pcbnew.SaveBoard()`
  overwrites the .pro, so always call it after saving.
- **kikit** can't drive KiCad 10's API yet → `fab.py` uses kicad-cli.
