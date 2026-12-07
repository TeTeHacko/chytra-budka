#!/usr/bin/env python3
"""
Readable, block-by-block schematic of the garden board (schematic/*.svg).

Same idea as ../rev4/draw_schematic.py: the KiCad sheet from generate_sch.py
is a netlist (net labels on every pin, no wires), fine for ERC/PCB and
unreadable for a human, so each block is drawn here with real wires.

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


def jumper(dr, label, direction="right", length=None, at=None):
    """One jumper position on a 2.54 mm header, drawn as a switch."""
    sw = elm.Switch()
    if at is not None:
        sw = sw.at(at)
    sw = getattr(sw, direction)(length) if length else getattr(sw, direction)()
    dr += sw.label(label, fontsize=9)


# ── 1. Power: 7–15 V in → TPS54202 buck → +5V ─────────────────────────
def power():
    d = schemdraw.Drawing()
    ic = elm.Ic(
        pins=[
            pin("VIN", pin="3", side="left", slot="2/2"),
            pin("EN", pin="5", side="left", slot="1/2"),
            pin("BOOT", pin="6", side="top", slot="1/2"),
            pin("SW", pin="2", side="top", slot="2/2"),
            pin("FB", pin="4", side="right", slot="1/2"),
            pin("GND", pin="1", side="bottom"),
        ],
        edgepadW=1.6,
        edgepadH=0.6,
        pinspacing=1.4,
        label="U1\nTPS54202\n4.5–28 V, 2 A\n500 kHz",
    )
    d += ic
    d += elm.Line().at(ic.VIN).left(1.6)
    vin = d.here
    d += elm.Dot()
    d += elm.Capacitor().down(1.4).label("2×10µ 35V\n+100n", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(vin).left(1.4)
    d += elm.Diode().left(2.2).reverse().label("SS34\nreverse pol.", loc="top", fontsize=9)
    d += elm.Line().left(2.4)
    d += elm.Dot(open=True).label("VIN terminal\n7–15 V (12 V supply)", loc="left")
    d += elm.Line().at(vin).up(2.2)
    d += elm.Dot(open=True).label("VIN → pumps (VPUMP jumper)", loc="top", fontsize=9)
    d += elm.Line().at(ic.EN).left(1.0).label("open = on", loc="left", fontsize=9)
    gnd(d, ic.GND)

    top = ic.SW[1] + 1.6
    d += elm.Capacitor().at(ic.BOOT).up(1.6).label("100n", loc="left", fontsize=9)
    d += elm.Line().tox(ic.SW[0])
    d += elm.Line().at(ic.SW).toy(top)
    d += elm.Dot()
    d += elm.Inductor2().right(4.0).label("L1 15 µH 2 A\nSWPA5040", fontsize=9)
    vout = d.here
    d += elm.Dot()
    d += elm.Line().right(3.0)
    out = d.here
    d += elm.Dot()
    d += elm.Line().right(1.2)
    d += elm.Dot(open=True).label("+5V", loc="right")
    d += (
        elm.Capacitor()
        .at((out[0] - 1.4, out[1]))
        .down(1.4)
        .label("2×22µ\n+100n", loc="bottom", fontsize=9)
    )
    gnd(d, d.here)
    d += elm.Line().at(ic.FB).right(1.4)
    fb = d.here
    d += elm.Dot()
    d += elm.Resistor().up(vout[1] - fb[1]).label("100k", loc="bottom", fontsize=9)
    d += (
        elm.Capacitor()
        .at((fb[0] + 1.2, fb[1]))
        .up(vout[1] - fb[1])
        .label("68p", loc="bottom", fontsize=9)
    )
    d += elm.Line().at((fb[0], fb[1])).right(1.2)
    d += elm.Resistor().at(fb).down(1.6).label("13k", loc="bottom", fontsize=9)
    gnd(d, d.here)

    d += elm.Diode().at(out).down(2.6).label("SS34", loc="bottom", fontsize=9)
    d += elm.Dot(open=True).label("XIAO 5V pin\n(USB can't back-feed +5V)", loc="right")
    d += (
        elm.Label()
        .at((ic.GND[0] + 2.0, ic.GND[1] - 2.4))
        .label(
            "Vout = 0.596 V × (1 + 100k / 13k) = 5.18 V. Datasheet Table 7-2 values, rounded to JLC basic/preferred parts (13k, 68 pF).\n"
            "SS34 drops ~0.45 V at 1 A → firmware runs one pump at a time. Red EXT PWR LED (1k) on +5V,\n"
            "cathode on LED_K (night-mode switch): lit only from the 12 V side — dark on USB alone.\n"
            "Low-cost: no input TVS (fed by a mains adapter, the TPS54202 takes 28 V).",
            fontsize=9,
        )
    )
    save(d, "1-power")


# ── 2. XIAO pin map ───────────────────────────────────────────────────
def mcu():
    d = schemdraw.Drawing()
    left = [
        ("D0", "1", "Grove A (ADC)"),
        ("D1", "2", "Grove B (ADC)"),
        ("D2", "3", "Grove C (ADC)"),
        ("D3", "4", "BUTTON (10k ↑, 100n, wakes)"),
        ("D4", "5", "WATER LEVEL (ADC)"),
        ("D5", "6", "Grove D (ADC)"),
        ("D6/SDA", "7", "I²C SDA"),
    ]
    right = [
        ("5V", "14", "← SS34 ← +5V"),
        ("GND", "13", "GND"),
        ("3V3", "12", "+3V3 → sensors, Grove 3V3 mode"),
        ("D10", "11", "AUX header (no SD card)"),
        ("D9", "10", "AUX header (no SD card)"),
        ("D8", "9", "AUX header (no SD card)"),
        ("D7/SCL", "8", "I²C SCL"),
    ]
    pins = [pin(name=n, pin=p, side="left", slot=f"{7 - i}/7") for i, (n, p, _) in enumerate(left)]
    pins += [
        pin(name=n, pin=p, side="right", slot=f"{7 - i}/7") for i, (n, p, _) in enumerate(right)
    ]
    ic = elm.Ic(
        size=(5.5, 7.0),
        pins=pins,
        edgepadW=1.6,
        pinspacing=1.0,
        label="XIAO ESP32-S3\n(Sense optional)",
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
        .at((ic.D6SDA[0] - 4.0, ic.D6SDA[1] - 1.8))
        .label(
            "All analog inputs are on ADC1 (D0–D5 = GPIO1–6); ADC2 is unusable with Wi-Fi on.\n"
            "D8–D10 are the Sense microSD SPI: usable on the AUX header only without a card (always on a plain XIAO).\n"
            "The camera pins exist only on the Sense B2B connector and cannot be brought out.",
            fontsize=10,
        )
    )
    save(d, "2-xiao")


# ── 3. One Grove analog port (×4: A–D) ────────────────────────────────
def grove():
    d = schemdraw.Drawing()
    # supply row of the 2×3 header: 3V3 —(1-3)— VCC —(3-5)— 5V
    d += elm.Dot(open=True).at((0, 0)).label("+3V3", loc="left")
    jumper(d, "jumper 1-3\n(3V3)", "right", 3.0)
    vcc = d.here
    d += elm.Dot()
    jumper(d, "jumper 3-5\n(5V)", "right", 3.0)
    d += elm.Dot(open=True).label("+5V", loc="right")
    d += elm.Line().at(vcc).down(1.2)
    p = (
        elm.PFet(bulk=False)
        .anchor("source")
        .theta(0)
        .label("AO3401A\nhigh side", loc="left", ofst=(-0.3, 0), fontsize=9)
    )
    d += p
    d += elm.Line().at(p.drain).down(0.6)
    d += (
        elm.Resistor()
        .down(2.0)
        .label("47R (short ≤ 70 mA)", loc="bottom", ofst=(0.2, 0), fontsize=9)
    )
    vsw = d.here
    d += elm.Dot()
    d += elm.Line().down(1.4)
    d += elm.Dot(open=True).label("Grove VCC (red, pad 2)", loc="bottom")
    d += elm.Line().at(vsw).right(1.6)
    d += elm.Capacitor().down(1.4).label("100n", loc="bottom", fontsize=9)
    gnd(d, d.here)

    # gate drive: 100k pull-up to VCC, AO3400A pulls it down when TCA Pn is high
    d += elm.Line().at(p.gate).right(2.2)
    g = d.here
    d += elm.Dot()
    d += elm.Resistor().toy(vcc[1] - 0.6).label("100k", loc="bottom", fontsize=9)
    d += elm.Line().tox(vcc[0])
    d += elm.Dot()
    d += elm.Line().at(g).down(1.6)
    n = (
        elm.NFet(bulk=False)
        .anchor("drain")
        .theta(0)
        .label("AO3400A", loc="left", ofst=(-0.3, 0), fontsize=9)
    )
    d += n
    gnd(d, n.source)
    d += elm.Line().at(n.gate).right(1.4)
    en = d.here
    d += elm.Dot()
    d += elm.Line().right(0.8)
    d += elm.Dot(open=True).label("TCA9534 Pn\n(high = on)", loc="right")
    d += elm.Resistor().at(en).down(1.6).label("100k", loc="bottom", fontsize=9)
    gnd(d, d.here)

    # signal row: SIG —10k— DIVIN (2-4 shorts the 10k) —(4-6)— 13k — GND; DIVIN — 1k — ADC
    s0 = (vcc[0] + 11.0, vcc[1] - 1.0)
    d += elm.Dot(open=True).at(s0).label("Grove SIG (yellow,\npad 4)", loc="left")
    d += elm.Line().at(s0).right(0.6)
    sig = d.here
    d += elm.Dot()
    d += elm.Resistor().right(2.6).label("10k", loc="top", fontsize=9)
    div = d.here
    d += elm.Dot()
    d += elm.Line().at(sig).up(1.4)
    jumper(d, "jumper 2-4 (direct, 3V3)", "right", 2.6)
    d += elm.Line().down(1.4)
    jumper(d, "jumper 4-6 (divider, 5V)", "down", 1.6, at=div)
    d += elm.Resistor().down(1.4).label("13k", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(div).right(0.6)
    d += elm.Resistor().right(2.0).label("1k", fontsize=9)
    adc = d.here
    d += elm.Dot()
    d += elm.Line().right(2.6)
    d += elm.Dot(open=True).label("XIAO ADC\n(+ SRV05-4 ESD)", loc="right")
    d += elm.Capacitor().at(adc).down(1.4).label("1n", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(adc).right(1.2)
    d += elm.Resistor().down(1.4).label("1M", loc="bottom", fontsize=9)
    gnd(d, d.here)

    d += (
        elm.Label()
        .at((vcc[0] + 8.0, vcc[1] - 10.5))
        .label(
            '2×3 header, both jumpers on the same side (silk "3V3 | 5V"): left = 3V3 supply + direct signal,\n'
            "right = 5V supply + 10k/13k divider (5.18 V → 2.93 V, never more than 3.0 V on the ADC).\n"
            "The port is powered only for a reading (~50 ms every ~10 min): resistive forks don't electrolyse.\n"
            "Grove white (pad 3) unused, black (pad 1) = GND. Empty port reads 0 V (1M pull-down).",
            fontsize=9,
        )
    )
    save(d, "3-grove")


# ── 4. One pump output (×3) + VPUMP jumper ────────────────────────────
def pump():
    d = schemdraw.Drawing()
    q = (
        elm.NFet(bulk=False)
        .at((0, 0))
        .anchor("drain")
        .theta(180)
        .flip()
        .label("AO3400A", loc="right", ofst=(0.4, 0))
    )
    d += q
    gnd(d, q.source)
    d += elm.Line().at(q.gate).left(1.6)
    node = d.here
    d += elm.Dot()
    d += elm.Resistor().left().label("100R", fontsize=9)
    en = d.here
    d += elm.Dot(open=True).label("TCA9534\nP4/P5/P6", loc="left")
    d += elm.Resistor().at(node).down(1.6).label("100k", loc="bottom", fontsize=9)
    gnd(d, d.here)
    # "pump on" LED off the expander pin, cathode on the shared night-mode switch
    d += elm.Line().at(en).down(1.0)
    d += elm.Resistor().down(1.4).label("1k", loc="bottom", fontsize=9)
    d += elm.LED().down(1.4).label("pump on\n(by its\nterminal)", loc="bottom", fontsize=9)
    d += elm.Dot(open=True).label("LED_K", loc="bottom")
    d += elm.Line().at(q.drain).up(0.8)
    k = d.here
    d += elm.Dot()
    d += elm.Line().right(2.6)
    d += elm.Dot(open=True).label("PUMP − (terminal)", loc="right")
    d += elm.Diode().at(k).up(2.0).label("B5819W\nflyback", loc="top", fontsize=9)
    a = d.here
    d += elm.Dot()
    d += elm.Line().right(2.6)
    d += elm.Dot(open=True).label("PUMP + (terminal)", loc="right")
    d += elm.Line().at(a).up(1.6)
    vp = d.here
    d += elm.Dot()
    d += elm.Line().up(0.6)
    d += elm.Label().label("VPUMP", loc="top", fontsize=10)
    d += elm.Line().at(vp).left(3.0)
    mid = d.here
    jumper(d, "1-2 (VIN, 12 V)", "up", 1.4, at=mid)
    d += elm.Dot(open=True).label("VIN", loc="top")
    jumper(d, "2-3 (5 V)", "down", 1.4, at=mid)
    d += elm.Dot(open=True).label("+5V", loc="bottom")
    d += (
        elm.Label()
        .at((0.5, -6.6))
        .label(
            "Three of these. TCA9534 pins power up as inputs → 100k pull-down keeps every pump off at boot,\n"
            "without firmware. VPUMP has 10µ 50V. Firmware: all off first at boot, one pump at a time,\n"
            "hard max run time, lock-out when moisture doesn't rise or the level input says empty.\n"
            "LED_K (3 pump LEDs + the power LED) → AO3400A to GND, gate = D10 with 100k to 3V3:\n"
            "LEDs on by default, firmware pulls D10 low for night mode.",
            fontsize=9,
        )
    )
    save(d, "4-pump")


# ── 5. Water level ────────────────────────────────────────────────────
def level():
    d = schemdraw.Drawing()
    d += elm.Dot(open=True).label("TCA9534 P7\n(high only around a reading)", loc="left")
    d += elm.Resistor().right(2.4).label("10k", fontsize=9)
    d += elm.Dot(open=True).label("terminal 1", loc="bottom", fontsize=9)
    d += (
        elm.RBox()
        .right(3.0)
        .label("2 stainless wires\nin the bucket\n(or a float switch)", loc="top", fontsize=9)
    )
    d += elm.Dot(open=True).label("terminal 2", loc="bottom", fontsize=9)
    d += elm.Line().right(0.8)
    lvl = d.here
    d += elm.Dot()
    d += elm.Resistor().down(1.6).label("100k", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Resistor().at(lvl).right(2.0).label("1k", fontsize=9)
    adc = d.here
    d += elm.Dot()
    d += elm.Capacitor().down(1.4).label("100n", loc="bottom", fontsize=9)
    gnd(d, d.here)
    d += elm.Line().at(adc).right(1.4)
    d += elm.Dot(open=True).label("XIAO D4 (ADC)\n+ ESD", loc="right")
    d += (
        elm.Label()
        .at((4.0, -3.2))
        .label(
            "Water / closed float → ~3 V, dry → 0 V. Excited only around a watering decision (same anti-corrosion idea).",
            fontsize=9,
        )
    )
    save(d, "5-level")


# ── 6. I²C bus, sensors, TCA9534 ──────────────────────────────────────
def i2c():
    d = schemdraw.Drawing()
    d += elm.Dot(open=True).label("+3V3", loc="left")
    d += elm.Switch().right(1.6).label("JP1", fontsize=9)
    pu = d.here
    d += elm.Line().right(1.4)
    pu2 = d.here
    d += elm.Resistor().at(pu).down(1.8).label("4k7", loc="bottom", fontsize=9)
    sda = d.here
    d += elm.Resistor().at(pu2).down(1.8).label("4k7", loc="bottom", fontsize=9)
    scl = d.here
    d += elm.Line().at(sda).toy(scl[1] - 0.6)
    sda_y = scl[1] - 0.6
    d += elm.Line().right(19.6).label("SDA", loc="right")
    d += elm.Line().at(scl).toy(scl[1] - 1.4)
    scl_y = scl[1] - 1.4
    d += elm.Line().right(19.6 - 1.4).label("SCL", loc="right")
    devices = [
        "XIAO\nD6 / D7",
        "SHT40-CD1B\n0x46 · box T/RH",
        "BMP388 (Tokmas)\n0x76 · JP2/JP3",
        "TCA9534\n0x20 · P0-3 Grove,\nP4-6 pumps, P7 level\n~INT → JP4 (open) → D9",
        "Grove I²C\nSHT41 0x44 · outdoor\n(SCL SDA VCC GND)",
        "OLED socket\n0x3C · debug",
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
        .at((sda[0] + 8.0, scl_y - 3.8))
        .label(
            "One pull-up pair for the whole bus, same as rev4 (cut JP1 if a module brings its own).\n"
            "SRV05-4 ESD on SDA/SCL/LEVEL and a second one on the four Grove ADC lines (they leave the box).",
            fontsize=9,
        )
    )
    save(d, "6-i2c")


def main():
    for f in (power, mcu, grove, pump, level, i2c):
        f()
    print(f"✓ {OUT}/*.svg")


if __name__ == "__main__":
    main()
