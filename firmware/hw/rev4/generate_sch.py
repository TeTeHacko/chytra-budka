#!/usr/bin/env python3
"""
Generate the rev4 all-in-one budka schematic (chytra-budka-rev4.kicad_sch).

Same approach as ../generate_kicad_sch.py (real KiCad library symbols, every
pin tied to its net by a global label, so the sheet is fully editable in the
GUI), extended with Footprint + LCSC fields so the same file drives the JLC
BOM/CPL later. Design rationale, part choices and datasheet sources:
README.md next to this file.

Run:  python3 generate_sch.py && kicad-cli sch erc chytra-budka-rev4.kicad_sch
"""

import os
import re
import uuid

from sexpdata import Symbol, loads

SYMBOL_DIR = "/usr/share/kicad/symbols"
LOCAL_SYMBOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rev4.kicad_sym")
OUT_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "chytra-budka-rev4.kicad_sch")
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


# ── Power: solar + 1S Li-ion charger (BQ25798, datasheet SLUSDV2C) ──
P = "power"
# Panel on a screw terminal — a different connector family from the battery, so
# a panel can't be plugged into the battery socket (review 2026-10-30). Voc must
# stay ≤ 24 V (datasheet 8.2.2.1): a 12 V-class panel only.
part(
    P,
    "J",
    "Connector_Generic",
    "Conn_01x02",
    "SOLAR Voc(STC)<=20V",
    "TerminalBlock_Phoenix:TerminalBlock_Phoenix_PT-1,5-2-3.5-H_1x02_P3.50mm_Horizontal",
    "",
    {"1": "VSOLAR", "2": "GND"},
    tag="J_SOLAR",
)
# Input snubber 2 R + 2.2 uF (datasheet Fig. 8-1 note 1: hot-plugging > 15 V) on
# the VBUS side of the SS34, so it damps the ringing the charger actually sees
# (review round 2), and a 24 V TVS for surges on the outdoor cable.
R(P, "2R2", "VBUS", "SNUB", fp=FP_R0805)
C(P, "2.2uF 50V", "SNUB", fp=FP_C0805)
part(
    P,
    "D",
    "Device",
    "D_Zener",
    "SMAJ24A",
    "Diode_SMD:D_SMA",
    "C908774",
    {"1": "VSOLAR", "2": "GND"},
)
# Reverse-polarity + night back-feed block on the panel input (~0.4 V drop at 0.5 A).
part(
    P, "D", "Device", "D_Schottky", "SS34", "Diode_SMD:D_SMA", "C8678", {"1": "VBUS", "2": "VSOLAR"}
)
part(
    P,
    "J",
    "Connector_Generic",
    "Conn_01x02",
    "BATTERY 1S +/-",
    "Connector_JST:JST_PH_S2B-PH-SM4-TB_1x02-1MP_P2.00mm_Horizontal",
    "C54582899",
    {"1": "VBAT", "2": "BAT_N"},
    tag="J_BAT",
)
# Battery reverse-polarity: low-side N-FET in the cell's minus lead (review round
# 2: the high-side P-FET blocked the charge current). Body diode anode on GND,
# cathode on the cell's minus: a correct cell conducts through it and Vgs = Vbat
# turns the channel fully on (both directions, so charging works); a reversed
# cell sees the diode blocking and Vgs ≤ 0.
part(
    P,
    "Q",
    "Transistor_FET",
    "Q_NMOS_GSD",
    "AO3400A",
    "Package_TO_SOT_SMD:SOT-23",
    "C20917",
    {"1": "QREV_G", "2": "GND", "3": "BAT_N"},
    tag="Q_REV",
)
# 100k/1M (was 10k/100k): same Vgs ratio, 3 µA instead of 34 µA off the cell (review 3)
R(P, "100k 1%", "VBAT", "QREV_G")
R(P, "1M", "QREV_G", "GND")
part(
    "charger",
    "U",
    "Battery_Management",
    "BQ25798",
    "BQ25798RQMR",
    "Package_DFN_QFN:Texas_RQM0029A_VQFN-29_4x4mm_P0.4mm",
    "C2876593",
    {
        "1": "BQ_STAT",
        "2": "VBUS",
        "3": "VBUS",
        "4": "BTST1",
        "5": "REGN",
        # 6/7 D+/D-: no USB data on the solar port — firmware sets IINDPM.
        "8": "VBUS",
        "9": "VBUS",  # VAC1/VAC2 → VBUS: no ACFET/RBFET
        "10": "GND",
        "11": "GND",  # ACDRV1/2 → GND: no ACFET/RBFET
        "12": "BQ_QON",  # ship-mode exit, internal pull-up; brought to a test pad
        "13": "GND",  # CE low = charge enabled (EN_CHG bit)
        "14": "I2C_SCL",
        "15": "I2C_SDA",
        "16": "BQ_TS",
        "17": "REGN",  # ILIM_HIZ → REGN = max limit, register-set
        "18": "BQ_BATP",
        "19": "BTST2",
        "20": "BQ_PROG",
        "21": "IRQ",
        "22": "VBAT",
        "23": "VBAT",
        "24": "BQ_SDRV",
        "25": "SYS",
        "26": "SW2",
        "27": "GND",
        "28": "SW1",
        "29": "PMID",
    },
    tag="U_CHG",
)
part(
    P,
    "L",
    "Device",
    "L",
    "FXL0420-1R0-M 1uH 6A",
    "Inductor_SMD:L_Changjiang_FXL0420",
    "C167203",
    {"1": "SW1", "2": "SW2"},
    tag="L_CHG",
)  # 1 µH is mandatory at 1.5 MHz (datasheet 8.2.2.2)
C(P, "47nF 25V", "BTST1", "SW1", tag="C_BTST1")
C(P, "47nF 25V", "BTST2", "SW2", tag="C_BTST2")
C(P, "4.7uF 10V", "REGN", fp=FP_C0805, tag="C_REGN")
for _ in range(2):
    C(P, "10uF 35V", "VBUS", fp=FP_C1206)
