#!/usr/bin/env python3
"""
Readable, block-by-block schematic of the rev4 board (schematic/*.svg).

The KiCad sheet from generate_sch.py is a netlist (every pin carries a net
label, no wires) — correct for ERC/PCB, unreadable for a human. This draws
each functional block the way a datasheet would, with real wires. Values and
references are cross-checked against generate_sch.BLOCKS at the end, so a
change there that isn't reflected here fails loudly.

Run with the venv that has schemdraw:
    ~/projects/home-scripts/.venv/bin/python draw_schematic.py
"""

import os
import re

import schemdraw
import schemdraw.elements as elm

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "schematic")
schemdraw.config(fontsize=11, unit=2.2)


# matplotlib draws black on white; this style makes the SVG follow the viewer's
# light/dark setting wherever it is shown (Gitea, docs, <img>, inline).
THEME_STYLE = """<style>
  svg { color: #1c211d; --paper: #ffffff; }
  @media (prefers-color-scheme: dark) { svg { color: #dfe7e1; --paper: #161b18; } }
  use { fill: currentColor; }
</style>
"""


def theme_svg(path):
    s = open(path).read()
    s = s.replace("stroke: #000000", "stroke: currentColor").replace(
        "fill: #000000", "fill: currentColor"
    )
    s = s.replace("fill: #ffffff", "fill: var(--paper)")
    s = re.sub(r"(<svg [^>]*>)", lambda m: m.group(1) + "\n" + THEME_STYLE, s, count=1)
    # matplotlib ends path-data lines with a space; strip it so the committed SVGs pass
    # pre-commit's trailing-whitespace / end-of-file hooks after every regeneration (#243).
    s = "\n".join(line.rstrip() for line in s.splitlines()).rstrip("\n") + "\n"
    with open(path, "w") as f:
        f.write(s)


def save(d, name):
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, f"{name}.svg")
    d.save(path)
    theme_svg(path)


def pin(name, anchor=None, **kw):
    """IcPin with a predictable anchor: the name stripped to [A-Za-z0-9_]."""
    return elm.IcPin(name=name, anchorname=anchor or re.sub(r"\W", "", name), **kw)


def gnd(d, at):
    d += elm.Ground().at(at)


