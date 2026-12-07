#!/usr/bin/env python3
"""
Generate the garden board schematic (chytra-budka-garden.kicad_sch).

A balcony variant of rev4 (../rev4/generate_sch.py — same generator, same
shared symbol/footprint libraries): 12 V in, buck to 5 V, four switched Grove
analog ports, three pump outputs, a water-level input. No battery, radio,
buzzer, PIR, IR or reed. Plan and decisions: PLAN.md next to this file.

Run:  python3 generate_sch.py && kicad-cli sch erc chytra-budka-garden.kicad_sch
"""

import os
import re
import uuid

from sexpdata import Symbol, loads

HERE = os.path.dirname(os.path.abspath(__file__))
SYMBOL_DIR = "/usr/share/kicad/symbols"
LOCAL_SYMBOLS = os.path.join(HERE, "..", "rev4", "rev4.kicad_sym")
# Two variants from one source (GARDEN_VARIANT):
#   tht — XIAO ESP32-S3 Sense on headers, hand-fitted (camera possible)
#   smd — plain XIAO ESP32-S3 soldered flat by JLC on the back (no camera, no headers)
VARIANT = os.environ.get("GARDEN_VARIANT", "tht")
assert VARIANT in ("tht", "smd"), VARIANT
PROJECT = "chytra-budka-garden" + ("-smd" if VARIANT == "smd" else "")
OUT_FILE = os.path.join(HERE, f"{PROJECT}.kicad_sch")
G = 2.54  # schematic grid

_lib_cache: dict[str, str] = {}


def load_lib(libname: str) -> str:
    if libname not in _lib_cache:
        path = LOCAL_SYMBOLS if libname == "rev4" else f"{SYMBOL_DIR}/{libname}.kicad_sym"
        with open(path) as f:
            _lib_cache[libname] = f.read()
    return _lib_cache[libname]


def extract_symbol(libname: str, name: str) -> str:
    data = load_lib(libname)
    m = re.search(r'\(symbol\s+"' + re.escape(name) + r'"', data)
    if not m:
        raise KeyError(f"{libname}:{name}")
    depth = 0
    for i in range(m.start(), len(data)):
        if data[i] == "(":
            depth += 1
        elif data[i] == ")":
            depth -= 1
            if depth == 0:
                return data[m.start() : i + 1]
    raise ValueError("unmatched paren")


def get_pins(symbol_text: str):
    """(number, name, x, y, angle) for every pin of a library symbol."""
    pins = []

    def walk(node):
        if not isinstance(node, list):
            return
        if node and isinstance(node[0], Symbol) and node[0].value() == "pin":
            x = y = ang = 0.0
            num = name = ""
            for child in node[1:]:
                if isinstance(child, list) and child and isinstance(child[0], Symbol):
                    head = child[0].value()
                    if head == "at":
                        x, y, ang = float(child[1]), float(child[2]), float(child[3])
                    elif head == "name" and isinstance(child[1], str):
                        name = child[1]
                    elif head == "number" and isinstance(child[1], str):
                        num = child[1]
            pins.append((num, name, x, y, ang))
        for c in node:
            if isinstance(c, list):
                walk(c)

    walk(loads(symbol_text))
    return pins


def gen_uuid() -> str:
    return str(uuid.uuid4())


# ─── Parts ─────────────────────────────────────────────────────────
# Each part: dict(ref, lib, sym, value, fp, lcsc, pins={pin_number: net}).
# Unlisted pins get a no-connect marker. Placement is automatic per block.
FP_R = "Resistor_SMD:R_0402_1005Metric"
FP_R0805 = "Resistor_SMD:R_0805_2012Metric"
FP_R0603 = "Resistor_SMD:R_0603_1608Metric"
FP_C = "Capacitor_SMD:C_0402_1005Metric"
FP_C0603 = "Capacitor_SMD:C_0603_1608Metric"
FP_C0805 = "Capacitor_SMD:C_0805_2012Metric"
FP_C1206 = "Capacitor_SMD:C_1206_3216Metric"
FP_LED = "LED_SMD:LED_0603_1608Metric"
FP_SJ = "Jumper:SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm"
FP_SJ_OPEN = "Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm"
FP_R1206 = "Resistor_SMD:R_1206_3216Metric"
FP_R1210 = "Resistor_SMD:R_1210_3225Metric"