C(P, "100nF 50V", "VBUS", fp=FP_C0603)  # up to 24 V from the panel
for i in range(3):
    C(P, "10uF 35V", "PMID", fp=FP_C1206, tag=f"C_PMID{i}")
C(P, "100nF 50V", "PMID", fp=FP_C0603, tag="C_PMID_HF")
for i in range(4):  # datasheet: 5x10 uF; 4x22 uF is more C in less board
    C(P, "22uF 10V", "SYS", fp=FP_C0805, tag=f"C_SYS{i}")
C(P, "100nF", "SYS", tag="C_SYS_HF")
for i in range(2):
    C(P, "10uF 10V", "VBAT", fp=FP_C0805, tag=f"C_BAT{i}")
R(P, "100R", "BQ_BATP", "VBAT", tag="R_BATP")
C(P, "1nF 50V", "BQ_SDRV")  # no ship FET → 1 nF to GND
R(P, "3k0 1%", "BQ_PROG", "GND")  # 1s cell, 1.5 MHz (Table 7-1)
# TS: JEITA window for Li-ion, RT1/RT2 from datasheet (5.24k / 30.31k). RT1 = 5k1 (a JLC
# basic part): T1 0 °C → ~+1 °C, T5 60 °C → ~59 °C, both on the safe side.
R(P, "5k1 1%", "REGN", "BQ_TS")
R(P, "30k1 1%", "BQ_TS", "GND")
part(
    P,
    "TH",
    "Device",
    "Thermistor_NTC",
    "10k B3435 (103AT)",
    FP_R,
    "",
    {"1": "BQ_TS", "2": "GND"},
    tag="TH_BAT",
)
R(P, "10k", "+3V3", "IRQ")
# STAT: open drain, LOW while charging → red LED on the back side.
R(P, "1k", "+3V3", "BQ_STAT_LED")
LED(P, "red (CHG)", "BQ_STAT_LED", "BQ_STAT", tag="D_CHG")
# JP1 = emergency bypass VBAT→SYS if the rev-A charger misbehaves. OPEN by default.
SJ(P, "VBAT", "SYS", bridged=False, tag="JP_BYPASS")
# Bring-up test pads.
for net in ("VBUS", "SYS", "VBAT", "+5V", "+3V3", "GND", "BQ_QON"):
    part(
        P,
        "TP",
        "Connector",
        "TestPoint",
        net,
        "TestPoint:TestPoint_Pad_D1.0mm",
        "",
        {"1": net},
        tag=f"TP_{net}",
    )

