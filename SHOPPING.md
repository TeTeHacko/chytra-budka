# Shopping list (rev4)

What to buy to bring up and run the rev4.3 boards (5 pcs, JLC-assembled) and
rev4.4 when it comes. **In priority order: the first block blocks bring-up.**
Quantities are for **5 boards + spares**. Prices are rough, single-unit, CZK.
Sellers: local (VP Centrum / Svět žárovek, Litoměřice), LaskaKit, GME, TME,
AliExpress (3–6 weeks). The rev4.3 hand-solder parts with LCSC numbers are in
[firmware/hw/rev4/PARTS_ORDER.md](firmware/hw/rev4/PARTS_ORDER.md); why the safety items
are first: issue #57 (board #1 smoked twice).

## Inventory — bought, in the basket, still missing (pm, 2026-11-11)

Sources, read from the owner's logged-in browser: LaskaKit order history and
basket, AliExpress order history (last year), Seeed Studio orders (EU/DE
warehouse, no customs). GME has an empty basket; TME and JLC aren't logged in. Older or offline purchases aren't covered, so "on hand"
below is purchases minus what is fitted, not a drawer count.

**Bought:**

| Where, when | Item | Qty | Used / left |
| --- | --- | --- | --- |
| JLC, 2026-10-30 | rev4.3 boards, assembled | 5 | #1 ex05, #2 ex04, #3 ex02 (field); 2 not built up |
| AliExpress, 2026-05-07 | XIAO ESP32-S3 Sense (OV3660) | 2 | not recorded which boards carry them |
| Seeed (DE), 2026-07-09 | XIAO ESP32-S3 Sense + 2.4 GHz rod antenna | 3 + 3 | |
| Seeed (DE), 2026-07-09 | Meshtastic starter kit (T1000-E, Wio Tracker L1 Pro, SenseCAP Solar P1-Pro, charging puck) | 1 kit | MeshCore side, not budka parts |
| Seeed (DE), 2026-07-09 | Grove ultrasonic distance + Grove soil moisture | 1 + 1 | **budka** (owner, 11-11): the bench D0/D1 Grove sensors |
| Seeed (DE), 2026-07-24 | **XIAO nRF52840 + Wio-SX1262 kit** | 5 | **the radio XIAO for J9 (#57 item 4)**, confirmed by hw (#57, 5071): boards #2/#3 only, MeshCore env with the budka link on D6/D7. Kit antenna is U.FL; the Gizont SMA-male antennas need the row 18 pigtail. **None free** (owner, 11-11): all run MeshCore; x4 is shared on the breadboard. A J9 radio means buying another kit |
| Seeed (DE), 2026-07-24 | Meshtastic starter kit (T1000-E, 2× SenseCAP Solar P1-Pro) | 1 kit | MeshCore side |
| AliExpress, 2026-05-07 | AM312 PIR | 3 | on #2 and #3; 1 socketed spare |
| AliExpress, 2026-05-07 | SHT41 breakout | 5 | |
| AliExpress, 2026-05-07 | MAX17048 fuel gauge | 2 | |
| AliExpress, 2026-05-07 | IR LED 940 nm 3 mm | 10 | **lost** (owner, 11-11): can't be found, so row 13 is still to buy |
| AliExpress, 2026-05-07 | AO3400 SOT-23 | 100 | |
| AliExpress, 2026-05-07 | 2×18650 holder, PH2.0 leads (parallel) | 1 | 2 cells in parallel, not the 1-cell holder of row 3 |
| AliExpress, 2026-05-07 | lapel mic USB | 3 | |
| LaskaKit, 2026-10-17 | Gizont 868 MHz antenna 10 dBi (SMA male) | 2 | radio, needs the row 18 pigtail |
| LaskaKit, 2026-10-17 | INA226 module | 2 | |
| LaskaKit, 2026-10-17 | outdoor meteo SHT40 + BMP280 | 2 | |
| LaskaKit, 2026-10-17 | μŠup JST-SH 4-pin 5 cm | 4 | |
| LaskaKit, 2026-10-17 | heat-set inserts M2–M3 kit, LED kit 300 pcs (3/5 mm, visible), cable glands ×4, M3×8 screws ×30 | — | |

**LaskaKit basket now (1 318 Kč):**

| Item | Qty | Verdict |
| --- | --- | --- |
| IR LED **5 mm** 940 nm | 40 | **Keep** (owner, 11-11): he prints a faceplate for 5 mm. hw confirmed it fits (#57, 5083): 8 mm pitch, ~49 mA on the 75 Ω as before. They must stand straight, ~0.3 mm from the XIAO; dry-fit D6 and D9 against the camera first. In the faceplate, keep the LED tips below the lens front or give each LED its own wall. |
| AM312 PIR (restock ~11-12) | 5 | Fine for boards #4/#5 and spares. 3 would be enough. |
| Female socket 1×7 / 1×4 / 1×3 | 14 / 8 / 8 | OK: rows 5 and 15. |
| Male header 40P | 4 | OK: row 16. |
| μŠup 10 cm ×4, 20 cm ×2, to Dupont F ×3, to Dupont M ×2 | 11 | More than row 17 needs (4 already bought). Cheap, so keep or trim. |
| Dupont 40-wire M-M / M-F / F-F | 1 each | OK. |
| Resistor kit 400 pcs | 2 | One is probably enough. |

**Still missing, with what LaskaKit has in stock (11-11).** Dropped by the owner on 11-11: microSD (the old cards do for tests), USB power meter (3 on hand), power resistors and kynar (optional rework helpers).

| Row | Item | LaskaKit match | Qty |
| --- | --- | --- | --- |
| 1 | Fuse holder + 2 A fast fuse | "Držák pro trubičkové pojistky 5×20 mm s vodiči" 44 Kč + "Sada skleněných trubičkových pojistek 5×20 mm" 98 Kč. This is the 5×20 option the row allows. hw's MINI-blade spec on #57 is from GM/TME. LaskaKit's blade set is ATO, not MINI. | 2 holders + 1 set |
| 2 | Protected 18650 | **Not buying now** (owner, 11-11): 2× Patona Premium 18650 3500 mAh are ready for this. hw (#57, 5071): Patona's own listing says **unprotected** (~65 mm). Option: LaskaKit "Ochrana li-ion 18650 baterie 1S 3A" (48 Kč) in the cell lead adds the missing over-discharge cut-off; owner decides. The fuse (row 1) goes in anyway. | 1 protection board (option): one board covers both cells, which go in parallel on the AliExpress 2×18650 holder for one test board. **Bring both cells to the same voltage (±0.05 V) before you connect them in parallel.** |
| — | XIAO nRF52840 + Wio-SX1262 kit (J9 radio, #57 items 4–5) | Seeed DE (SKU 102010710, €11.99, no customs) | 1 |
| 3 | 1× 18650 holder with leads + JST-PH 2-pin leads | "Bateriový box 1x18650 drátové vývody" 12 Kč + "JST-PH-2 2mm 2pin konektor s vodiči" 8 Kč. **Not the "obracená polarita" one**; check J2 pin 1 = + with the meter. | 3 + 10 |
| 6 | OLED 0.96" I²C | LaskaKit OLED 128×64 0.96 I²C (LA141102W, SSD1315, white) 128 Kč; **in the basket 11-11**. hw (#57, 5087): the header order matches J6. **Cut its I2C_PULLUPS jumper before plugging it in.** Keep address 0x3C. fw: our init most likely works as-is; check page 1 on ex01 first. | 2 |
| 7 | Reed + JST-SH 2-pin lead | "JST-SH-2 1.0mm 2pin s 10cm vodiči" 4 Kč + reed MKA-14103 14 Kč | 5 + 5 |
| 8 | CC/CV buck with display | XY-SKxxH CC/CV LCD 5–36 V 398 Kč (or XL4015 CC/CV 78 Kč, without a display) | 1 |
| 18 | U.FL → SMA **female** 15 cm | "Pigtail U.FL/IPEX1 - SMA Female" 38 Kč. **Not the RP-SMA one.** | 2 |

## 1 · Needed before anything else is powered (blocks bring-up)

| # | Part | Qty | Search term / seller hint | ~Kč | Why / notes |
| - | ---- | --- | ------------------------- | --- | ----------- |
| 1 | **Inline fuse holder + fuses 1 A and 2 A** | 2 holders, 10 fuses of each | "pojistkové pouzdro do vodiče" + mini blade fuse 1 A / 2 A (GME, car shops); or a 5×20 mm in-line holder + 5×20 fast fuses | 80 | rev4.3 has **no cell current limit**: a cell goes on a board only through this fuse in its + lead (quick sheet, #57). |
| 2 | **Protected 18650 cells, button top, matched** | 3 | "18650 s ochranou PCB" — Samsung / LG / Panasonic with a protection PCB (GM, Nkon, Battery Shop) | 600 | The second protection layer (built-in 3–5 A cut-off). Protected cells are **~69–70 mm long**: the holder (row 3) must take 70 mm. Buy them as a matched set (same type and lot). |
| 3 | **1× 18650 holder with leads + JST-PH 2.0 2-pin pigtails** | 3 holders, 10 pigtails | "držák 18650 1x s kabelem", "JST PH 2.0 2pin kabel" (LaskaKit, AliExpress) | 150 | Connects to the board's J2 (JST-PH 2-pin). **Check the polarity with the meter: J2 pin 1 = "+"**. JST-PH pigtails come both ways round. |
| 4 | **USB charger ≥ 1 A (2 A better) + a cut USB cable or a USB-A → screw-terminal adapter** | 1–2 | any 5 V / 2 A wall charger; "USB A female screw terminal adapter" | 150 | J1 from 5 V for the first checks without the XIAO, and USB power for the XIAO. A PC port (500 mA) is too weak for IR + WiFi + buzzer at once. |
| 5 | **Female socket 1×7, 2.54 mm, 8.5 mm tall** | 24 (4 per board + spares) | LCSC **C22438157**; LaskaKit "dutinková lišta 7P"; VP D452B 8-pin cut to 7 | 200 | 2 per board for the **radio XIAO** (J9), 2 per board for the **main XIAO**: the XIAO plugs in, so no more solder joints on the XIAO (the intermittent BTN joint, flux on board #1). The XIAO needs its male pins (usually supplied). A socketed main XIAO sits ~8.5 mm higher, so recheck the faceplate. |
| 6 | **SSD1306 OLED 0.96" 128×64, I²C** | 2 | "OLED 0.96 SSD1306 I2C 4pin" (LaskaKit, AliExpress) | 150 | The bench one died. **The order on J6 is VCC GND SCL SDA**: modules with GND VCC also exist, so check before plugging in. |
| 7 | **Reed: JST-SH 1.0 mm 2-pin cable + reed switch** | 5 cables, 5 reeds | "JST SH 1.0 2pin cable 15cm" (AliExpress/TME), "jazýčkový kontakt NO" | 150 | The REED port (J8) is JST-SH 2-pin; none were on hand. rev4.4 adds solder holes next to it. |

## 2 · Bench testing (needed for a proper bring-up, not for the first beep)

| # | Part | Qty | Search term / seller hint | ~Kč | Why / notes |
| - | ---- | --- | ------------------------- | --- | ----------- |
| 8 | **Adjustable CC/CV buck module with display** | 1 | "CC CV step down display" — XY-S3580 / ZK-4KX / XL4015 module | 300 | The cheap stand-in for a lab supply: **current limit** for first power-ups (e.g. 3.8 V / 0.5 A on J2 instead of a cell). Fed from row 9. A USB-PD trigger has **no** current limit and is not a substitute. Set it **before** connecting the board. |
| 9 | **12 V / 1–2 A wall adapter + DC jack → screw terminal** | 1 | "12V 2A adaptér", "DC 5.5x2.1 svorkovnice" | 200 | Feeds row 8. Also directly into J1 (9–12 V gives the charger headroom that 5 V lacks). **Never above 20 V on J1.** |
| 10 | **Power resistors: 10 Ω ≥ 5 W, 47 Ω ≥ 0.5 W** | 2 + 2 | "výkonový rezistor 10R 5W", "47R 0.5W" (VP, GME) | 40 | 10 Ω = the boost load test (0.5 A, like the XIAO). 47 Ω = a cell through a resistor for a safe first look. |
| 11 | **USB power meter (inline, A and C)** | 1 | "USB tester voltmetr ampérmetr" | 150 | Shows what the board pulls from USB/J1. **It measures, it does not limit.** |
| 12 | **microSD ≤ 32 GB** | 5 | "microSD 32GB class 10" | 400 | One per XIAO Sense (FAT32). |

## 3 · Board hand-fit parts (per the rev4 boards; with LCSC codes in PARTS_ORDER.md)

| # | Part | Qty | Search term / seller hint | ~Kč | Notes |
| - | ---- | --- | ------------------------- | --- | ----- |
| 14 | AM312 PIR | 6 | LaskaKit / AliExpress "AM312" | 250 | Plugs into J7 (+ / OUT / −). SR602: check its pinout first. |
| 15 | Female socket 1×4 (OLED) and 1×3 (PIR) | 6 + 6 | VP D452 (cut), LaskaKit 4P/3P | 100 | |
| 16 | Male header 1×40 (EXT 1×14, J11 probe 1×2) | 3 strips | VP / LaskaKit "kolíková lišta 40P" | 30 | |
| 17 | Qwiic/μŠup JST-SH 4-pin cables | 4 | LaskaKit μŠup | 150 | Outdoor SHT41 / BMP388 on J5. |
| 18 | U.FL → SMA **female** pigtail 15 cm | 2 | LaskaKit (states it fits the Gizont 868 MHz SMA-male antenna) | 80 | Radio antenna. Not RP-SMA. |
| 19 | Kynar wire 30 AWG | 1 roll | "kynar wire 30awg" | 80 | Small reworks (U2 removal on #1, the BAT+ wire). |

## 4 · Later

| # | Part | Qty | Search term / seller hint | ~Kč | Notes |
| - | ---- | --- | ------------------------- | --- | ----- |
| 20 | Solar panel, 12 V class, **Voc(STC) ≤ 20 V**, 5–10 W | 1–5 | "solární panel 12V 10W" | 400 | A 20 V-class panel reaches ~23 V in frost, above the charger's 24 V limit with no margin. 12 V class only. |
| 21 | Hot-air station (cheap 858D class) | 1 | "horkovzdušná stanice 858D" | 900 | Only if SMD rework becomes routine (U2 on #1, a QFN reflow). |

**Assumed on hand:** multimeter, soldering iron, flux, isopropyl alcohol, USB-C
data cable, Dupont wires.

---

## rev3.2 parts list (history)

Plain BOM — source the parts wherever you like. Prices are **approximate EUR**
from budget module sellers (AliExpress-class, single-unit); shipping from Asia
commonly takes **3–6 weeks**, EU-warehouse listings cost a bit more and halve
the wait. The *search term* column identifies the exact part — some modules
have near-identical siblings that do NOT work (see notes).

### Bench minimum — runs the whole firmware on USB (~€28)

Camera, mic, PIR photo-trap, ambient sensing, MQTT/HA, IR night fill — powered
from USB-C, no solar chain, no enclosure.

| Part | Qty | Search term | ~€ | Notes |
| --- | --- | --- | --- | --- |
| Seeed XIAO ESP32-S3 **Sense** | 1 | "XIAO ESP32S3 Sense antenna connector" | 14 | The **Sense** variant (camera + PDM mic + microSD). Current listings ship the OV3660 camera even where the page says OV2640 — both fine, firmware expects OV3660. Get the U.FL-antenna variant. |
| SHT41 I²C breakout | 1 | "SHT41 breakout" | 6 | Harder to find than its siblings. SHT40 works with a ~1-line driver change, SHT31 needs ~10 lines — staying with SHT41 (accuracy, 0.4 µA idle) is recommended. |
| AM312 PIR mini | 1 | "AM312 PIR mini sensor" | 1.50 | 3.3 V, ~12 µA idle — the photo-trap trigger. |
| MAX17048 fuel gauge breakout | 1 | "MAX17048 lipo fuel gauge module" | 4 | True SOC % over I²C (0x36) — the hybrid power modes key off it. MAX17043 is the more common sibling; get the 17048. |
| 940 nm IR LED 3 mm | 1 (pack) | "940nm IR LED 3mm" | 1.50 | Night illumination invisible to birds. |
| AO3400 N-MOSFET SOT-23 | 1 (pack) | "AO3400 SOT-23" | 1 | IR LED driver (draws more than a GPIO can source). |
| 220 Ω resistor | 1 (pack) | — | 0.50 | IR LED series resistor. |
| microSD ≤32 GB | 1 | "32GB microSD class10" | 5 | FAT32, mounted via SDIO 1-bit. |

Assumed on hand: breadboard, Dupont F-F wires, USB-C cable.

### Outdoor additions — the enclosure stage (~+€12)

The weather shell for a deployed unit (still powered over USB — from a mains
adapter or a powerbank routed through the gland):

| Part | Qty | Search term | ~€ | Notes |
| --- | --- | --- | --- | --- |
| IP65 ABS enclosure 100×68×50 mm | 1 | "ip65 plastic enclosure 100x68x50" | 4 | Screw lid + gasket — the weather shell. |
| 2.4 GHz SMA dipole + U.FL→SMA pigtail | 1 | "2.4ghz antenna SMA dipole U.FL pigtail" | 4 | External bulkhead through the side wall — a U.FL grommet pass-through leaks and kinks. |
| M16 cable gland | 1 | "M16 IP68 cable gland nylon" | 0.60 | Power-cable entry. |
| Brass M3 heat-set inserts + stainless M3 screws | 10 | "brass M3 thread insert heat set" | 2 | Mounting box ↔ nest box + inner bracket. |
| Heatsink 4×4×2 mm + thermal pad | 1 | "ESP32 small heatsink 4mm" | 1.20 | The XIAO Sense SoC reaches ~64 °C bare while streaming. |

**Solar + battery:** a charging stage (MPPT charger + 18650 cells + panel) is
designed but **not yet built or validated** — this list deliberately doesn't
sell you parts for it. The measured power budget it has to satisfy is in
[firmware/POWER.md](firmware/POWER.md).


### Optional

| Part | Search term | ~€ | Notes |
| --- | --- | --- | --- |
| INA226 V/I monitor | "INA226 module" | 2 | Solar input telemetry — `ina226.c` gracefully skips if absent. |
| BMP388 / BME280 breakout | "BMP388 breakout" | 2–4 | Barometer on top of the SHT41. |
| DS18B20 waterproof probe | "DS18B20 waterproof" | 1 | External temperature on a long lead. |
| Capacitive soil moisture v2 | "capacitive soil moisture v2" | 2 | For a planter below the box. |
| Custom carrier PCB (JLCPCB + LCSC parts) | — | ~25 | Replaces the flying-lead spider — design + BOM in [firmware/hw/README.md](firmware/hw/README.md). |

**Totals:** bench ~€28 · +outdoor enclosure ~€12 · +carrier PCB ~€25.

### Design notes

rev3.2 dropped the external INMP441 mic — pin conflict with the SDIO microSD
slot — in favour of the XIAO Sense onboard PDM mic; SNR ~61 dB is fine for
BirdNET classification. The enclosure is a plain ABS IP65 box (UV-stable for
a decade+, unlike a printed PETG shell) with the antenna on an SMA bulkhead —
a U.FL pass-through grommet leaks and kinks.


### Bench prep checklist (before deployment)

1. **Test camera + PDM mic + WiFi on USB-C alone** before integrating anything.
1. **Insert the microSD** — verify the FAT32 mount (`sd:true` in `/selftest`).
1. **Flash with OTA enabled** so later updates don't need disassembly.
1. **Drill the IP65 box**: camera lens ~10 mm, PIR Fresnel ~8 mm, IR LED
   ~3.5 mm, SMA bulkhead, one cable gland, 2 mm drain hole on the bottom.
1. **Silicone-seal** the lens + gland; drop a **silica-gel sachet** inside
   before the final close.
1. **Check RSSI > −75 dBm** at the mounting spot before fully sealing.