BLOCKS: dict[str, list[dict]] = {}
_counters: dict[str, int] = {}


def _ref(prefix: str) -> str:
    _counters[prefix] = _counters.get(prefix, 0) + 1
    return f"{prefix}{_counters[prefix]}"


def part(block, prefix, lib, sym, value, fp, lcsc, pins, tag=None):
    """`tag` is a stable name generate_pcb.py places by (refs renumber freely)."""
    BLOCKS.setdefault(block, []).append(
        dict(ref=_ref(prefix), lib=lib, sym=sym, value=value, fp=fp, lcsc=lcsc, pins=pins, tag=tag)
    )


def R(block, value, a, b, fp=FP_R, lcsc="", tag=None):
    part(block, "R", "Device", "R", value, fp, lcsc, {"1": a, "2": b}, tag)


def C(block, value, a, b="GND", fp=FP_C, lcsc="", tag=None):
    part(block, "C", "Device", "C", value, fp, lcsc, {"1": a, "2": b}, tag)


def LED(block, value, anode, cathode, fp=FP_LED, lcsc="", tag=None):
    part(block, "D", "Device", "LED", value, fp, lcsc, {"2": anode, "1": cathode}, tag)


def SJ(block, a, b, bridged=True, tag=None):
    # The footprint must match the symbol: the *_Bridged footprint is a copper
    # net-tie, so an "open" jumper drawn with it is a dead short (review 2026-10-30).
    sym = "SolderJumper_2_Bridged" if bridged else "SolderJumper_2_Open"
    fp = FP_SJ if bridged else FP_SJ_OPEN
    part(block, "JP", "Jumper", sym, "SJ", fp, "", {"1": a, "2": b}, tag)


FP_TERM = "TerminalBlock_Phoenix:TerminalBlock_Phoenix_PT-1,5-2-3.5-H_1x02_P3.50mm_Horizontal"
FP_SOT23 = "Package_TO_SOT_SMD:SOT-23"
FP_GROVE = "garden:Grove_HY2.0-4P-WT_SMD_RA"  # verify against the C722729 drawing before ordering


def NFET(block, g, d, tag=None):
    part(
        block,
        "Q",
        "Transistor_FET",
        "Q_NMOS_GSD",
        "AO3400A",
        FP_SOT23,
        "C20917",
        {"1": g, "2": "GND", "3": d},
        tag,
    )


def PFET(block, g, s, d, tag=None):
    part(
        block,
        "Q",
        "Transistor_FET",
        "Q_PMOS_GSD",
        "AO3401A",
        FP_SOT23,
        "C15127",
        {"1": g, "2": s, "3": d},
        tag,
    )


def TERM(block, value, a, b, tag):
    part(
        block, "J", "Connector_Generic", "Conn_01x02", value, FP_TERM, "", {"1": a, "2": b}, tag=tag
    )


def TP(block, net):
    part(
        block,
        "TP",
        "Connector",
        "TestPoint",
        net,
        "TestPoint:TestPoint_Pad_D1.0mm",
        "",
        {"1": net},
        tag=f"TP_{net}",
    )


# ── Power: 7–15 V in (12 V balcony supply) → TPS54202 buck → +5V ──
P = "power"
TERM(P, "VIN 7-15V", "VIN_RAW", "GND", tag="J_VIN")
# Low-cost: no TVS on the input (it is fed by a mains adapter; the TPS54202 takes 28 V).
# Reverse polarity: ~0.45 V at 1 A, so the firmware runs one pump at a time.
part(
    P,
    "D",
    "Device",
    "D_Schottky",
    "SS34",
    "Diode_SMD:D_SMA",
    "C8678",
    {"1": "VIN", "2": "VIN_RAW"},
    tag="D_VIN",
)
for i in range(2):
    C(P, "10uF 50V", "VIN", fp=FP_C1206, tag=f"C_VIN{i}")