# ── 5 V rail: TPS61023 boost from SYS (datasheet SLVSF14B Fig. 8-1: 1 µH, 10 µF in,
#    2x22 µF out, 732k/100k → 0.595 V × 8.32 = 4.95 V). TPS61022 had no JLC stock.
B = "boost"
part(
    B,
    "U",
    "rev4",
    "TPS61023",
    "TPS61023DRLR",
    "Package_TO_SOT_SMD:SOT-563",
    "C919459",
    {"1": "BOOST_FB", "2": "SYS", "3": "SYS", "4": "GND", "5": "BOOST_SW", "6": "+5V"},
    tag="U_BOOST",
)  # EN tied on
part(
    B,
    "L",
    "Device",
    "L",
    "FXL0420-1R0-M 1uH 6A",
    "Inductor_SMD:L_Changjiang_FXL0420",
    "C167203",
    {"1": "SYS", "2": "BOOST_SW"},
    tag="L_BOOST",
)
C(B, "10uF 10V", "SYS", fp=FP_C0805, tag="C_BIN")
for i in range(2):
    C(B, "22uF 10V", "+5V", fp=FP_C0805, tag=f"C_BOUT{i}")
C(B, "100nF", "+5V", tag="C_BOUT_HF")
R(B, "732k 1%", "+5V", "BOOST_FB", tag="R_FB1")
R(B, "100k 1%", "BOOST_FB", "GND", tag="R_FB2")
# XIAO 5V pin through a Schottky so a USB cable on the XIAO can't back-feed the boost —
# the out-of-the-box path. JP5 (bridged) lets it be cut once the XIAO runs from SYS on
# its BAT+ pad (pogo pin / wire, see the mcu block): no boost, no two diodes, ~0.2 W less.
part(
    B,
    "D",
    "Device",
    "D_Schottky",
    "SS34",
    "Diode_SMD:D_SMA",
    "C8678",
    {"1": "XIAO_5V", "2": "+5V"},
    tag="D_XIAO5V",
)

# ── MCU: XIAO ESP32-S3 Sense, 2x7 THT (Seeed land pattern: 2.54 mm, rows 15.24 mm) ──
# Counter-clockwise numbering seen from the XIAO top: 1-7 = D0-D6, 8-11 = D7-D10
# (D8-D10 = the Sense microSD, internal), 12 = 3V3, 13 = GND, 14 = 5V.
# rev4.1 pin map: wake sources on RTC pads D0/D1/D4/D5, I²C on the non-RTC D6/D7
# (the firmware's "optimal" map), MeshCore UART moved to an I²C bridge.
M = "mcu"
part(
    M,
    "U",
    "Connector_Generic",
    "Conn_02x07_Counter_Clockwise",
    "XIAO ESP32-S3 Sense",
    "rev4:XIAO_DIP14",
    "",
    {
        "1": "REED",
        "2": "PIR_OUT",
        "3": "IR_PWM",
        "4": "BUZ_PWM",
        "5": "BUTTON",
        "6": "IRQ",
        "7": "I2C_SDA",
        "8": "I2C_SCL",
        "12": "+3V3",
        "13": "GND",
        "14": "XIAO_5V_PIN",
    },
    tag="U_XIAO",
)
# XIAO BAT+ pad (underside, 3.2 mm in from the D0-D6 row) fed straight from SYS: the
# XIAO's own battery input (Q1 PMOS → SGM6029 buck). Hand-fit: a 2 mm SMD pogo pin
# (BWCD-L3W2.0H1.0, LCSC C2988082 — 3 mm tall, 1 mm stroke, the header plastic leaves
# 2.5 mm) on the front pad, or a wire from the pad through the hole next to it.
part(
    M,
    "J",
    "Connector",
    "TestPoint",
    "XIAO BAT+ pogo",
    "rev4:Pogo_D2.0_SMD",
    "",
    {"1": "SYS"},
    tag="J_POGO",
)
part(
    M,
    "J",
    "Connector",
    "TestPoint",
    "XIAO BAT+ wire",
    "rev4:BatWire_D1.5_Drill0.8",
    "",
    {"1": "SYS"},
    tag="J_BATWIRE",
)
# Push-button (D4, RTC → wakes deep sleep): tap = next OLED page, 10 s = factory reset.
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
R(M, "10k", "+3V3", "BUTTON")
C(M, "100nF", "BUTTON")

