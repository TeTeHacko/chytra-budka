# Hardware — boards

Every board the project has. The newest are generated from Python scripts
(KiCad 10) and assembled by JLCPCB.

| Board | What it is | Size, layers | Status | Per board, incl. VAT | Docs |
| --- | --- | --- | --- | --- | --- |
| **rev3.2** | Breadboard / hand-wired modules: XIAO ESP32-S3 Sense + WaveShare modules | — | On the bench (`ex01`). The field unit `ex02` now runs on rev4.3 board #3, see [Built units](#built-units) | parts list in [SHOPPING.md](../../SHOPPING.md) | [Overview](README.md), [WIRING.md](../../WIRING.md) |
| **rev4.3** | All-in-one solar board: BQ25798 MPPT charger, 1S cell, 5 V boost, IR LEDs, buzzer, PIR, MeshCore radio socket, sensors | 60.5 × 58 mm, 4 layers | **rev4.3 ordered 2026-10-30** (git tag `hw/rev4.3`), ships ≈ 2026-11-05. The repo now holds rev4.4: silkscreen only, not ordered | **€45.68** (≈ 1 113 Kč), paid | [Board](rev4/README.md), [parts to buy](rev4/PARTS_ORDER.md), [firmware port](../REV4_PORT.md), [bring-up](BRINGUP.md) |
| **garden g1** (THT) | Balcony strip: 12 V in, 4 switched Grove soil-probe ports, 3 pump outputs, water level; XIAO **Sense** on headers, hand-fitted (camera possible) | 100 × 38 mm, 4 layers | Designed, reviewed (3 reviewers) and routed (DRC clean), **order after rev4 bring-up** | **≈ €23.18** (≈ 565 Kč) + the XIAO, estimate | [Plan and board](garden/PLAN.md) |
| **garden g1-smd** | Same circuit, plain XIAO ESP32-S3 **soldered flat by JLC** (no camera, no hand soldering on the XIAO) | 100 × 38 mm, 4 layers | Same layout as THT except the XIAO, reviewed, DRC clean, **order after rev4 bring-up** | **≈ €35.36** (≈ 861 Kč) with the XIAO, estimate | [Plan and board](garden/PLAN.md) |

## Built units

What is actually fitted on each assembled board. Owner's facts of 2026-11-09,
plus the bring-up record in #57. Every rev4.3 board has the JLC-assembled parts
(charger, boost, sensors, UART bridge, expander, buzzer); the table lists the
hand-fitted parts and the known faults.

| Unit | Device id | XIAO | PIR (D1) | Front LEDs (D2) | Faults / notes |
| --- | --- | --- | --- | --- | --- |
| rev4.3 **#1** | `cb-ex05` | ESP32-S3 Sense | **none** | none | Nothing hand-fitted but the XIAO (no PIR, OLED, radio or pogo pin). U2 (boost) burnt and shorted: +5V → GND 2 Ω, +5V ↔ SYS 0 Ω, so buzzer, IR, D11 and the radio's 5 V are dead. U1 (BQ25798) never ACKs at 0x6B. No SD card. **Permanent 2nd bench + rev4 HIL target** (owner, 2026-11-09): USB only, J1 and cell stay unplugged, HIL pin rules in #181. |
| rev4.3 **#2** | `cb-ex04` | ESP32-S3 Sense | AM312 | **white LEDs** in place of the six IR LEDs | Visible light, not IR. The 75 Ω per LED stays: (5 V − ~3.0 V) / 75 Ω ≈ 27 mA each, ≈ 160 mA total (arithmetic with a typical white Vf, not measured). Check that against the LEDs' rating. **Security (eFuses, read 2026-11-11 with `esptool get-security-info`):** Secure Boot v2 on (BLOCK_KEY0 digest, key 1+2 revoked), Secure Download Mode on, JTAG off, Flash Encryption off, BLOCK_KEY5 = HMAC_UP (NVS encryption). Signed images only — never USB-flash an unsigned build. On USB (hub 7-1 port 1) since 2026-11-11 for serial logs, with 12 V on J1 (D4 blocks back-feed, hw); plugging it in hot browned the XIAO out once (boot journal 23:50). |
| rev4.3 **#3** | `cb-ex02` (field) | ESP32-S3 Sense | AM312 | **not fitted yet** (IR LEDs later) | Field unit, OTA-only. 12 V on J1, no cell. HW Secure Boot v2. |
| rev3.2 bench | `cb-ex01` | ESP32-S3 Sense | yes | not recorded | Hand-wired modules, see [WIRING.md](../../WIRING.md) (D2 = IR PWM in the design; whether IR LEDs are fitted on the bench isn't recorded). |

Device ids: the rev4.3 boards from #57 (board #2 = `cb-ex04`, board #3 =
`cb-ex02`); all three report `state/cfg/board = rev4`. The AM312 sits in a
1×3 female socket, so a PIR can move between boards; #57 logged one on board
#1 on 2026-11-06, which is no longer there.

## Cost per board