C(P, "100nF 50V", "VIN", fp=FP_C0603, tag="C_VIN_HF")
# TPS54202DDCR (SLUSC08): KiCad's TPS54202DDC symbol only `extends` the TPS54302 one,
# which the generator can't follow — same pinout, so the TPS54302 symbol carries it.
# EN floats = enabled (internal pull-up). Values straight from Table 7-2 (5 V row):
# 15 µH, 44 µF out, R2/R3 = 100k/13.3k (0.596 V ref → 5.08 V), C6 = 75 pF feed-forward.
# 5040 size: 2 A saturation covers a 1 A 5 V pump plus the XIAO.
part(
    P,
    "U",
    "Regulator_Switching",
    "TPS54302",
    "TPS54202DDCR",
    "Package_TO_SOT_SMD:SOT-23-6",
    "C191884",
    {"1": "GND", "2": "BUCK_SW", "3": "VIN", "4": "BUCK_FB", "6": "BUCK_BOOT"},
    tag="U_BUCK",
)
C(P, "100nF", "BUCK_BOOT", "BUCK_SW", tag="C_BOOT")
part(
    P,
    "L",
    "Device",
    "L",
    "SWPA5040S150MT 15uH 2A",
    "Inductor_SMD:L_Sunlord_SWPA5040S",
    "C44888",
    {"1": "BUCK_SW", "2": "+5V"},
    tag="L_BUCK",
)
R(P, "100k 1%", "+5V", "BUCK_FB", tag="R_FB1")
# Low-cost: JLC basic/preferred values instead of the datasheet's 13.3k/75 pF (each
# extended part type costs ≈ €2.75 per order): 100k/13k → 0.596 × (1 + 100/13) = 5.18 V.
R(P, "13k 1%", "BUCK_FB", "GND", fp=FP_R0603, tag="R_FB2")
C(P, "68pF", "+5V", "BUCK_FB", tag="C_FF")
# three: an 0805 X5R keeps ~half its 22 µF at 5 V, the datasheet wants ≥ 44 µF
for i in range(3):
    C(P, "22uF 25V", "+5V", fp=FP_C0805, tag=f"C_5V{i}")
C(P, "100nF", "+5V", tag="C_5V_HF")
# XIAO 5V pin through a Schottky: a USB cable on the XIAO can't back-feed +5V (rev4 D4).
part(
    P,
    "D",
    "Device",
    "D_Schottky",
    "SS34",
    "Diode_SMD:D_SMA",
    "C8678",
    {"1": "XIAO_5V", "2": "+5V"},
    tag="D_XIAO5V",
)
R(P, "1k", "+5V", "PWR_LED_A", tag="R_PWRLED")
# cathode on LED_K, the night-mode switch in the pump block: all LEDs go dark together
LED(P, "red", "PWR_LED_A", "LED_K", tag="D_PWRLED")
for net in ("VIN", "+5V", "+3V3", "GND"):
    TP(P, net)