# ── I2C bus0: one pull-up set (bench lesson: never stack pull-ups) ──
BUS = "i2c"
R(BUS, "4k7", "I2C_PU", "I2C_SDA")
R(BUS, "4k7", "I2C_PU", "I2C_SCL")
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
# Pressure: Tokmas "BMP388" — every Bosch part (BME280/BMP280/BMP388/BMP390/BMP58x) is
# Standard-PCBA-only at JLC. Bosch pinout, but NOT Bosch registers: DPS310/SPL06-style
# map, ID reg 0x0D = 0x11 — needs its own driver. On its own SDA/SCL branch behind
# JP6/JP7 (bridged): if the clone holds the shared bus, cut them (no SMD rework).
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
)  # CSB high = I2C, SDO low = 0x76 (0x77 stays free for a plug-in Qwiic BMP388)
C(BUS, "100nF", "+3V3", tag="C_BME")
part(
    BUS,
    "J",
    "Connector_Generic",
    "Conn_01x04",
    "uSup / Qwiic",
    "Connector_JST:JST_SH_SM04B-SRSS-TB_1x04-1MP_P1.00mm_Horizontal",
    "C160404",
    {"1": "GND", "2": "+3V3", "3": "I2C_SDA", "4": "I2C_SCL"},
    tag="J_QWIIC",
)
part(
    BUS,
    "J",
    "Connector_Generic",
    "Conn_01x04",
    "OLED SSD1306",
    "Connector_PinSocket_2.54mm:PinSocket_1x04_P2.54mm_Vertical",
    "",
    # Seen from the back (where it plugs in) left → right: VCC GND SCL SDA (user's module).
    {"1": "I2C_SDA", "2": "I2C_SCL", "3": "GND", "4": "+3V3"},
    tag="J_OLED",
)
# ESD on the lines that leave the box on a cable (Qwiic SDA/SCL, reed).
part(
    BUS,
    "U",
    "Power_Protection",
    "SRV05-4",
    "SRV05-4",
    "Package_TO_SOT_SMD:SOT-23-6",
    "C2836319",
    {"1": "I2C_SDA", "2": "GND", "3": "I2C_SCL", "4": "REED", "5": "+3V3"},
    tag="U_ESD",
)

# ── IR illuminator: 6 THT 3 mm 940 nm LEDs on the front, each with its own R ──
#   THT (hand-soldered) keeps every SMD part on the back → JLC *economic*
#   assembly, which is single-sided only. (5 V - 1.3 V) / 75 R ≈ 50 mA per LED,
#   0.18 W in the resistor → 1206 (250 mW); ~300 mA total while lit.
IR_LEDS = 6
X = "ir"
R(X, "100R", "IR_PWM", "IR_GATE")
R(X, "10k", "IR_GATE", "GND")
part(
    X,
    "Q",
    "Transistor_FET",
    "Q_NMOS_GSD",
    "AO3400A",
    "Package_TO_SOT_SMD:SOT-23",
    "C20917",
    {"1": "IR_GATE", "2": "GND", "3": "IR_K"},
    tag="Q_IR",
)
for s in range(1, IR_LEDS + 1):
    LED(X, "IR 940nm 3mm", f"IR_A{s}", "IR_K", fp="LED_THT:LED_D3.0mm", tag=f"D_IR{s}")
for s in range(1, IR_LEDS + 1):
    R(X, "75R", "+5V", f"IR_A{s}", fp=FP_R1206)
# Visible check LED on the back: lights whenever the IR string is driven.
R(X, "1k", "+5V", "IR_CHK_A")
LED(X, "red (IR)", "IR_CHK_A", "IR_CHK_K", tag="D_IRCHK")  # same basic part as CHG
SJ(X, "IR_CHK_K", "IR_K", tag="JP_IRLED")

