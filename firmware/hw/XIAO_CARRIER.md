# Designing a carrier board for the XIAO ESP32-S3

What we learned putting the XIAO ESP32-S3 (plain and Sense) on our own boards
(rev4, garden), cross-checked against the Seeed wiki, Seeed/Espressif forums
and other people's carriers (2026-10-31). Each item says how our boards handle
it. Sources are at the end. Forum findings are marked as such: not measured
by us.

## 1. Mounting and footprint

| Way | Notes | Ours |
| --- | --- | --- |
| **Through-hole on headers** (pins down through the carrier) | Module sits ≈ 2.5 mm up on the header plastic; hand-soldered; takes the Sense with camera | rev4, garden tht (`XIAO_DIP14`) |
| **Sockets** (female headers) | Swappable, but ≈ 8–11 mm tall, and the castellations aren't used | not used |
| **Flat by its castellations (SMD)** | JLC can fit the plain S3 (LCSC **C20467913**). The **Sense is not stocked**, and reflowing the camera is a risk | garden smd |

- **Chirality is the number-one mistake.** rev4's first hand-written footprint
  was mirrored: 5 V would have hit GPIO1. Generate the footprint from Seeed's
  OPL KiCad library and **diff pad coordinates**; don't draw it from memory.
  Ours: pin 1 at (−7.62, +8.08), USB at −X, 2.54 mm pitch, 16.165 mm row to
  row.
- **JLC placement of C20467913 needs two corrections**, because their EasyEDA
  footprint has its pins along Y and its origin 0.51 mm toward the USB end:
  `ROT_CORRECTION` 90° and `ORIGIN_OFFSET` (−0.51, 0). Always check JLC's
  placement preview. Stock is thin (≈ 200), so recheck on order day.
- **Castellated reflow:** the paste should let solder climb the castellation
  (visible fillet = AOI-checkable). Board warp during reflow is the classic
  failure; a 1.6 mm, 4-layer carrier is stiff enough.
- **USB-C flush with the box wall:** put the XIAO's PCB end on the carrier
  edge; only the USB-C (≈ 1.5 mm) sticks out. On the Sense the microSD card
  sits above the USB at the same end, so the case cut-out has to take both.

## 2. The underside: bare pads

The plain S3 has bare pads on its underside: 8 test/JTAG pads, the two
**battery pads (BAT+/BAT−)** and one large pad (Seeed OPL
`XIAO-ESP32-S3-SMD` pads 15–25). The Plus has more, including MT* JTAG pads
that go nowhere else.

- **SMD mount:** no vias and **no copper pour** under them, only mask between
  the pad and the plane. A pinhole would short VBAT or a GPIO to GND. garden
  smd has both keepouts. Tracks there are kept to a minimum.
- **Header mount:** the module is 2.5 mm up, so nothing to do.
- **BAT+ is a power input:** rev4 feeds SYS into it through a pogo pin: it
  skips the boost and the XIAO's VBUS charger path, saving ≈ 0.2 W, about 20 %
  of rev4's daily budget (rev4 README).

## 3. Power

- **5V pin = VBUS.** It is the USB-C VBUS, also feeding the on-board charger
  (SGM40567). Seeed: an external supply on it needs a **Schottky, anode on
  the external source**, so USB and the carrier don't fight; USB wins when
  both are present. Ours: SS34 (3 A) on both boards.
- **Keep it ≤ 5.5 V.** Forum readers of the schematic think the VBUS caps are
  6.3 V parts. Ours: 5.18 V buck minus the diode.