# ── MCU: XIAO ESP32-S3 (with or without Sense), rev4 land pattern ──
# Counter-clockwise from the XIAO top: 1-7 = D0-D6, 8-11 = D7-D10, 12 = 3V3, 13 = GND, 14 = 5V.
# Analog on ADC1 pads (D0-D5 = GPIO1-6), I²C on the non-RTC D6/D7 like rev4.
M = "mcu"
part(
    M,
    "U",
    "Connector_Generic",
    "Conn_02x07_Counter_Clockwise",
    "XIAO ESP32-S3 (Sense optional)" if VARIANT == "tht" else "XIAO ESP32-S3 (JLC-assembled)",
    "rev4:XIAO_DIP14" if VARIANT == "tht" else "garden:XIAO_ESP32S3_SMD",
    "" if VARIANT == "tht" else "C20467913",
    {
        "1": "GA_ADC",
        "2": "GB_ADC",
        "3": "GC_ADC",
        "4": "BUTTON",
        "5": "LVL_ADC",
        "6": "GD_ADC",
        "7": "I2C_SDA",
        "8": "I2C_SCL",
        "9": "AUX_D8",
        "10": "AUX_D9",
        "11": "AUX_D10",
        "12": "+3V3",
        "13": "GND",
        "14": "XIAO_5V",
    },
    tag="U_XIAO",
)
# Button (D3, RTC pad → wakes deep sleep): tap = next OLED page, 10 s = factory reset.
part(
    M,
    "SW",
    "Switch",
    "SW_Push",
    "TS-1187A",
    "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A",
    "C318884",
    {"1": "BUTTON", "2": "GND"},
    tag="SW_BTN",
)
R(M, "10k", "+3V3", "BUTTON", tag="R_BTN")
C(M, "100nF", "BUTTON", tag="C_BTN")
# D8-D10 are the Sense microSD SPI: free only without a card (always on a plain XIAO,
# so always in the smd variant).
part(
    M,
    "J",
    "Connector_Generic",
    "Conn_01x05",
    "AUX 3V3 D8 D9 D10 GND" + (" (no SD card)" if VARIANT == "tht" else ""),
    "Connector_PinHeader_2.54mm:PinHeader_1x05_P2.54mm_Vertical",
    "",
    {"1": "+3V3", "2": "AUX_D8", "3": "AUX_D9", "4": "AUX_D10", "5": "GND"},
    tag="J_AUX",
)

# ── I²C bus0: same parts as rev4 (one pull-up set, SHT40 0x46, Tokmas 0x76 behind JP) ──
BUS = "i2c"
R(BUS, "4k7", "I2C_PU", "I2C_SDA", tag="R_SDA")
R(BUS, "4k7", "I2C_PU", "I2C_SCL", tag="R_SCL")
SJ(BUS, "+3V3", "I2C_PU", tag="JP_PULLUP")  # cut if an external module brings its own
part(
    BUS,
    "U",
    "Sensor_Humidity",
    "SHT4x",
    "SHT40-CD1B (0x46)",
    "Sensor_Humidity:Sensirion_DFN-4_1.5x1.5mm_P0.8mm_SHT4x_NoCentralPad",
    "C7461852",
    {"1": "I2C_SDA", "2": "I2C_SCL", "3": "+3V3", "4": "GND"},
    tag="U_SHT",
)
C(BUS, "100nF", "+3V3", tag="C_SHT")
part(
    BUS,
    "U",
    "rev4",
    "BMP388_Tokmas",
    "BMP388 Tokmas (0x76)",
    "rev4:Tokmas_LGA-10_2x2mm_P0.5mm",
    "C54582187",
    {
        "1": "+3V3",
        "2": "BARO_SCL",
        "3": "GND",
        "4": "BARO_SDA",
        "5": "GND",
        "6": "+3V3",
        "8": "GND",
        "9": "GND",
        "10": "+3V3",
    },
    tag="U_BME",
)  # SPL07-style registers, see ../../REV4_PORT.md §6
C(BUS, "100nF", "+3V3", tag="C_BME")
SJ(BUS, "I2C_SDA", "BARO_SDA", tag="JP_BARO_SDA")
SJ(BUS, "I2C_SCL", "BARO_SCL", tag="JP_BARO_SCL")
# Low-cost: no Qwiic socket — the outdoor SHT41 plugs into the Grove I²C port (a
# Grove ↔ Qwiic cable).
# Grove I²C: SCL, SDA, VCC, GND (yellow, white, red, black).
part(
    BUS,
    "J",
    "Connector_Generic",
    "Conn_01x04",
    "Grove I2C",
    FP_GROVE,
    "C722729",
    # CAX numbers the HY2.0 contacts opposite to Seeed: looking into the mouth, CAX pad 1
    # is where Seeed has pin 4 — so yellow (SCL/SIG) lands on our pad 4, black (GND) on 1
    # (pad-by-pad against Seeed's OPL GROVE-HW4-SMD-2.0-90D, review 2026-10-30).
    {"4": "I2C_SCL", "3": "I2C_SDA", "2": "+3V3", "1": "GND"},
    tag="J_GROVE_I2C",
)
part(
    BUS,
    "J",
    "Connector_Generic",
    "Conn_01x04",
    "OLED SSD1306 (debug)",
    "Connector_PinSocket_2.54mm:PinSocket_1x04_P2.54mm_Vertical",
    "",
    {"1": "I2C_SDA", "2": "I2C_SCL", "3": "GND", "4": "+3V3"},
    tag="J_OLED",
)
# ESD on everything that leaves the box on a cable, at the 3.3 V side of each path.
part(
    BUS,
    "U",
    "Power_Protection",
    "SRV05-4",
    "SRV05-4",
    "Package_TO_SOT_SMD:SOT-23-6",
    "C7420376",
    {"1": "I2C_SDA", "2": "GND", "3": "I2C_SCL", "4": "LVL_ADC", "5": "+3V3"},
    tag="U_ESD_BUS",
)