# ── Buzzer (magnetic MLT-8530, 16 Ω coil, LEDC square wave) ──
Z = "buzzer"
R(Z, "100R", "BUZ_PWM", "BUZ_GATE")
R(Z, "10k", "BUZ_GATE", "GND")
part(
    Z,
    "Q",
    "Transistor_FET",
    "Q_NMOS_GSD",
    "AO3400A",
    "Package_TO_SOT_SMD:SOT-23",
    "C20917",
    {"1": "BUZ_GATE", "2": "GND", "3": "BUZ_K"},
    tag="Q_BUZ",
)
# 5 V / (16 Ω coil + 33 R) ≈ 100 mA peak: 0.33 W if the pin were held high → 1210
# (0.5 W) survives a stuck-high GPIO; the firmware still drives it as a tone
# (spkr_tone=ON), never DC.
R(Z, "33R", "+5V", "BUZ_A", fp=FP_R1210)
part(
    Z,
    "BZ",
    "Device",
    "Buzzer",
    "MLT-8530",
    "Buzzer_Beeper:MagneticBuzzer_CUI_CMT-8504-100-SMT",
    "C94599",
    {"1": "BUZ_A", "2": "BUZ_K"},
    tag="BZ",
)
part(
    Z,
    "D",
    "Device",
    "D",
    "1N4148W flyback",
    "Diode_SMD:D_SOD-123",
    "C81598",
    {"1": "BUZ_A", "2": "BUZ_K"},
)

# ── PIR (AM312 module soldered onboard) + reed ──
S = "sense"
part(
    S,
    "J",
    "Connector_Generic",
    "Conn_01x03",
    "AM312 PIR",
    "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
    "",
    {"1": "+3V3", "2": "PIR_OUT", "3": "GND"},
    tag="J_PIR",
)
C(S, "100nF", "+3V3", tag="C_PIR")
# Reed on JST-SH: a third connector family, nothing else fits it.
part(
    S,
    "J",
    "Connector_Generic",
    "Conn_01x02",
    "REED",
    "Connector_JST:JST_SH_SM02B-SRSS-TB_1x02-1MP_P1.00mm_Horizontal",
    "C160402",
    {"1": "REED", "2": "GND"},
    tag="J_REED",
)
R(S, "10k", "+3V3", "REED", tag="R_REED")

