# rev4 — parts to buy (decision after 2026-11-03)

The boards are ordered at JLCPCB (5 pcs, economic PCBA, DHL Express DDP,
shipping ≈ 2026-11-05). Everything below is the hand-solder parts plus a
restock of the bench drawer. **Decide on or after 2026-11-03**, when LaskaKit
restocks the capacitor kit, the transistor kit and the U.FL pigtail (stock
watch is on for all three).

Two ways to buy it — the user prefers the local shop (VP Centrum + Svět žárovek,
Litoměřice, pick-up in person) over a webshop across the country.

## What the board itself needs (per board)

| Qty | What | Footprint / note |
| --- | ---- | ---------------- |
| 6 | IR LED 940 nm, **3 mm** | D5–D10, LED_D3.0mm; 75 Ω from 5 V → ~48 mA each |
| 2 | 1×7 female socket 2.54, ~8.5 mm | radio XIAO (MeshCore) — or an 8-pin cut to 7 |
| 1 | 1×4 female socket 2.54 | OLED |
| 1 | 1×3 female socket 2.54 | PIR (AM312 order: check the module's own pinout) |
| 1 | 1×14 male header 2.54 | EXT (cut from a 40-pin strip) |
| 2 | 1×7 male header 2.54 | XIAO, only if it came without pins |
| — | solar terminal 3.5 mm 2-pin | **optional** — the panel wires can be soldered straight into J1 |
| — | pogo pin 2 mm SMD (C2988082) | **optional** — BAT+ via a wire through J4 does the same |

## Option A — local: VP Centrum + Svět žárovek (Litoměřice)

Searched 2026-10-30 through their sites; prices incl. VAT.

| Qty | Item | Shop / code | Kč |
| --- | ---- | ----------- | -- |
| 40 | IR LED 3 mm 940 nm 50° 100 mW (Kingbright L-34F3BT) | Svět žárovek / L-34F3BT | ~320 |
| 1 | Resistor kit 0.25 W 1 Ω–10 MΩ, 1500 pcs | VP / H000B | 179 |
| 1 | Ceramic capacitor kit 2 pF–100 nF/50 V, 960 pcs | VP / J003A | 208 |
| 30 | BC337 NPN 0.8 A TO-92 | VP / BC337-16-LGE | 60 |
| 20 | BC327 PNP 0.8 A TO-92 | VP / BC327-16-DIO | 80 |
| 20 | BS170 N-MOSFET TO-92 | VP / BS170 | 120 |
| 50 | 1N4148 | VP | 50 |
| 30 | 1N4007 | VP / A045 | 60 |
| 20 | 1N5819 (DO-41) | VP / 1N5819-DC | 180 |
| 5 | PIR module **SR602** (2.7–12 V, Ø16 mm) instead of AM312 | VP / M356D | 320 |
| 14 | Female socket 8-pin (cut to 7) | VP / D452B | 112 |
| 10 | Female socket 4-pin (OLED; cut to 3 for the PIR) | VP / D452 | 60 |
| 1 each | Dupont 40× 20 cm M-M / M-F / F-F | VP / N460, N460B, N460A | 125 |

≈ 1 950 Kč. Alternatives for the IR LED: L-34F3C (5 Kč, 50 mA max — at the
limit at ~48 mA), Vishay TSAL4400 (13 Kč, better part, but 25° only).

Not available there:
- **μŠup / Qwiic JST-SH 4-pin cables** (only Pololu 6-pin) → LaskaKit.
- **40-pin male header** — not found by search; ask at the counter.
- **3.5 mm PCB screw terminal** (only 5 mm, doesn't fit J1) → solder the wires.
- **U.FL → SMA female pigtail for the Gizont antenna** — their O856 is an
  ESP8266 Wi-Fi antenna + pigtail with the SMA type unstated; Wi-Fi kits are
  usually **RP-SMA**, which does **not** mate with the Gizont (SMA male). Only
  buy it there if the pigtail end has a **socket** in the centre (SMA female;
  RP-SMA female has a pin).
- SR602: pinout not stated on the page — check VCC/OUT/GND against J7 before
  soldering (J7 follows the AM312 order).

## Option B — LaskaKit (cart already filled, account Tomas Herceg)

In the cart (1 318 Kč on 2026-10-30): 2× Soldered resistor kit 400 pcs, 5× AM312,
μŠup 4-pin cables (4× 10 cm, 2× 20 cm, 3× → dupont female, 2× → dupont male),
3× dupont 40-wire 20 cm, 40× IR LED **5 mm** 940 nm, female sockets 14× 7P,
8× 4P, 8× 3P, 4× gold 40-pin male header.

Waiting for (stock watch on, ≈ 2026-11-03): capacitor kit 10 nF–470 nF
(168 Kč), TO-92 transistor kit 300 pcs (198 Kč), **pigtail U.FL/IPEX1 – SMA
Female 15 cm (38 Kč) — LaskaKit states it fits the Gizont 868 MHz antenna
(SMA male)**. With these the cart passes 1 400 Kč → free shipping.

LaskaKit has no 3 mm IR LED (hence 5 mm — the new faceplate would need 5 mm
holes), no 3.5 mm terminal, no THT diodes and no 2 mm SMD pogo pin.

## Likely split

Local shop for everything it has (option A), plus from LaskaKit only what
Litoměřice lacks: the μŠup cables and the Gizont pigtail. Trim the LaskaKit
cart accordingly after 2026-11-03.