# ── TCA9534 (0x20): P0-P3 Grove power, P4-P6 pumps, P7 level excitation ──
# Pins power up as inputs: every gate it drives has its own pull-down → all off.
X = "gpio"
part(
    X,
    "U",
    "Interface_Expansion",
    "TCA9534",
    "TCA9534PWR (0x20)",
    "Package_SO:TSSOP-16_4.4x5mm_P0.65mm",
    "C783615",
    {
        "1": "GND",
        "2": "GND",
        "3": "GND",
        "8": "GND",
        "14": "I2C_SCL",
        "15": "I2C_SDA",
        "16": "+3V3",
        "4": "GA_EN",
        "5": "GB_EN",
        "6": "GC_EN",
        "7": "GD_EN",
        "9": "PUMP1_EN",
        "10": "PUMP2_EN",
        "11": "PUMP3_EN",
        "12": "LVL_EXC",
        "13": "TCA_INT",
    },
    tag="U_GPIO",
)
C(X, "100nF", "+3V3", tag="C_GPIO")
# ~INT only reports input changes, and every pin here is an output — so it is
# optional: an OPEN solder jumper to D9 (AUX) for a board that turns a pin into an
# input (e.g. a digital float switch on P7). Open-drain: use D9's internal pull-up.
SJ(X, "TCA_INT", "AUX_D9", bridged=False, tag="JP_TCA_INT")

# ── Grove analog ports A-D ──
# Supply: P-FET high side (AO3401A) from the port's selected rail, switched by an
# AO3400A from the TCA9534 — a P-FET straight from 3.3 V logic wouldn't turn off at
# 5 V. Powered only for a reading (~0.01 % duty) so resistive forks don't electrolyse.
# 2×3 header, two jumpers on the same side (silk "3V3 | 5V"):
#   odd row  1 +3V3 · 3 port VCC · 5 +5V       → 1-3 = 3V3, 3-5 = 5V
#   even row 2 SIG  · 4 ADC side · 6 divider   → 2-4 = direct, 4-6 = 10k/13k (5.18 V → 2.93 V, 3.0 V at 5.31 V max)
# 10k sits SIG→ADC permanently and the 2-4 jumper shorts it, so in 3V3 mode nothing loads
# SIG; the 13k only hangs on in 5 V mode. A wrong combination (5V supply, direct signal)
# still only pushes ~1 mA through the 1k into the ESD clamp.
G_PORTS = "ABCD"
for g in G_PORTS:
    blk = f"grove{g}"
    n = f"G{g}"
    part(
        blk,
        "J",
        "Connector_Generic",
        "Conn_01x04",
        f"Grove {g}",
        FP_GROVE,
        "C722729",
        {"4": f"{n}_SIG", "2": f"{n}_VSW", "1": "GND"},  # pad 3 (white) unused; CAX order, see I2C
        tag=f"J_GROVE_{g}",
    )
    part(
        blk,
        "J",
        "Connector_Generic",
        "Conn_02x03_Odd_Even",
        f"{g}: 3V3 | 5V",
        "Connector_PinHeader_2.54mm:PinHeader_2x03_P2.54mm_Vertical",
        "",
        {
            "1": "+3V3",
            "3": f"{n}_VCC",
            "5": "+5V",
            "2": f"{n}_SIG",
            "4": f"{n}_DIVIN",
            "6": f"{n}_RBOT",
        },
        tag=f"J_SEL_{g}",
    )
    PFET(blk, f"{n}_G", f"{n}_VCC", f"{n}_VFET", tag=f"Q_{g}_HS")
    R(blk, "100k 1%", f"{n}_VCC", f"{n}_G", tag=f"R_{g}_GPU")
    NFET(blk, f"{n}_EN", f"{n}_G", tag=f"Q_{g}_EN")
    R(blk, "100k 1%", f"{n}_EN", "GND", tag=f"R_{g}_ENPD")
    # Low-cost: 47 Ω instead of a polyfuse — a shorted cable draws ≤ 70 mA (3V3) /
    # 106 mA (5V) for the ~50 ms the port is on; a probe's few mA drop < 0.25 V.
    R(blk, "47R", f"{n}_VFET", f"{n}_VSW", fp=FP_R0603, tag=f"R_{g}_LIM")
    C(blk, "100nF", f"{n}_VSW", tag=f"C_{g}_VSW")
    R(blk, "10k", f"{n}_SIG", f"{n}_DIVIN", tag=f"R_{g}_TOP")
    R(blk, "13k 1%", f"{n}_RBOT", "GND", fp=FP_R0603, tag=f"R_{g}_BOT")
    R(blk, "1k", f"{n}_DIVIN", f"{n}_ADC", tag=f"R_{g}_SER")
    # 1 nF, not 100 nF: τ = 1 µs keeps single-wire digital Groves (ultrasonic ranger, DHT)
    # working on the direct 3V3 path; the ADC samples a settled port anyway
    C(blk, "1nF", f"{n}_ADC", tag=f"C_{g}_ADC")
    R(blk, "1M", f"{n}_ADC", "GND", tag=f"R_{g}_PD")  # empty port reads 0, not noise