# ── Radio socket: full UART through an SC16IS740 I²C bridge (0x48, A1=A0=VDD) clocked
#    by a 14.7456 MHz CMOS oscillator (always on; a crystal would stop in the bridge's
#    sleep mode, but the 5032 part found no room near the chip — review 3); any XIAO
#    plugs into J7 (its D6=TX, D7=RX). Nothing else of the socket
#    is wired: on the XIAO nRF52840 + Wio-SX1262 D1-D5 and D8-D10 drive the radio,
#    and MeshCore/Meshtastic sensor builds are I²C masters (review 3).
N = "meshcore"
part(
    N,
    "U",
    "Interface_UART",
    "SC16IS740",
    "SC16IS740IPW (0x48)",
    "Package_SO:TSSOP-16_4.4x5mm_P0.65mm",
    "C407851",
    {
        "1": "+3V3",
        "2": "+3V3",
        "3": "+3V3",
        "5": "I2C_SCL",
        "6": "I2C_SDA",
        "8": "+3V3",
        "9": "GND",
        "11": "GND",
        "12": "MC_TX",
        "13": "MC_RX",
        "14": "+3V3",
        "7": "IRQ",
        "15": "UART_CLK",
    },  # 4 SO, 10 RTS, 16 XTAL2 unused; CTS low = always clear to send; IRQ open-drain onto D5
    tag="U_UART",
)
C(N, "100nF", "+3V3", tag="C_UART")
part(
    N,
    "Y",
    "Oscillator",
    "ASE-xxxMHz",
    "14.7456MHz",
    "Oscillator:Oscillator_SMD_Abracon_ASE-4Pin_3.2x2.5mm",
    "C2901566",
    {"1": "+3V3", "2": "GND", "3": "UART_CLK", "4": "+3V3"},
    tag="Y_UART",
)
C(N, "100nF", "+3V3", tag="C_OSC")
R(N, "1k", "MC_TX", "MC_NRF_RX")
R(N, "1k", "MC_NRF_TX", "MC_RX")
R(N, "1k", "EXT_RX", "MC_RX")  # EXT pin 5 gets its own 1k: never tied to the nRF's TX
# The socket's 5 V is switchable so the budka can power-cycle a wedged radio: a P-FET
# high side, held ON by default (TCA9534 pins power up as inputs → the 100k pull-up keeps
# the N-FET on → P gate low). Driving MESH_EN low turns the radio off.
part(
    N,
    "Q",
    "Transistor_FET",
    "Q_PMOS_GSD",
    "AO3401A",
    "Package_TO_SOT_SMD:SOT-23",
    "C15127",
    {"1": "MESH_G", "2": "+5V", "3": "MESH_SW"},
    tag="Q_MESH",
)
R(N, "100k 1%", "+5V", "MESH_G")
part(
    N,
    "Q",
    "Transistor_FET",
    "Q_NMOS_GSD",
    "AO3400A",
    "Package_TO_SOT_SMD:SOT-23",
    "C20917",
    {"1": "MESH_EN", "2": "GND", "3": "MESH_G"},
    tag="Q_MESHEN",
)
R(N, "100k 1%", "+3V3", "MESH_EN")
# The nRF XIAO's 5V pin is its USB VBUS: a Schottky keeps a USB cable on it from
# back-feeding the board's 5 V rail.
part(
    N,
    "D",
    "Device",
    "D_Schottky",
    "B5819W",
    "Diode_SMD:D_SOD-123",
    "C8598",
    {"1": "MESH_5V", "2": "MESH_SW"},
    tag="D_MESH5V",
)
part(
    N,
    "J",
    "Connector_Generic",
    "Conn_02x07_Counter_Clockwise",
    "Radio XIAO (MeshCore nRF52840)",
    "rev4:XIAO_SOCKET14",
    "",
    {"7": "MC_NRF_TX", "8": "MC_NRF_RX", "13": "GND", "14": "MESH_5V"},
    tag="J_MESH",
)

# ── Expansion header (hand-fit, 2.54 mm): power, the bridge UART (when MeshCore
#    isn't plugged in) and 7 GPIOs from a TCA9534 I²C expander (0x20, A2..A0 = GND).
#    UART pins sit behind the same 1k series resistors as the MeshCore socket.
part(
    N,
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
        "4": "GP0",
        "5": "GP1",
        "6": "GP2",
        "7": "GP3",
        "9": "GP4",
        "10": "GP5",
        "11": "GP6",
        "12": "MESH_EN",
        "13": "GPIO_INT",
    },  # P7 = radio power; ~INT onto the shared IRQ line only through JP4
    tag="U_GPIO",
)
# Open by default: floating EXT inputs would otherwise keep firing the shared IRQ.
SJ(N, "GPIO_INT", "IRQ", bridged=False, tag="JP_GPIOINT")
C(N, "100nF", "+3V3", tag="C_GPIO")
part(
    N,
    "J",
    "Connector_Generic",
    "Conn_01x14",
    "EXT 5V 3V3 GND TX RX GP0-6 GND GND",
    "Connector_PinHeader_2.54mm:PinHeader_1x14_P2.54mm_Vertical",
    "",
    {
        "1": "+5V",
        "2": "+3V3",
        "3": "GND",
        "4": "MC_NRF_RX",
        "5": "EXT_RX",
        "6": "GP0",
        "7": "GP1",
        "8": "GP2",
        "9": "GP3",
        "10": "GP4",
        "11": "GP5",
        "12": "GP6",
        "13": "GND",
        "14": "GND",
    },  # GP7 now switches the radio socket's 5 V
    tag="J_EXT",
)