Both boards on the same basis: 5 assembled boards from JLC (economic PCBA,
DHL Express, DDP), shipping included, in EUR, divided by 5.

| | rev4.3 | garden g1 (THT) | garden g1-smd |
| --- | ---: | ---: | ---: |
| Source | real order 2026-10-30 | JLC quote 2026-10-30 | JLC quote 2026-10-30 |
| XIAO included | no | no | **yes** (plain S3, €9.04 each at JLC) |
| 5 boards, excl. VAT (PCB + PCBA + shipping) | €180.75 | €91.73 | €139.90 |
| 5 boards, incl. VAT, duty and the DDP fee | €228.41 | ≈ €115.92 | ≈ €176.79 |
| **Per board, excl. VAT** | **€36.15** (≈ 881 Kč) | **€18.35** (≈ 447 Kč) | **€27.98** (≈ 682 Kč) |
| **Per board, incl. VAT** | **€45.68** (≈ 1 113 Kč) | **≈ €23.18** (≈ 565 Kč) | **≈ €35.36** (≈ 861 Kč) |

**garden THT vs SMD, like for like (incl. VAT, per board):**

- **THT with a plain XIAO from a shop:** ≈ €23.18 + €8.75–10.95 (openelab,
  2026-10-30) ≈ **€31.9–34.1**, plus two header strips and your soldering.
- **SMD:** **≈ €35.36**, everything fitted.

The factory-fitted XIAO costs ≈ €1.2–3.4 more per board. You get no soldering on
the XIAO, but no camera and no swapping the module.

How the numbers were made:

- **rev4:** what JLC charged. The order was billed in USD; it is converted
  at JLC's own rate (goods + shipping $204.69 = the €180.75 quote, so
  1 USD = 0.883 EUR). A €8.91 coupon is already taken off.
- **garden:**
  - the quote with indicator LEDs (THT €70.85, SMD €119.02) plus the DHL estimate JLC shows
    (€20.88);
  - VAT, duty and the DDP fee in the same ratio as rev4 (×1.264);
  - no coupon.
- **CZK:** ČNB rate of 2026-10-30, 24.36 Kč/€.
- **Not included:** the XIAO in rev4 and garden THT, and the hand-soldered
  parts on every board (headers, sockets, terminals, IR LEDs). For rev4 those
  parts are about €1 per board.

## At a glance (JLC's renders of the gerbers)

| rev4.3 | garden g1 (THT) | garden g1-smd |
| --- | --- | --- |
| ![rev4.3 front, JLC render](rev4/jlc/jlc-gerber-front.jpg) | ![garden front, JLC render](garden/jlc/jlc-gerber-front.jpg) | ![garden smd front, JLC render](garden/jlc-smd/jlc-gerber-front.jpg) |
| ![rev4.3 back, JLC placement preview](rev4/jlc/jlc-placement-back.jpg) | ![garden back, JLC placement preview](garden/jlc/jlc-placement-back.jpg) | ![garden smd back, JLC placement preview](garden/jlc-smd/jlc-placement-back.jpg) |

## Shared between the generated boards

- **XIAO carrier design notes** (mounting, underside pads, power, pins, radio, heat, checklist): [XIAO_CARRIER.md](XIAO_CARRIER.md).

- **Footprints and symbols** live in `rev4/rev4.pretty` and `rev4/rev4.kicad_sym`.
  The garden board uses them through `../rev4`.
- **XIAO footprint** `XIAO_DIP14` is shared too. It carries the XIAO's own
  headers (plastic between the boards, pins down through ours) and Seeed's
  Sense 3D model. `rev4/xiao_model.py` regenerates that model; it is not in
  git.
- **Shared blocks:** the I²C block (one 4k7 pull-up pair, SHT40 at 0x46,
  Tokmas pressure at 0x76 behind two solder jumpers) and the TCA9534 GPIO
  expander at 0x20.
  - These get proven on rev4 first. The garden board is ordered only after
    that.
- **Assembly:** everything assembled sits on the back, because JLC's
  economic PCBA is single-sided. THT parts are hand-soldered.

## Pipeline (same for rev4 and garden)

| Step | Command (in the board's directory) | Output |
| --- | --- | --- |
| Schematic | `python3 generate_sch.py` | `.kicad_sch` (netlist-style, every pin labelled) |
| Readable schematic | `~/projects/home-scripts/.venv/bin/python draw_schematic.py` | `schematic/*.svg` (light/dark aware) |
| Placement | `python3 generate_pcb.py` | `.kicad_pcb` |
| Routing | `python3 best_of.py 8` (generate + route, best of N) | `.kicad_pcb`, DRC score |
| Fab outputs | `python3 fab.py` | `fab/`: gerbers zip, `bom.csv`, `cpl.csv` |
| Wiki | `python3 tools/wiki_sync.py` (repo root) | this wiki, with fresh 3D renders |

Before ordering, always check JLC's placement preview for every polarized part
against KiCad pad 1. The rotation corrections live in `fab.py`
(`ROT_CORRECTION`).