part(
    "groveA",
    "U",
    "Power_Protection",
    "SRV05-4",
    "SRV05-4",
    "Package_TO_SOT_SMD:SOT-23-6",
    "C7420376",
    {"1": "GA_ADC", "2": "GND", "3": "GB_ADC", "4": "GC_ADC", "5": "+3V3", "6": "GD_ADC"},
    tag="U_ESD_GROVE",
)

# ── Pumps 1-3: low-side AO3400A, flyback Schottky, 2-pin terminal ──
# VPUMP = VIN (12 V pumps) or +5V (5 V pumps), jumper J_VPUMP. One pump at a time.
# Low-cost: no polyfuse — a shorted pump cable is limited by the adapter (≤ 2 A), which
# the AO3400A carries (≈ 0.1 W at 30 mΩ); the firmware's run-time limit ends it.
W = "pumps"
part(
    W,
    "J",
    "Connector_Generic",
    "Conn_01x03",
    "VPUMP: VIN | 5V",
    "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
    "",
    {"1": "VIN", "2": "VPUMP", "3": "+5V"},
    tag="J_VPUMP",
)
C(W, "10uF 50V", "VPUMP", fp=FP_C1206, tag="C_VPUMP")
for i in (1, 2, 3):
    n = f"PUMP{i}"
    R(W, "100R", f"{n}_EN", f"{n}_G", tag=f"R_{n}_G")
    R(W, "100k 1%", f"{n}_G", "GND", tag=f"R_{n}_PD")
    NFET(W, f"{n}_G", f"{n}_K", tag=f"Q_{n}")
    part(
        W,
        "D",
        "Device",
        "D_Schottky",
        "B5819W",
        "Diode_SMD:D_SOD-123",
        "C8598",
        {"1": "VPUMP", "2": f"{n}_K"},
        tag=f"D_{n}",
    )
    TERM(W, f"PUMP {i} +/-", "VPUMP", f"{n}_K", tag=f"J_{n}")
    # "pump on" LED by its terminal, straight off the expander pin (≈ 1.4 mA at 3.3 V)
    R(W, "1k", f"{n}_EN", f"{n}_LED_A", tag=f"R_{n}_LED")
    LED(W, "red", f"{n}_LED_A", "LED_K", tag=f"D_{n}_LED")