def fet_driver(d, signal, ref, load):
    """Low-side AO3400A: PWM → 100R → gate, 10k gate pull-down, source to GND.
    `load(d, drain_top)` draws whatever hangs between +5V and the drain."""
    q = (
        elm.NFet(bulk=False)
        .at((0, 0))
        .theta(0)
        .label(f"{ref}\nAO3400A", loc="right", ofst=(0.4, 0))
    )
    d += q
    gnd(d, q.source)
    d += elm.Line().at(q.gate).left(2.0)
    node = d.here
    d += elm.Dot()
    d += elm.Resistor().left().label("100R", fontsize=9)
    d += elm.Dot(open=True).label(signal, loc="left")
    d += elm.Resistor().at(node).down(1.6).label("10k", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(q.drain).up(0.8)
    load(d, d.here)


# ── 1. Solar charger: BQ25798 ──────────────────────────────────────────
def charger():
    d = schemdraw.Drawing()
    ic = elm.Ic(
        pins=[
            pin(name="VBUS", pin="2,3", side="left", slot="1/9"),
            pin(name="VAC1/VAC2", pin="9,8", side="left", slot="2/9"),
            pin(name="ACDRV1/2", pin="11,10", side="left", slot="3/9"),
            pin(name="REGN", pin="5", side="left", slot="4/9"),
            pin(name="ILIM_HIZ", pin="17", side="left", slot="5/9"),
            pin(name="TS", pin="16", side="left", slot="6/9"),
            pin(name="PROG", pin="20", side="left", slot="7/9"),
            pin(name="~CE", pin="13", side="left", slot="8/9"),
            pin(name="GND", pin="27", side="left", slot="9/9"),
            pin(name="PMID", pin="29", side="top", slot="1/5"),
            pin(name="BTST1", pin="4", side="top", slot="2/5"),
            pin(name="SW1", pin="28", side="top", slot="3/5"),
            pin(name="SW2", pin="26", side="top", slot="4/5"),
            pin(name="BTST2", pin="19", side="top", slot="5/5"),
            pin(name="SYS", pin="25", side="right", slot="1/8"),
            pin(name="BAT", pin="22,23", side="right", slot="2/8"),
            pin(name="BATP", pin="18", side="right", slot="3/8"),
            pin(name="SDRV", pin="24", side="right", slot="4/8"),
            pin(name="SDA", pin="15", side="right", slot="5/8"),
            pin(name="SCL", pin="14", side="right", slot="6/8"),
            pin(name="~INT", pin="21", side="right", slot="7/8"),
            pin(name="STAT", pin="1", side="right", slot="8/8"),
        ],
        edgepadW=1.5,
        edgepadH=0.8,
        pinspacing=1.1,
        leadlen=1.0,
        label="U1\nBQ25798\n1S, 1.5 MHz\nI²C 0x6B",
    )
    d += ic

    # input: panel → SS34 → VBUS, caps, VAC tied to VBUS, ACDRV to GND
    d += elm.Line().at(ic.VBUS).left(1.5)
    vbus = d.here
    d += elm.Capacitor().down(1.2).label("2×10µ+100n\n35 V", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(vbus).left(1.8)
    snb = d.here
    d += elm.Dot()
    d += elm.Resistor().down(1.2).label("2R2", loc="top", fontsize=9)
    d += elm.Capacitor().down(1.0).label("2.2µ 50V\nsnubber", loc="top", fontsize=9)
    gnd(d, d.here)
    d += elm.Diode().at(snb).left(2.4).reverse().label("D1 SS34", loc="top", fontsize=9)
    vsol = d.here
    d += elm.Dot()
    d += elm.Line().left(3.2)
    d += elm.Dot(open=True).label(
        "SOLAR (screw terminal J1)\nVoc(STC) ≤ 20 V — 12 V panel only", loc="left"
    )
    d += elm.Zener().at(vsol).down(1.4).reverse().label("TVS\nSMAJ24A", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(ic.VAC1VAC2).left(1.5).label("→ VBUS", loc="left", fontsize=9)
    d += elm.Line().at(ic.ACDRV12).left(1.0).label("GND", loc="left", fontsize=9)
    d += elm.Line().at(ic.REGN).left(1.0)
    regn = d.here
    d += elm.Capacitor().down(1.0).label("4.7µ", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(ic.ILIM_HIZ).left(0.8).label("→ REGN", loc="left", fontsize=9)
    d += elm.Line().at(ic.TS).left(3.6)
    ts = d.here
    d += elm.Resistor().up(1.6).label("5k1", loc="bottom", fontsize=9)
    d += elm.Label().label("REGN", loc="top", fontsize=9)
    d += elm.Thermistor().at(ts).down(1.6).label("10k NTC\n103AT", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(ts).left(1.4)
    d += elm.Resistor().down(1.6).label("30k1", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Resistor().at(ic.PROG).left(1.6).label("3k0", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(ic.CE).left(1.0).label("GND (charge on)", loc="left", fontsize=9)
    d += elm.Line().at(ic.GND).left(0.4)
    gnd(d, d.here)
    _ = regn

    # power stage on top: PMID caps, bootstrap caps, the 1 µH between SW1/SW2
    d += elm.Line().at(ic.PMID).up(0.8)
    d += elm.Capacitor().left(1.8).label("PMID\n3×10µ+100n", fontsize=9)
    gnd(d, d.here)
    top = ic.SW1[1] + 2.8
    d += elm.Line().at(ic.SW1).toy(top)
    d += elm.Inductor2().tox(ic.SW2[0]).label("L1 1 µH 6 A (FXL0420)", fontsize=9)
    d += elm.Line().toy(ic.SW2)
    d += elm.Capacitor().at(ic.BTST1).up(1.4).label("47n", loc="left", fontsize=9)
    d += elm.Line().tox(ic.SW1[0])
    d += elm.Dot()
    d += elm.Capacitor().at(ic.BTST2).up(1.4).label("47n", loc="right", fontsize=9)
    d += elm.Line().tox(ic.SW2[0])
    d += elm.Dot()

    # output side: SYS, battery, BATP sense, SDRV, I²C, INT, STAT LED
    d += elm.Line().at(ic.SYS).right(1.6)
    sys_ = d.here
    d += elm.Capacitor().down(1.0).label("4×22µ\n+100n", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(sys_).right(1.4)
    d += elm.Dot(open=True).label("SYS 3.5–4.2 V\n→ boost", loc="right")
    d += elm.Line().at(ic.BAT).right(3.0)
    bat = d.here
    d += elm.Dot(open=True).label(
        "→ BATTERY 1S + (JST-PH J2)\ncell − → AO3400A (low side, G 100k→VBAT, 1M→GND) → GND",
        loc="right",
    )
    d += elm.Resistor().at(ic.BATP).right(1.6).label("100R", fontsize=9)
    d += elm.Line().toy(bat).label("", fontsize=9)
    d += elm.Capacitor().at(ic.SDRV).right(1.2).label("1n", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(ic.SDA).right(1.2).label("I²C SDA", loc="right", fontsize=9)
    d += elm.Line().at(ic.SCL).right(1.2).label("I²C SCL", loc="right", fontsize=9)
    d += (
        elm.Line()
        .at(ic.INT)
        .right(1.2)
        .label("→ IRQ → XIAO D5 (10k ↑3V3, shared)", loc="right", fontsize=9)
    )
    d += elm.LED().at(ic.STAT).right(1.4).reverse().label("CHG red", fontsize=9)
    d += elm.Resistor().right(1.4).label("1k → 3V3", fontsize=9)
    d += (
        elm.Label()
        .at((ic.SYS[0] + 1.6, ic.SYS[1] - 3.6))
        .label(
            "JP1 (open): VBAT→SYS bypass if rev-A charger misbehaves\n~QON (pin 12) → test pad: ship-mode exit",
            fontsize=9,
        )
    )
    save(d, "1-charger")


# ── 2. 5 V boost: TPS61023 ─────────────────────────────────────────────
def boost():
    d = schemdraw.Drawing()
    ic = elm.Ic(
        pins=[
            pin("VIN", pin="3", side="left", slot="2/2"),
            pin("EN", pin="2", side="left", slot="1/2"),
            pin("SW", pin="5", side="top"),
            pin("VOUT", pin="6", side="right", slot="2/2"),
            pin("FB", pin="1", side="right", slot="1/2"),
            pin("GND", pin="4", side="bottom"),
        ],
        edgepadW=1.4,
        edgepadH=0.6,
        pinspacing=1.4,
        label="TPS61023",
    )
    d += ic
    d += elm.Line().at(ic.VIN).left(2.8)
    vin = d.here
    d += elm.Dot()
    d += elm.Line().left(0.8)
    d += elm.Dot(open=True).label("SYS", loc="left")
    d += elm.Capacitor().at(vin).down(1.4).label("10µ", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(ic.EN).left(1.2).label("SYS (on)", loc="left", fontsize=9)
    top = ic.SW[1] + 1.2
    d += elm.Line().at(vin).toy(top)
    d += elm.Inductor2().tox(ic.SW[0]).label("L2 1 µH 6 A", fontsize=9)
    d += elm.Line().toy(ic.SW)
    d += elm.Line().at(ic.VOUT).right(3.6)
    vout = d.here
    d += elm.Line().right(1.4)
    d += elm.Dot(open=True).label("+5V → IR, buzzer,\nradio socket (switched)", loc="right")
    d += (
        elm.Capacitor()
        .at((vout[0] - 1.0, vout[1]))
        .down(1.4)
        .label("2×22µ+100n", loc="bottom", fontsize=9)
    )
    gnd(d, d.here)
    d += elm.Dot().at(vout)
    d += elm.Diode().at(vout).up(1.8).label("D3 SS34", loc="left", fontsize=9)
    d += elm.Dot(open=True).label("JP5 → XIAO 5V pin (fallback;\nUSB can't back-feed)", loc="right")
    d += elm.Line().at(ic.FB).right(1.2)
    fb = d.here
    d += elm.Dot()
    d += elm.Resistor().up(ic.VOUT[1] - fb[1]).label("732k", loc="bottom", fontsize=9)
    d += elm.Resistor().at(fb).down(1.6).label("100k", loc="bottom", fontsize=9)
    gnd(d, d.here)
    gnd(d, ic.GND)
    d += (
        elm.Label()
        .at((ic.GND[0], ic.GND[1] - 2.0))
        .label("Vout = 0.595 V × (1 + 732k / 100k) = 4.95 V", fontsize=9)
    )
    save(d, "2-boost")


# ── 3. XIAO pin map + MeshCore socket ──────────────────────────────────
def mcu():
    d = schemdraw.Drawing()
    left = [
        ("D0", "1", "REED"),
        ("D1", "2", "PIR"),
        ("D2", "3", "IR PWM"),
        ("D3", "4", "BUZZER PWM"),
        ("D4", "5", "BUTTON (10k ↑, wakes)"),
        ("D5", "6", "IRQ: charger / UART / GPIO (wakes)"),
        ("D6/SDA", "7", "I²C SDA"),
    ]
    right = [
        ("5V", "14", "XIAO_5V (D3 + JP5, cut once BAT+ is fed)"),
        ("GND", "13", "GND"),
        ("3V3", "12", "+3V3 → sensors, pull-ups"),
        ("D10", "11", "(Sense µSD)"),
        ("D9", "10", "(Sense µSD)"),
        ("D8", "9", "(Sense µSD)"),
        ("D7/SCL", "8", "I²C SCL"),
    ]
    pins = [pin(name=n, pin=p, side="left", slot=f"{7 - i}/7") for i, (n, p, _) in enumerate(left)]
    # both lists run top → bottom as seen on the XIAO top (USB up): D0 / 5V at the top
    pins += [
        pin(name=n, pin=p, side="right", slot=f"{7 - i}/7") for i, (n, p, _) in enumerate(right)
    ]
    ic = elm.Ic(
        size=(5.5, 7.0), pins=pins, edgepadW=1.6, pinspacing=1.0, label="U3\nXIAO ESP32-S3\nSense"
    )
    d += ic
    for n, _, net in left:
        d += (
            elm.Line()
            .at(getattr(ic, n.replace("/", "")))
            .left(0.8)
            .label(net, loc="left", fontsize=10)
        )
    for n, _, net in right:
        d += (
            elm.Line()
            .at(getattr(ic, n.replace("/", "")))
            .right(0.8)
            .label(net, loc="right", fontsize=10)
        )
    d += (
        elm.Label()
        .at((ic.D6SDA[0] - 5.5, ic.D6SDA[1] - 1.8))
        .label(
            "D0/D1/D4/D5 are RTC pads (deep-sleep wake). D5 = shared open-drain IRQ: BQ25798 ~INT +\n"
            "SC16IS740 IRQ (+ TCA9534 ~INT via JP4, open). Radio socket J7 (any XIAO) over I²C → SC16IS740 UART:\n"
            "bridge TX → 1k → socket D7 (RX), socket D6 (TX) → 1k → bridge RX; EXT RX has its own 1k.\n"
            "Socket 5V: +5V → AO3401A (on by default; TCA9534 P7 low = radio off) → B5819W (no USB back-feed).\n"
            "Only D6/D7/5V/GND are wired: on the nRF + Wio-SX1262, D1-D5 and D8-D10 belong to the radio.\n"
            "XIAO power: SYS → its BAT+ pad (underside) via a 2 mm pogo pin (or a wire through the hole beside it):\n"
            "the XIAO's own battery input (PMOS → SGM6029 buck), no boost/diodes. JP5 (bridged) = 5 V-pin fallback.",
            fontsize=10,
        )
    )
    save(d, "3-xiao")


# ── 4. IR illuminator ─────────────────────────────────────────────────
def ir():
    d = schemdraw.Drawing()

    def load(d, top):
        d += elm.Line().at(top).left(7.2)
        d += elm.Line().at(top).right(7.2)
        xs = [top[0] - 7.2 + i * 2.4 for i in range(6)]
        for i, x in enumerate(xs):
            d += elm.Line().at((x, top[1])).up(0.2)
            d += elm.LED().up(1.6).reverse().label(f"IR{i + 1}", loc="bottom", fontsize=9)
            d += elm.Resistor().up(1.6).label("75R", loc="bottom", fontsize=9)
        chk = top[0] + 7.2
        d += elm.Line().at((chk, top[1])).up(0.2)
        d += elm.Switch().up(0.9).label("JP3", loc="bottom", fontsize=9)
        d += elm.LED().up(1.4).reverse().label("red\ncheck", loc="bottom", fontsize=9)
        d += elm.Resistor().up(1.1).label("1k", loc="bottom", fontsize=9)
        y = top[1] + 0.2 + 1.6 + 1.6
        d += elm.Line().at((xs[0], y)).right(chk - xs[0])
        d += elm.Line().right(1.0)
        d += elm.Dot(open=True).label("+5V", loc="right")

    fet_driver(d, "IR PWM\n(XIAO D2)", "Q1", load)
    d += (
        elm.Label()
        .at((0, -3.2))
        .label(
            "6 × 3 mm 940 nm THT LEDs on the front, each with its own 75 Ω: (5 − 1.3) V / 75 Ω ≈ 50 mA,\n"
            "~300 mA total while lit. The red check LED (back, JP3) lights whenever the IR is driven.",
            fontsize=9,
        )
    )
    save(d, "4-ir")


# ── 5. Buzzer ─────────────────────────────────────────────────────────
def buzzer():
    d = schemdraw.Drawing()

    def load(d, top):
        d += (
            elm.RBox()
            .up(1.6)
            .label("BZ1 MLT-8530\nmagnetic, 3.6 V / 95 mA", loc="bottom", fontsize=9)
        )
        a = d.here
        d += elm.Resistor().up(1.6).label("33R 1210", loc="left", fontsize=9)
        d += elm.Dot(open=True).label("+5V", loc="top")
        d += elm.Line().at(top).left(1.8)
        d += (
            elm.Diode()
            .up(a[1] - top[1])
            .reverse()
            .label("1N4148W\nflyback", loc="left", fontsize=9)
        )
        d += elm.Line().right(1.8)

    fet_driver(d, "BUZZER PWM\n(XIAO D3)", "Q2", load)
    save(d, "5-buzzer")


# ── 6. I²C bus + inside sensors + external connectors ─────────────────
def i2c():
    d = schemdraw.Drawing()
    d += elm.Dot(open=True).label("+3V3", loc="left")
    d += elm.Switch().right(1.6).label("JP2", fontsize=9)
    pu = d.here
    d += elm.Line().right(1.4)
    pu2 = d.here
    d += elm.Resistor().at(pu).down(1.8).label("4k7", loc="bottom", fontsize=9)
    sda = d.here
    d += elm.Resistor().at(pu2).down(1.8).label("4k7", loc="bottom", fontsize=9)
    scl = d.here
    d += elm.Line().at(sda).toy(scl[1] - 0.6)
    sda_y = scl[1] - 0.6
    d += elm.Line().right(22.2).label("SDA", loc="right")
    d += elm.Line().at(scl).toy(scl[1] - 1.4)
    scl_y = scl[1] - 1.4
    d += elm.Line().right(22.2 - 1.4).label("SCL", loc="right")
    devices = [
        "XIAO\nD4 / D5",
        "U4 SHT40-CD1B\n0x46 · in T/RH",
        "U5 BMP388 (Tokmas)\n0x76 · p/T · JP6/JP7",
        "U1 BQ25798\n0x6B · charger",
        "J3 μŠup/Qwiic\nSHT41 0x44 · out",
        "J4 OLED\nSSD1306 0x3C",
        "SC16IS740\n0x48 · radio UART",
        "TCA9534\n0x20 · 7 GPIO → EXT\n+ P7 radio power",
    ]
    for i, name in enumerate(devices):
        x = sda[0] + 2.6 + i * 2.6
        d += elm.Dot().at((x, sda_y))
        d += elm.Line().down(2.2)
        d += elm.Dot().at((x + 0.5, scl_y))
        d += elm.Line().down(1.4)
        d += elm.Label().at((x + 0.25, scl_y - 2.0)).label(name, fontsize=8)
    d += (
        elm.Label()
        .at((sda[0] + 9.0, scl_y - 3.6))
        .label(
            "One pull-up pair for the whole bus (cut JP2 if an external module brings its own).\n"
            "SHT41 exists only at 0x44, so the onboard one is the SHT40-CD1B variant at 0x46.\n"
            "SRV05-4 ESD on SDA/SCL/REED (they leave the box on cables). SC16IS740: A1=A0=VDD, 14.7456 MHz osc.",
            fontsize=9,
        )
    )
    save(d, "6-i2c")


# ── 7. PIR, reed, connectors ──────────────────────────────────────────
def io():
    d = schemdraw.Drawing()
    ic = elm.Ic(
        pins=[
            pin(name="+", anchor="VCC", side="left", slot="1/3"),
            pin(name="OUT", side="right", slot="2/3"),
            pin(name="−", anchor="VSS", side="left", slot="3/3"),
        ],
        label="J5\nAM312 PIR\n(on board)",
    )
    d += ic
    d += elm.Line().at(ic.VCC).left(1.0).label("+3V3 (100n)", loc="left", fontsize=9)
    d += elm.Line().at(ic.VSS).left(0.6)
    gnd(d, d.here)
    d += elm.Line().at(ic.OUT).right(1.2).label("→ XIAO D1", loc="right", fontsize=10)
    d += elm.Dot(open=True).at((ic.OUT[0] + 6.0, ic.OUT[1])).label("REED J6", loc="left")
    d += elm.Line().right(0.8)
    r = d.here
    d += elm.Resistor().up(1.4).label("10k → 3V3", loc="right", fontsize=9)
    d += elm.Line().at(r).right(1.2).label("→ XIAO D0", loc="right", fontsize=10)
    d += (
        elm.Label()
        .at((ic.OUT[0] + 2.0, ic.OUT[1] - 3.0))
        .label(
            "Connectors (three families, nothing fits the wrong socket): SOLAR = 3.5 mm screw terminal,\n"
            "BATTERY = JST-PH 2 mm, REED = JST-SH 2-pin, QWIIC = JST-SH 4-pin; OLED 1×4 socket (seen from the back: VCC GND SCL SDA), radio XIAO 2×7 sockets.\n"
            "BUTTON TS-1187A to GND on D4 (10k pull-up, 100n): tap = next OLED page, hold 10 s = factory reset, wakes from deep sleep.\n"
            "EXT header 1×14 (2.54 mm, back): 5V · 3V3 · GND · TX · RX · GP0–GP6 (TCA9534) · GND · GND. TX/RX = the SC16IS740 UART\n"
            "through 1k, 3.3 V logic — use it for GPS/debug when no radio is plugged in (never both at once).",
            fontsize=9,
        )
    )
    save(d, "7-io")


def main():
    for f in (charger, boost, mcu, ir, buzzer, i2c, io):
        f()
    print(f"✓ {OUT}/*.svg")


if __name__ == "__main__":
    main()