# JP5 (bridged): XIAO 5V pin from the boost (via D_XIAO5V); cut it once the XIAO runs
# from SYS on its BAT+ pad. Defined last so the jumpers keep their numbers JP1-JP5.
SJ("mcu", "XIAO_5V", "XIAO_5V_PIN", tag="JP_XIAO5V")
# JP6/JP7 (bridged): the pressure sensor's bus branch — cut both to drop it off I2C.
SJ(BUS, "I2C_SDA", "BARO_SDA", tag="JP_BARO_SDA")
SJ(BUS, "I2C_SCL", "BARO_SCL", tag="JP_BARO_SCL")
# SC16IS740 RX has no internal pull-up (datasheet table 2): it floated with no radio
# plugged in / radio off → noise characters, spurious IRQ wakes (review 4). Defined
# last so the existing R numbers stay put.
R(N, "100k 1%", "+3V3", "MC_RX", tag="R_MCRX_PU")

# ── Mechanics: 4 × M2.5 in the corners ──
for i in range(4):
    part(
        "flags",
        "H",
        "Mechanical",
        "MountingHole",
        "M2.5",
        "MountingHole:MountingHole_2.7mm_M2.5",
        "",
        {},
        tag=f"H{i}",
    )

# ── JLC part numbers for the generic passives (checked against JLC assembly
#    stock, 2026-10-30). Key: (value as written above, footprint).
PASSIVE_LCSC = {
    ("100nF", FP_C): "C1525",  # 16 V — only on 3V3/SYS/5V nets
    ("100nF 50V", FP_C0603): "C14663",  # VBUS/PMID see up to 24 V
    ("47nF 25V", FP_C): "C285062",
    ("1nF 50V", FP_C): "C1523",
    ("4.7uF 10V", FP_C0805): "C1779",  # 25 V part
    ("10uF 10V", FP_C0805): "C15850",  # 25 V part
    ("10uF 35V", FP_C1206): "C13585",  # 50 V part
    ("22uF 10V", FP_C0805): "C45783",  # 25 V part
    ("10k", FP_R): "C25744",
    ("4k7", FP_R): "C25900",
    ("1k", FP_R): "C11702",
    ("100R", FP_R): "C25076",
    ("100k 1%", FP_R): "C25741",
    ("3k0 1%", FP_R): "C2909355",  # C25784 not buyable at JLC
    ("5k1 1%", FP_R): "C25905",
    ("30k1 1%", FP_R): "C29402",
    ("732k 1%", FP_R): "C5159692",  # C27016 ran out at JLC
    ("75R", FP_R1206): "C17987",  # 250 mW
    ("33R", FP_R1210): "C2933819",  # 500 mW
    ("2R2", FP_R0805): "C17521",
    ("2.2uF 50V", FP_C0805): "C377773",
    ("10k B3435 (103AT)", FP_R): "C2889040",
    ("red (CHG)", FP_LED): "C2286",
    ("red (IR)", FP_LED): "C2286",
    ("1M", FP_R): "C26083",
}
for _items in BLOCKS.values():
    for _p in _items:
        if not _p["lcsc"]:
            _p["lcsc"] = PASSIVE_LCSC.get((_p["value"], _p["fp"]), "")

# ── ERC power flags ──
F = "flags"
# Only nets with no power-output pin on them (BQ25798/TPS61022 already drive the rest).
for net in ("+3V3", "GND", "VBUS", "XIAO_5V"):
    part(F, "#FLG", "power", "PWR_FLAG", "PWR_FLAG", "", "", {"1": net})

# Block layout on an A2 sheet (234 x 165 grid): origin, columns, pitch (grid units).
LAYOUT = {
    "charger": ((15, 40), 1, 11),
    "power": ((40, 8), 6, 11),
    "boost": ((40, 100), 6, 11),
    "mcu": ((125, 8), 2, 14),
    "i2c": ((125, 30), 5, 11),
    "ir": ((125, 70), 5, 11),
    "buzzer": ((125, 108), 5, 11),
    "sense": ((180, 8), 4, 11),
    "meshcore": ((180, 30), 3, 14),
    "flags": ((180, 130), 4, 8),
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
        f'\t\t(instances (project "chytra-budka-rev4" (path "/" (reference "{p["ref"]}") (unit 1))))'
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
        '\t(title_block\n\t\t(title "Chytrá Budka rev4 — all-in-one")\n'
        '\t\t(date "2026-10-29")\n\t\t(rev "4.0-draft")\n\t)\n'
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