# Night mode: every LED's cathode (3 pumps + power) returns through one AO3400A whose
# gate is D10 with a pull-up — LEDs on by default, firmware pulls D10 low to darken the
# board. D10 stays on the AUX header too (on the Sense it is the microSD MOSI: the
# LEDs only flicker during card writes, and only while a pump runs).
NFET(W, "AUX_D10", "LED_K", tag="Q_LED")
R(W, "100k 1%", "+3V3", "AUX_D10", tag="R_LED_PU")

# ── Water level: two stainless wires or a float switch on a terminal ──
# TCA P7 excites through 10k only around a reading; D4 senses through 1k with a 100k
# pull-down: water / closed float → ~3 V, dry → 0 V.
L = "level"
R(L, "10k", "LVL_EXC", "LVL_OUT", tag="R_LVL_EXC")
TERM(L, "LEVEL", "LVL_OUT", "LVL_IN", tag="J_LEVEL")
R(L, "100k 1%", "LVL_IN", "GND", tag="R_LVL_PD")
R(L, "1k", "LVL_IN", "LVL_ADC", tag="R_LVL_SER")
C(L, "100nF", "LVL_ADC", tag="C_LVL")

# ── Mechanics: 4 × M3 in the corners (outdoor box) ──
for i in range(4):
    part(
        "flags",
        "H",
        "Mechanical",
        "MountingHole",
        "M3",
        "MountingHole:MountingHole_3.2mm_M3",
        "",
        {},
        tag=f"H{i}",
    )

# ── JLC part numbers for the generic passives (checked 2026-10-30). ──
PASSIVE_LCSC = {
    ("100nF", FP_C): "C1525",
    ("100nF 50V", FP_C0603): "C14663",
    ("1nF", FP_C): "C1523",
    ("68pF", FP_C): "C14441",  # preferred extended: no per-type fee
    ("47R", FP_R0603): "C23182",
    ("10uF 50V", FP_C1206): "C13585",
    ("22uF 25V", FP_C0805): "C45783",
    ("10k", FP_R): "C25744",
    ("4k7", FP_R): "C25900",
    ("1k", FP_R): "C11702",
    ("100R", FP_R): "C25076",
    ("100k 1%", FP_R): "C25741",
    ("13k 1%", FP_R0603): "C22797",
    ("1M", FP_R): "C26083",
    ("red", FP_LED): "C2286",
}
for _items in BLOCKS.values():
    for _p in _items:
        if not _p["lcsc"]:
            _p["lcsc"] = PASSIVE_LCSC.get((_p["value"], _p["fp"]), "")

# ── ERC power flags (nets without a power-output pin) ──
for net in ("+3V3", "GND", "VIN_RAW", "VIN", "XIAO_5V", "+5V", "VPUMP"):
    part("flags", "#FLG", "power", "PWR_FLAG", "PWR_FLAG", "", "", {"1": net})

# Block layout on an A2 sheet (234 x 165 grid): origin, columns, pitch (grid units).
LAYOUT = {
    "power": ((10, 8), 6, 11),
    "mcu": ((10, 70), 3, 14),
    "i2c": ((10, 100), 5, 11),
    "gpio": ((10, 140), 2, 14),
    "groveA": ((85, 8), 5, 11),
    "groveB": ((85, 45), 5, 11),
    "groveC": ((85, 82), 5, 11),
    "groveD": ((85, 119), 5, 11),
    "pumps": ((155, 8), 5, 11),
    "level": ((155, 70), 5, 11),
    "flags": ((155, 100), 5, 8),
}