- **Slow-rising supplies may half-start the S3.** EN is a weak RC on the
  module; a forum report with a wind turbine says the chip powers partly and
  hangs. Feed the XIAO from a regulator with a defined soft start (ours:
  TPS54202 / rev4's boost), not straight from a panel or turbine.
- **3V3 pin = the on-board SGM6029 buck output.** Seeed quotes 700 mA, but
  users see it sag and warm under load. Give heavy 3V3 loads their own
  regulator. Ours: sensors, expander and OLED only (tens of mA).
- **Wi-Fi TX peaks** (≈ 300–500 mA bursts) need local capacitance on the
  carrier's 5 V entry: ceramic plus a few tens of µF. Ours: 3 × 22 µF + 100 nF
  on +5V.
- **Deep sleep:** carrier peripherals dominate (forum: ≈ 9 µA bare vs. mA
  with breakouts). Switch them (garden: Grove ports, LED night mode; rev4:
  radio rail). Powering via 3V3 adds the module buck's quiescent current.

## 4. Pins

| Pad | GPIO | Notes |
| --- | --- | --- |
| D0–D5 | 1–6 | ADC1 (usable with Wi-Fi), RTC (deep-sleep wake) |
| D6 / D7 | 43 / 44 | **UART0 TX/RX**: the ROM boot log toggles them. Fine for I²C (no clocks, no transaction); keep the console off them. Not RTC |
| D8–D10 | 7–9 | ADC1 + RTC. **Sense: the microSD's SCK/MISO/MOSI** |
| — | 0 | BOOT button on the module (strapping); not on a pad |
| — | 21 | user LED, and the Sense microSD CS |

- **ADC2 is unusable while Wi-Fi runs**; all pads happen to be ADC1.
- **GPIO drive:** forum figures run up to ≈ 40 mA per pin at the highest drive
  strength. Drive LEDs and loads through a transistor anyway (ours: expander
  → AO3400A).
- **Sense microSD vs D8–D10:** with no card, and SD off in firmware, the pins
  are free. **Cutting J3** on the Sense board takes the slot off them for
  good (Seeed). Pull-ups on those lines: not documented; measure before
  relying on a free D8.
- **BOOT and RESET are on the module only.** Neither EN nor GPIO0 reaches a
  pad, so a carrier can't add its own reset/boot button. In a closed box,
  plan a hole or a pushrod, or rely on OTA + a power cycle (our setup).

## 5. Radio

- The S3 and the Sense have **only a U.FL connector**, no PCB antenna, so the
  carrier needs no antenna keepout.
- U.FL is fragile (≈ 30 mating cycles). In a box: a short U.FL → SMA pigtail
  through the wall, whip outside, away from metal. Cable loss eats range;
  keep it short.

## 6. Heat

- **Sense + camera runs warm** (forum: 55–62 °C streaming; module spec
  −40…65 °C). Vent the enclosure, keep the camera duty low, and keep
  temperature sensors far from the XIAO (ours: the SHT40 at the other end of
  the board).

## 7. Checklist for a new carrier

1. Footprint from Seeed OPL; pad diff against it; pin 1 / USB end on the silk.
2. SMD mount: no vias, no pour under the underside pads.
3. 5V pin fed through a Schottky, ≤ 5.5 V, from a soft-start regulator.
4. Bulk + ceramic on the 5 V entry; heavy 3V3 loads off the module's buck.
5. Console off D6/D7 if they carry a bus; RTC pads for wake inputs.
6. Sense: decide SD vs. D8–D10, and note J3.
7. USB-C (and the Sense SD) flush with the box wall; reach to BOOT/RESET.
8. JLC: C20467913 rotation + origin correction, checked in the preview; stock.

## The checklist applied to our boards (2026-10-31)

| # | rev4.3 (ordered) | garden g1 |
| --- | --- | --- |
| 1 Footprint | `XIAO_DIP14` diffed against Seeed's DIP in the reviews (the mirrored first version was caught there). The BAT+ pogo J3 lands 0.03 mm from Seeed's BAT+ pad (OPL pad 23, the one away from USB) | `XIAO_DIP14` (tht) + `XIAO_ESP32S3_SMD` from Seeed OPL pads 1–14 (smd), both diffed |
| 2 Underside | On headers, 2.5 mm up. Under the module only the pogo pin and the BAT+ wire hole, on purpose | smd: no vias, no pour under the bare pads; tht: on headers |
| 3 5V pin | Boost TPS61023 (4.95 V, soft start) → SS34 → ≈ 4.6 V on VBUS, JP5 path. Or BAT+ from SYS (BQ25798). Slow-rise risk only without a cell on a weak panel at dawn; run it with the cell | TPS54202 (5.18 V, soft start) → SS34 → ≈ 4.9 V |
| 4 Bulk / 3V3 | +5V 2 × 22 µF + 100 nF; SYS 4 × 22 µF + 10 µF + 100 nF (C45783 is a 25 V part: "10V" in the BOM text is only a label). 3V3 from the module: sensors, TCA9534, SC16IS740 + oscillator, OLED, PIR, plus the **EXT header's 3V3 pin**: keep add-ons there to tens of mA | 3 × 22 µF + 100 nF on +5V; 3V3 loads small (sensors, expander, OLED) |
| 5 D6/D7, wake | I²C on D6/D7 (console off UART0). Wake inputs REED D0, PIR D1, BUTTON D4, IRQ D5: all RTC pads | I²C on D6/D7; button D3 = RTC |
| 6 Sense SD | D8–D10 left to the microSD (not wired) | AUX D8–D10 on a header: free without a card; J3 noted |
| 7 USB / SD / buttons | **XIAO in the middle of the board, behind the faceplate (camera + IR ring).** USB-C, the microSD and BOOT/RESET are reachable only with the faceplate off. Fine for an OTA-only field unit; flashing and card swaps are bench jobs | PCB end flush with the left edge: USB-C and the Sense SD stick out ≈ 1.5 mm |
| 8 JLC | XIAO hand-fitted, not in the CPL | smd: C20467913 + rotation/origin correction, checked in JLC's preview |
| Radio | Sense U.FL antenna inside the (wooden) box; the MeshCore radio XIAO has its own | U.FL; in a closed box, an SMA pigtail through the wall |
| Heat | SHT40 on the back ≈ 16 mm from the module edge: it reads box temperature, warmed by the Sense; the outdoor SHT41 on Qwiic is the real outside value | SHT40 at the far end, ≈ 70 mm from the XIAO |

Nothing on rev4 needs a change before bring-up. Things to note at bring-up:
measure the Sense's warming of the inside SHT40, and keep EXT-header 3V3
add-ons small.

## Sources

- [Seeed wiki: XIAO ESP32S3 Sense microSD / J3](https://wiki.seeedstudio.com/xiao_esp32s3_sense_filesystem/)
- [Seeed wiki: pin multiplexing](https://wiki.seeedstudio.com/xiao_esp32s3_pin_multiplexing/)
- [Seeed wiki: Wi-Fi usage (U.FL antenna)](https://wiki.seeedstudio.com/xiao_esp32s3_wifi_usage/)
- [Seeed OPL KiCad library (XIAO footprints)](https://github.com/Seeed-Studio/OPL_Kicad_Library/tree/master/Seeed%20Studio%20XIAO%20Series%20Library)
- [Seeed blog: Schottky against backfeeding on a XIAO expansion board](https://www.seeedstudio.com/blog/2025/11/24/designing-a-xiao-expansion-board-using-a-schottky-diode-to-prevent-power-backfeeding/)
- [Seeed forum: external power on the 5V pin doesn't start](https://forum.seeedstudio.com/t/external-power-to-the-5v-pin-does-not-work-for-xiao-esp32-s3-and-xiao-esp32-c3/283702/10)
- [Core Electronics forum: SGM40567 on VBUS, cap ratings](https://forum.core-electronics.com.au/t/seeed-studio-xiao-esp32s3-ss113991114/20059)
- [Core Electronics forum: diodes for powering the XIAO S3](https://forum.core-electronics.com.au/t/diodes-for-powering-esp32s3-xiao/21715)
- [openelab wiki: 3V3 700 mA](https://wiki.openelab.io/seeed-studio/xiao-esp32s3)
- [Seeed forum: XIAO S3 regulator under load](https://forum.seeedstudio.com/t/xiao-s3-low-performance-voltage-regulator/280201)
- [Seeed forum: Sense camera overheating](https://forum.seeedstudio.com/t/my-xiao-esp32s3-with-camera-attached-is-overheating/276523)
- [Seeed forum: deep-sleep current](https://forum.seeedstudio.com/t/xiao-esp32-c3-and-esp32-s3-deep-sleep-current-high/284207)
- [Espressif: ESP32-S3 boot mode selection](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/boot-mode-selection.html)
- [esp32.com: GPIO current limits](https://esp32.com/viewtopic.php?p=25550)
- [EEVblog: reducing ESP32-S3 current peaks during Wi-Fi](https://www.eevblog.com/forum/projects/reducing-esp32-s3-current-peaks-during-wifi/)
- [JLCPCB: designing an ESP32 module PCB (castellations, fillets)](https://jlcpcb.com/blog/how-to-design-an-esp32-s2-module-pcb)
- [EEVblog: castellated module assembly problems](https://www.eevblog.com/forum/manufacture/castellated-holes-module-assembly-problems/)
- [Adafruit CircuitPython PR: XIAO S3 Plus pads / B2B](https://github.com/adafruit/circuitpython/pull/10701)
- [laurigates/mcu-tinkering-lab #767 (XIAO S3 socket footprint)](https://github.com/laurigates/mcu-tinkering-lab/issues/767)
- [brockventures/gotchi #57 (Sense flat on a JLC carrier)](https://github.com/brockventures/gotchi/issues/57)