def place():
    for block, items in BLOCKS.items():
        (ox, oy), cols, pitch = LAYOUT[block]
        for i, p in enumerate(items):
            p["x"] = (ox + (i % cols) * pitch) * G
            p["y"] = (oy + (i // cols) * pitch) * G


def build_lib_symbols(parts):
    seen, chunks = set(), []
    for p in parts:
        key = f"{p['lib']}:{p['sym']}"
        if key in seen:
            continue
        seen.add(key)
        text = extract_symbol(p["lib"], p["sym"])
        text = text.replace(f'(symbol "{p["sym"]}"', f'(symbol "{key}"', 1)
        chunks.append("\t\t" + text.replace("\n", "\n\t\t"))
    return "\t(lib_symbols\n" + "\n".join(chunks) + "\n\t)\n"


def prop(name, val, x, y, hide=True):
    h = " hide" if hide else ""
    return f'\t\t(property "{name}" "{val}" (at {x} {y} 0) (effects (font (size 1.27 1.27)){h}))'


def build_instance(p):
    x, y = p["x"], p["y"]
    pins = get_pins(extract_symbol(p["lib"], p["sym"]))
    unknown = set(p["pins"]) - {n for n, *_ in pins}
    if unknown:
        raise KeyError(f"{p['ref']} {p['sym']}: no pin(s) {sorted(unknown)}")
    out = [
        "\t(symbol",
        f'\t\t(lib_id "{p["lib"]}:{p["sym"]}")',
        f"\t\t(at {x} {y} 0)",
        "\t\t(unit 1)",
        "\t\t(exclude_from_sim no)",
        f"\t\t(in_bom {'no' if p['ref'].startswith('#') else 'yes'})",
        f"\t\t(on_board {'no' if p['ref'].startswith('#') else 'yes'})",
        "\t\t(dnp no)",
        f'\t\t(uuid "{gen_uuid()}")',
        prop("Reference", p["ref"], x + 5, y - 8, hide=False),
        prop("Value", p["value"], x + 5, y - 5.5, hide=False),
        prop("Footprint", p["fp"], x, y),
        prop("Datasheet", "", x, y),
        prop("Description", "", x, y),
        prop("LCSC", p["lcsc"], x, y),
    ]
    out += [f'\t\t(pin "{n}" (uuid "{gen_uuid()}"))' for n, *_ in pins]
    out.append(
        f'\t\t(instances (project "{PROJECT}" (path "/" (reference "{p["ref"]}") (unit 1))))'
    )
    out.append("\t)")
    for num, _, px, py, ang in pins:
        wx, wy = round(x + px, 4), round(y - py, 4)
        net = p["pins"].get(num, "")
        if not net:
            out.append(f'\t(no_connect (at {wx} {wy}) (uuid "{gen_uuid()}"))')
            continue
        shape = "input" if net.startswith("+") or net == "GND" else "bidirectional"
        out.append(
            f'\t(global_label "{net}" (shape {shape}) (at {wx} {wy} {int((ang + 180) % 360)})'
            f' (effects (font (size 1.27 1.27)) (justify left)) (uuid "{gen_uuid()}")'
            f' (property "Intersheetrefs" "${{INTERSHEET_REFS}}" (at {wx} {wy} 0)'
            f" (effects (font (size 1.27 1.27)) hide)))"
        )
    return "\n".join(out)


def main():
    place()
    parts = [p for items in BLOCKS.values() for p in items]
    header = (
        '(kicad_sch\n\t(version 20250114)\n\t(generator "eeschema")\n'
        '\t(generator_version "10.0")\n'
        f'\t(uuid "{gen_uuid()}")\n\t(paper "A2")\n'
        f'\t(title_block\n\t\t(title "Chytrá Budka garden ({VARIANT}) — balcony board")\n'
        '\t\t(date "2026-10-30")\n\t\t(rev "g1-draft")\n\t)\n'
    )
    footer = '\t(sheet_instances\n\t\t(path "/" (page "1"))\n\t)\n\t(embedded_fonts no)\n)\n'
    text = header + build_lib_symbols(parts)
    text += "\n".join(build_instance(p) for p in parts) + "\n" + footer
    # Symbols copied from libraries can carry whitespace-only lines; strip trailing
    # whitespace so the output passes pre-commit after every regeneration (#243).
    text = "\n".join(line.rstrip() for line in text.split("\n"))
    with open(OUT_FILE, "w") as f:
        f.write(text)
    print(f"✓ {OUT_FILE} — {len(parts)} symbols")


if __name__ == "__main__":
    main()
