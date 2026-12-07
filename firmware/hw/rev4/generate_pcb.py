#!/usr/bin/env python3
"""
Place the rev4 board (chytra-budka-rev4.kicad_pcb) from the parts/nets defined
in generate_sch.py — one source of truth for both.

Front (faces the faceplate): XIAO + Sense camera, 4 IR LEDs, PIR. Everything
else on the back. Placement only: routing comes after (Freerouting), the power
stage needs a human pass against the BQ25798 layout guide (datasheet 8.4).

Run with the system python (pcbnew module):  python3 generate_pcb.py
"""

import itertools
import json
import math
import os
import sys

import pcbnew
from generate_sch import BLOCKS

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "chytra-budka-rev4.kicad_pcb")
FP_DIR = "/usr/share/kicad/footprints"
LOCAL_LIB = os.path.join(HERE, "rev4.pretty")

# rev4.1: everything moved 3 mm in from the rev4 positions to free the corners
# for M2.5 mounting holes.
MARGIN = 3.0
BOARD_W, BOARD_H = 52.0 + 2 * MARGIN, 54.5 + 2 * MARGIN
XIAO_XY = (32.55 + MARGIN, 25.0 + MARGIN)  # pin-field centre, USB end at -X
# Lens centre 2.0 mm in from the XIAO's USB edge: the value the printed faceplate (v012)
# fits the real module with (Seeed's 3D model says ~3.5, an earlier guess here 5.5).
LENS_FROM_USB_EDGE = 2.0
CAMERA = (XIAO_XY[0] - 12.05 + LENS_FROM_USB_EDGE, XIAO_XY[1])  # lens centre

# Courtyard = the two header strips only: the module rides 2.5 mm up on the header
# plastic, and its BAT+ pogo pin / wire hole live underneath it on purpose.
# XIAO land pattern, copied pad-for-pad from Seeed's OPL XIAO-ESP32-S3-DIP
# (pin 1 at (+7.62,-7.62), USB-C at +X) and turned 180° so USB-C points -X:
# pins 1-7 (D0..D6) on y = +7.62 running +X, pins 8-14 on y = -7.62 running -X.
# rev4 had this mirrored — 5 V would have landed on GPIO1 (review 2026-10-30).
# Lens LENS_FROM_USB_EDGE in from the USB edge (fab circle below).
XIAO_FP = """(footprint "XIAO_DIP14"
  (version 20241229) (generator "chytra-budka") (layer "F.Cu")
  (descr "Seeed XIAO 2x7 THT (Seeed OPL land pattern turned 180 deg): pin 1 = D0 at (-7.62,+7.62), USB-C at -X")
  (property "Reference" "U**" (at 0 -10.2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
  (property "Value" "XIAO" (at 0 10.2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
  (attr through_hole)
  (fp_rect (start -12.05 -8.9) (end 10.43 8.9) (stroke (width 0.15) (type solid)) (fill no) (layer "F.SilkS"))
  (fp_rect (start -9.15 -8.95) (end 9.15 -6.29) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))
  (fp_rect (start -9.15 6.29) (end 9.15 8.95) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))
  (fp_circle (center -10.05 0) (end -6.8 0) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))
  (fp_text user "USB" (at -11 0 90) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.12))))
  (fp_text user "1" (at -9.4 7.62 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
{pads}
{models})
"""
# KiCad 3D: a 1x07 model runs along footprint +Y; -90° about Z lays it along +X.
_HDR = "${KICAD10_3DMODEL_DIR}/Connector_PinHeader_2.54mm.3dshapes/PinHeader_1x07_P2.54mm_Vertical.step"
_SOCK = "${KICAD10_3DMODEL_DIR}/Connector_PinSocket_2.54mm.3dshapes/PinSocket_1x07_P2.54mm_Vertical.step"


# The XIAO's own headers: plastic between the boards, long pins down through ours
# (180° about X flips the model; 90° about Z then lays it along +X), plus Seeed's
# Sense STEP in the footprint frame (xiao_model.py; not in git, 5 MB).
XIAO_STEP = "${KIPRJMOD}/../rev4/rev4.3dshapes/XIAO_ESP32S3_Sense.step"


def _models(path):
    if path == _HDR:
        rows = "\n".join(
            f'  (model "{path}" (offset (xyz -7.62 {y} 2.54)) (scale (xyz 1 1 1)) (rotate (xyz 180 0 90)))'
            for y in (-7.62, 7.62)
        )
        return (
            rows
            + f'\n  (model "{XIAO_STEP}" (offset (xyz 0 0 0)) (scale (xyz 1 1 1)) (rotate (xyz 0 0 0)))'
        )
    return "\n".join(
        f'  (model "{path}" (offset (xyz -7.62 {y} 0)) (scale (xyz 1 1 1)) (rotate (xyz 0 0 -90)))'
        for y in (-7.62, 7.62)
    )


def xiao_pad_xy(n):
    if n <= 7:
        return -7.62 + (n - 1) * 2.54, 7.62
    return 7.62 - (n - 8) * 2.54, -7.62


POGO_FP = """(footprint "Pogo_D2.0_SMD"
  (version 20241229) (generator "chytra-budka") (layer "F.Cu")
  (descr "2 mm SMD pogo pin (BWCD-L3W2.0H1.0, LCSC C2988082), hand-fit")
  (attr smd exclude_from_pos_files exclude_from_bom)
  (property "Reference" "J**" (at 0 -2.2 0) (layer "F.SilkS") (hide yes) (effects (font (size 1 1) (thickness 0.15))))
  (property "Value" "pogo" (at 0 2.2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
  (fp_circle (center 0 0) (end 1.0 0) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))
  (pad "1" smd circle (at 0 0) (size 2.3 2.3) (layers "F.Cu" "F.Mask"))
)
"""
# No courtyards on purpose: both sit inside the XIAO's own courtyard, under the module.
WIRE_FP = """(footprint "BatWire_D1.5_Drill0.8"
  (version 20241229) (generator "chytra-budka") (layer "F.Cu")
  (descr "Hole for a wire from the XIAO BAT+ pad (fallback to the pogo pin)")
  (attr through_hole exclude_from_pos_files exclude_from_bom)
  (property "Reference" "J**" (at 0 -1.8 0) (layer "F.SilkS") (hide yes) (effects (font (size 1 1) (thickness 0.15))))
  (property "Value" "wire" (at 0 1.8 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
  (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers "*.Cu" "*.Mask"))
)
"""


# Tokmas BMP388 (LCSC C54582187), datasheet fig. 6: 2.0 × 2.0 body, 10 pads 0.25 × 0.275,
# 0.5 pitch, 0.10 from the body edge (centres ±0.7625). Land pads: centres ±0.8, 0.6–1.0 mm out.
# Pin 1 (VDDIO) bottom-left in top view, counter-clockwise (fig. 5).
_BMP_PADS = [
    ("1", -0.25, 0.80, 0.25, 0.40),
    ("2", 0.25, 0.80, 0.25, 0.40),
    ("3", 0.80, 0.5, 0.40, 0.25),
    ("4", 0.80, 0.0, 0.40, 0.25),
    ("5", 0.80, -0.5, 0.40, 0.25),
    ("6", 0.25, -0.80, 0.25, 0.40),
    ("7", -0.25, -0.80, 0.25, 0.40),
    ("8", -0.80, -0.5, 0.40, 0.25),
    ("9", -0.80, 0.0, 0.40, 0.25),
    ("10", -0.80, 0.5, 0.40, 0.25),
]
BMP388_FP = """(footprint "Tokmas_LGA-10_2x2mm_P0.5mm"
  (version 20241229) (generator "chytra-budka") (layer "F.Cu")
  (descr "Tokmas BMP388 LGA-10 2x2 mm, 0.5 mm pitch (LCSC C54582187 datasheet fig. 6)")
  (attr smd)
  (property "Reference" "U**" (at 0 -1.9 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
  (property "Value" "BMP388" (at 0 1.9 0) (layer "F.Fab") (effects (font (size 0.5 0.5) (thickness 0.08))))
  (fp_rect (start -1.0 -1.0) (end 1.0 1.0) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))
  (fp_rect (start -1.3 -1.3) (end 1.3 1.3) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))
  (fp_line (start -1.15 1.15) (end -0.6 1.15) (stroke (width 0.12) (type solid)) (layer "F.SilkS"))
  (fp_line (start -1.15 1.15) (end -1.15 0.85) (stroke (width 0.12) (type solid)) (layer "F.SilkS"))
  (fp_circle (center -1.3 1.3) (end -1.22 1.3) (stroke (width 0.12) (type solid)) (fill yes) (layer "F.SilkS"))
{pads}
)
"""


def write_xiao_footprint():
    os.makedirs(LOCAL_LIB, exist_ok=True)
    pads = []
    for n in range(1, 15):
        x, y = xiao_pad_xy(n)
        shape = "rect" if n == 1 else "circle"
        pads.append(
            f'  (pad "{n}" thru_hole {shape} (at {x:.2f} {y:.2f}) (size 1.7 1.7) (drill 1.0)'
            ' (layers "*.Cu" "*.Mask"))'
        )
    with open(os.path.join(LOCAL_LIB, "XIAO_DIP14.kicad_mod"), "w") as f:
        f.write(XIAO_FP.replace("{pads}", "\n".join(pads)).replace("{models}", _models(_HDR)))
    with open(os.path.join(LOCAL_LIB, "Pogo_D2.0_SMD.kicad_mod"), "w") as f:
        f.write(POGO_FP)
    with open(os.path.join(LOCAL_LIB, "BatWire_D1.5_Drill0.8.kicad_mod"), "w") as f:
        f.write(WIRE_FP)
    bmp_pads = "\n".join(
        f'  (pad "{n}" smd rect (at {x} {y}) (size {w} {h}) (layers "F.Cu" "F.Paste" "F.Mask"))'
        for n, x, y, w, h in _BMP_PADS
    )
    with open(os.path.join(LOCAL_LIB, "Tokmas_LGA-10_2x2mm_P0.5mm.kicad_mod"), "w") as f:
        f.write(BMP388_FP.replace("{pads}", bmp_pads))
    # Socket variant (MeshCore XIAO): the module hovers ~8 mm up on two 1x7
    # socket strips, so only the strips claim board area — the full outline
    # moves to Fab, and THT leads of other parts may sit between the strips.
    sock = (
        XIAO_FP.replace('"XIAO_DIP14"', '"XIAO_SOCKET14"')
        .replace("Seeed XIAO 2x7 THT", "Seeed XIAO on 2x 1x7 sockets")
        .replace(
            "(fp_rect (start -12.3 -9.15) (end 10.68 9.15) (stroke (width 0.05) (type solid)) "
            '(fill no) (layer "F.CrtYd"))',
            "(fp_rect (start -9.15 -8.95) (end 9.15 -6.29) (stroke (width 0.05) (type solid)) "
            '(fill no) (layer "F.CrtYd"))\n'
            "  (fp_rect (start -9.15 6.29) (end 9.15 8.95) (stroke (width 0.05) (type solid)) "
            '(fill no) (layer "F.CrtYd"))',
        )
        .replace(
            '(layer "F.SilkS"))\n  (fp_rect (start -9.15',
            '(layer "F.Fab"))\n  (fp_rect (start -9.15',
            1,
        )
    )
    with open(os.path.join(LOCAL_LIB, "XIAO_SOCKET14.kicad_mod"), "w") as f:
        f.write(sock.replace("{pads}", "\n".join(pads)).replace("{models}", _models(_SOCK)))


# Anchors by schematic tag → (x, y, rotation°, side), mm seen from the FRONT.
# JST footprints open toward +Y at 0° (MP pads at +Y); a back-side part is
# mirrored in X by the flip, so "opening to the right edge" on the back is 270°.
# IR ring: two rows of three, mirrored about the lens's horizontal axis (the
# XIAO body sits right of the lens). LED_D3.0mm: origin on pad 1, body +1.27 X.
IR_ROWS_Y = (CAMERA[1] - 12.2, CAMERA[1] + 12.2)
IR_COLS_X = (CAMERA[0] - 8.0, CAMERA[0], CAMERA[0] + 8.0)
M = MARGIN

PLACE = {
    # front: camera stack, PIR (IR ring added below)
    "U_XIAO": (*XIAO_XY, 0, "F"),
    # under the XIAO: its BAT+ pad (Seeed OPL ESP32S3.kicad_pcb, BAT0 at -4.444/-0.384
    # from the pin-field centre, top view) → our frame (-0.384, +4.444); wire hole beside
    "J_POGO": (XIAO_XY[0] - 0.384, XIAO_XY[1] + 4.444, 0, "F"),
    "J_BATWIRE": (XIAO_XY[0] + 2.8, XIAO_XY[1] + 4.444, 0, "F"),
    "J_PIR": (47.0 + M, 9.0 + M, 0, "F"),
    # back, top edge: Qwiic, reed (JST-SH), OLED socket; buzzer between them
    "J_QWIIC": (7.0 + M, 3.8 + M, 180, "B"),
    "J_REED": (27.6 + M, 4.2 + M, 180, "B"),
    "J_OLED": (39.0 + M, 2.5 + M, 270, "B"),
    "BZ": (17.2 + M, 5.6 + M, 0, "B"),
    # back: inside sensors (left, away from the charger and the XIAO)
    "U_SHT": (6.0 + M, 10.5 + M, 0, "B"),
    "U_BME": (3.5 + M, 16.5 + M, 0, "B"),
    "SW_BTN": (4.0 + M, 26.0 + M, 90, "B"),
    # back: MeshCore socket bottom-left (its strips straddle the lower IR row)
    "J_MESH": (11.5 + M, 39.0 + M, 180, "B"),  # USB of the plugged XIAO toward the left edge
    # back, right edge: panel terminal, battery (openings outward)
    "J_SOLAR": (49.0 + M, 22.0 + M, 270, "B"),  # wire entry is +Y at 0°
    "J_BAT": (46.4 + M, 33.5 + M, 270, "B"),
    # back: 5 V boost right next to the charger's SYS column (short, fat SYS path).
    # Review round 2: hot loop SW → VOUT → Cout → GND kept tight — inductor's SW
    # pad level with pin 5, 100 nF + 22 uF straight above VOUT (pin 6) with their
    # GND on vias into In1, two more GND vias at pin 4, input cap at pins 2/3.
    "U_BOOST": (47.1 + M, 45.0 + M, 0, "B"),
    "L_BOOST": (43.42 + M, 46.6 + M, 90, "B"),  # SW pad (2) up, SYS pad toward C_SYS
    "C_BOUT_HF": (46.39 + M, 43.05 + M, 90, "B"),  # + pad toward pin 6
    "C_BOUT0": (44.4 + M, 41.9 + M, 90, "B"),
    "C_BIN": (49.4 + M, 46.0 + M, 270, "B"),  # SYS pad toward pins 2/3
    # expansion header along the bottom edge (front-mounted pins, hand-fit)
    "J_EXT": (8.8, BOARD_H - 1.9, 270, "B"),  # all connectors on the back
    # mounting holes in the corners
    "H0": (3.4, 3.4, 0, "F"),
    "H1": (BOARD_W - 3.4, 3.4, 0, "F"),
    "H2": (3.4, BOARD_H - 3.4, 0, "F"),
    "H3": (BOARD_W - 3.4, BOARD_H - 3.4, 0, "F"),
}
for _i in range(6):
    PLACE[f"D_IR{_i + 1}"] = (IR_COLS_X[_i % 3] - 1.27, IR_ROWS_Y[_i // 3], 0, "F")

# BQ25798 block, laid out per datasheet 8.4.1 / EVM SLUUCB5 §3 in the IC's own
# frame (footprint coords, power pins 25-29 along -Y): 100 nF PMID/SYS right
# at pins 29/25, SW1-GND-SW2 corridor between them, 1 uH above, PMID bulk caps
# in a column on -X, SYS bulk on +X, BAT caps on +X below the SYS column.
# The block sits on the back rotated 180°, which (with the flip's X mirror)
# maps local (x, y) → board (ox + x, oy - y): the inductor ends up at the
# bottom edge and the I²C/INT side faces the XIAO.
CHARGER_ORIGIN = (34.5 + M, 42.9 + M)
CHARGER_LOCAL = {  # tag → (x, y, rot) in the IC frame
    "U_CHG": (0.0, 0.0, 0),
    "C_PMID_HF": (-1.95, -4.0, 90),  # 0603 (50 V): wider, so further out
    "C_SYS_HF": (1.6, -3.5, 90),
    "L_CHG": (0.0, -7.9, 0),
    "C_PMID0": (-5.4, -2.6, 180),
    "C_PMID1": (-5.4, -5.1, 180),
    "C_PMID2": (-5.4, -7.6, 180),
    "C_SYS0": (4.7, -2.9, 0),
    "C_SYS1": (4.7, -5.15, 0),
    "C_SYS2": (4.7, -7.4, 0),
    "C_SYS3": (4.7, -9.65, 0),
    "C_BAT0": (4.6, -0.6, 0),
    "R_BATP": (3.5, 1.2, 0),
}


def charger_to_board(x, y, rot):
    ox, oy = CHARGER_ORIGIN
    return ox + x, oy - y, (rot + 180) % 360


# Hand-routed charger power stage, local frame. Clearances checked against the
# 0.2 mm local override on the BQ25798 pads: 0.25 mm leaving the pad, 0.5–0.6 mm
# once clear of the pin row. Locked, so Freerouting keeps them.
#   (net, [points], widths per segment); "pad:TAG:N" = that pad's centre.
CHARGER_TRACKS = [
    # SW1/SW2 rise straight out of the pin row, then fan out to the inductor;
    # the PMID/SYS stubs peel off outward, the power GND pin goes up the middle
    # to three vias (review: one thin via was its only return).
    (
        "SW1",
        ["pad:U_CHG:28", (-0.45, -3.1), (-0.85, -3.5), (-0.85, -4.6), "pad:L_CHG:1"],
        [0.25, 0.25, 0.6, 0.6],
    ),
    (
        "SW2",
        ["pad:U_CHG:26", (0.45, -3.1), (0.85, -3.5), (0.85, -4.6), "pad:L_CHG:2"],
        [0.25, 0.25, 0.6, 0.6],
    ),
    ("GND", ["pad:U_CHG:27", (0.0, -3.6), (0.0, -6.0)], [0.25, 0.5]),
    ("PMID", ["pad:U_CHG:29", (-0.9, -2.45), "pad:C_PMID_HF:1"], [0.3, 0.3]),
    ("SYS", ["pad:U_CHG:25", (0.9, -2.45), "pad:C_SYS_HF:1"], [0.3, 0.3]),
    ("BQ_BATP", ["pad:U_CHG:18", (2.6, 0.8), "pad:R_BATP:1"], [0.2, 0.2]),
    # BAT pins 22/23 joined and taken to the first BAT cap
    ("VBAT", ["pad:U_CHG:22", (2.6, -0.8), "pad:C_BAT0:1"], [0.2, 0.3]),
    ("VBAT", ["pad:U_CHG:23", (2.6, -1.2), (2.6, -0.8)], [0.2, 0.3]),
    # PROG: short stub to a via between the BATP and VBAT pre-routes (the router
    # kept failing this one inside the pin row).
    ("BQ_PROG", ["pad:U_CHG:20", (2.75, 0.0)], [0.2]),
    ("REGN", ["pad:U_CHG:5", (-2.75, 0.0)], [0.2]),  # same trick on the left side
    ("GND", ["pad:C_PMID_HF:2", (-1.95, -5.6)], [0.3]),
    ("GND", ["pad:C_SYS_HF:2", (2.3, -4.0)], [0.3]),
]
# Boost pre-routes, board coordinates (same format as CHARGER_TRACKS).
BOOST_TRACKS = [
    ("BOOST_SW", ["pad:U_BOOST:5", (48.7, 48.0), (47.3, 48.0)], [0.35, 0.5]),
    ("+5V", ["pad:U_BOOST:6", "pad:C_BOUT_HF:1"], [0.35]),
    ("+5V", ["pad:C_BOUT_HF:1", "pad:C_BOUT0:1"], [0.4]),
    ("GND", ["pad:U_BOOST:4", (49.39, 49.25), (48.65, 49.4)], [0.35, 0.35]),
    ("GND", ["pad:C_BOUT_HF:2", (49.39, 44.8)], [0.3]),
    ("GND", ["pad:C_BOUT_HF:2", (48.65, 45.3)], [0.3]),
    ("GND", ["pad:C_BOUT0:2", (47.4, 43.0)], [0.4]),
    ("GND", ["pad:C_BOUT0:2", (46.3, 43.95)], [0.4]),
    ("SYS", ["pad:U_BOOST:2", "pad:C_BIN:1"], [0.35]),
    ("SYS", ["pad:U_BOOST:3", (51.3, 48.5), "pad:C_BIN:1"], [0.35, 0.35]),
    ("GND", ["pad:C_BIN:2", (52.4, 51.0)], [0.4]),
    ("GND", ["pad:C_BIN:2", (53.6, 49.95)], [0.4]),
]
BOOST_VIAS = [
    ("GND", (49.39, 49.25)),
    ("GND", (48.65, 49.4)),
    ("GND", (49.39, 44.8)),
    ("GND", (48.65, 45.3)),
    ("GND", (47.4, 43.0)),
    ("GND", (46.3, 43.95)),
    ("GND", (52.4, 51.0)),
    ("GND", (53.6, 49.95)),
]
# BTST1 cap → SW1: a via on the SW1 pre-route right below the IC, In2 to a via at
# the cap's SW1 pad (review round 2: the router's SW1 detour was 15 mm long).
BTST1_SW1_VIA = (-0.85, -4.0)  # charger frame
CHARGER_VIAS = [
    ("BQ_PROG", (2.75, 0.0)),
    ("REGN", (-2.75, 0.0)),
    ("GND", (0.0, -4.2)),
    ("GND", (0.0, -5.1)),
    ("GND", (0.0, -6.0)),
    ("GND", (-1.95, -5.6)),
    ("GND", (2.3, -4.0)),
]


def preroute(board, fps, tags, tracks, vias, frame):
    """Locked tracks/vias; "pad:TAG:N" = that pad's centre, tuples go through frame."""

    def point(p):
        if isinstance(p, str):
            _, tag, num = p.split(":")
            pad = next(q for q in fps[tags[tag]][0].Pads() if q.GetNumber() == num)
            return pad.GetPosition()
        x, y = frame(p)
        return pcbnew.VECTOR2I(mm(x), mm(y))

    for name, pts, widths in tracks:
        net = board.FindNet(name)
        for a, b, w in zip(pts[:-1], pts[1:], widths, strict=True):
            tr = pcbnew.PCB_TRACK(board)
            tr.SetStart(point(a))
            tr.SetEnd(point(b))
            tr.SetWidth(mm(w))
            tr.SetLayer(pcbnew.B_Cu)
            tr.SetNet(net)
            tr.SetLocked(True)
            board.Add(tr)
    for name, (x, y) in vias:
        v = pcbnew.PCB_VIA(board)
        v.SetPosition(point((x, y)))
        v.SetWidth(mm(0.45))
        v.SetDrill(mm(0.25))
        v.SetNet(board.FindNet(name))
        v.SetLocked(True)
        board.Add(v)


# Escape stubs: pad → straight out from the footprint centre, past a keep-out the
# router won't cross (the SHT4x has a no-copper area under the sensor membrane;
# Freerouting stops just short of those pads otherwise). tag → (pads, length mm)
STUBS = {"U_SHT": (("1", "2", "3", "4"), 0.9)}


stub_ends = {}


def escape_stubs(board, fps, tags):
    for tag, (pads, length) in STUBS.items():
        fp = fps[tags[tag]][0]
        c = fp.GetPosition()
        for pad in fp.Pads():
            if pad.GetNumber() not in pads:
                continue
            p = pad.GetPosition()
            dx, dy = p.x - c.x, p.y - c.y
            # leave along the dominant axis (the pad rows), not diagonally
            ux, uy = (1 if dx > 0 else -1, 0) if abs(dx) >= abs(dy) else (0, 1 if dy > 0 else -1)
            tr = pcbnew.PCB_TRACK(board)
            tr.SetStart(p)
            tr.SetEnd(pcbnew.VECTOR2I(p.x + mm(length) * ux, p.y + mm(length) * uy))
            tr.SetWidth(mm(0.2))
            tr.SetLayer(pcbnew.B_Cu if fp.IsFlipped() else pcbnew.F_Cu)
            tr.SetNet(pad.GetNet())
            tr.SetLocked(True)
            board.Add(tr)
            if tag == "U_SHT" and pad.GetNetname() == "+3V3":
                stub_ends["C_SHT"] = (tr.GetEnd(), ux, uy)
                continue  # its decoupling cap sits on this stub end instead of a via
            # a via on the stub end gives the router an easy target on any layer
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(tr.GetEnd())
            v.SetWidth(mm(0.45))
            v.SetDrill(mm(0.25))
            v.SetNet(pad.GetNet())
            v.SetLocked(True)
            board.Add(v)


HOLE_KEEP = 3.0  # radius around the M2.5 holes kept clear of parts/tracks/vias (head, nut)
# Side-entry connectors: keep the strip between the mouth and the board edge free
# (review round 2: a diode sat in front of the reed plug). tag → direction.
MOUTH = {"J_REED": "-y", "J_QWIIC": "-y", "J_BAT": "+x", "J_SOLAR": "+x"}


class Copper:
    """Rough copper map (pads as boxes, tracks as capsules, vias/holes as circles)
    so post-placement vias and stubs can be dropped without DRC errors."""

    CLR = 0.2  # mm, over the 0.13 class clearance

    def __init__(self, board):
        T = pcbnew.ToMM
        self.items = []  # (kind, net, layers, geom)
        self.holes = []  # (x, y, r_drill)
        for fp in board.GetFootprints():
            for pad in fp.Pads():
                b = pad.GetBoundingBox()
                box = (T(b.GetLeft()), T(b.GetTop()), T(b.GetRight()), T(b.GetBottom()))
                if pad.HasHole():
                    layers = {"F", "In2", "B"}
                    c = pad.GetPosition()
                    self.holes.append((T(c.x), T(c.y), T(pad.GetDrillSize().x) / 2))
                else:
                    layers = {"B"} if pad.IsOnLayer(pcbnew.B_Cu) else {"F"}
                self.items.append(("pad", pad.GetNetname(), layers, box))
        for tr in board.GetTracks():
            if isinstance(tr, pcbnew.PCB_VIA):
                c = tr.GetPosition()
                self.add_via(tr.GetNetname(), T(c.x), T(c.y), T(tr.GetWidth(pcbnew.F_Cu)) / 2)
            else:
                a, b = tr.GetStart(), tr.GetEnd()
                lay = {pcbnew.F_Cu: "F", pcbnew.B_Cu: "B", pcbnew.In2_Cu: "In2"}.get(tr.GetLayer())
                if lay:
                    seg = (T(a.x), T(a.y), T(b.x), T(b.y), T(tr.GetWidth()) / 2)
                    self.items.append(("track", tr.GetNetname(), {lay}, seg))

    def add_via(self, net, x, y, r=0.225, drill=0.125):
        self.items.append(("via", net, {"F", "In2", "B"}, (x, y, r)))
        self.holes.append((x, y, drill))

    def add_track(self, net, layer, a, b, w):
        self.items.append(("track", net, {layer}, (*a, *b, w / 2)))

    @staticmethod
    def _dist(kind, geom, x, y):
        if kind == "pad":
            x0, y0, x1, y1 = geom
            return math.hypot(max(x0 - x, 0, x - x1), max(y0 - y, 0, y - y1))
        if kind == "via":
            return math.hypot(x - geom[0], y - geom[1]) - geom[2]
        ax, ay, bx, by, hw = geom
        dx, dy = bx - ax, by - ay
        t = (
            0.0
            if dx == dy == 0
            else max(0, min(1, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy)))
        )
        return math.hypot(x - ax - t * dx, y - ay - t * dy) - hw

    def clear(self, net, layers, x, y, r):
        if not (0.6 < x < BOARD_W - 0.6 and 0.6 < y < BOARD_H - 0.6):
            return False
        for kind, n, lay, geom in self.items:
            if lay & layers:
                gap = self.CLR if n != net or (kind == "pad" and "In2" in layers) else -1
                if self._dist(kind, geom, x, y) - r < gap:
                    return False
        return True

    def via_ok(self, net, x, y, r=0.225, drill=0.125):
        if any(math.hypot(x - hx, y - hy) < HOLE_KEEP + r for hx, hy in HOLE_XY):
            return False
        if any(math.hypot(x - hx, y - hy) < hr + drill + 0.3 for hx, hy, hr in self.holes):
            return False
        return self.clear(net, {"F", "In2", "B"}, x, y, r)

    def seg_ok(self, net, layer, a, b, w):
        n = max(2, int(math.hypot(b[0] - a[0], b[1] - a[1]) / 0.05))
        return all(
            self.clear(
                net, {layer}, a[0] + (b[0] - a[0]) * k / n, a[1] + (b[1] - a[1]) * k / n, w / 2
            )
            for k in range(n + 1)
        )


HOLE_XY = []  # filled in main() from the H* anchors


def add_via(board, cu, net, x, y):
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    v.SetWidth(mm(0.45))
    v.SetDrill(mm(0.25))
    v.SetNet(board.FindNet(net))
    v.SetLocked(True)
    board.Add(v)
    cu.add_via(net, x, y)


def add_track(board, cu, net, layer, a, b, w):
    tr = pcbnew.PCB_TRACK(board)
    tr.SetStart(pcbnew.VECTOR2I(mm(a[0]), mm(a[1])))
    tr.SetEnd(pcbnew.VECTOR2I(mm(b[0]), mm(b[1])))
    tr.SetWidth(mm(w))
    tr.SetLayer({"F": pcbnew.F_Cu, "B": pcbnew.B_Cu, "In2": pcbnew.In2_Cu}[layer])
    tr.SetNet(board.FindNet(net))
    tr.SetLocked(True)
    board.Add(tr)
    cu.add_track(net, layer, a, b, w)


def _xy(p):
    return pcbnew.ToMM(p.x), pcbnew.ToMM(p.y)


def cap_gnd_vias(board, fps):
    """BQ25798 8.4.1 / review round 2: every decoupling cap's GND pad gets its own
    via(s) into the In1 plane — two for the charger/boost caps, one elsewhere.
    The stitcher keeps away from pads, so nothing else puts them there."""
    cu = Copper(board)
    gnd_vias = [(x, y) for kind, n, _, (x, y, *_) in cu.items if kind == "via" and n == "GND"]
    added = missing = 0
    for ref, (fp, block) in sorted(fps.items()):
        if not ref.startswith("C") or not fp.IsFlipped():
            continue
        pads = list(fp.Pads())
        g = next((q for q in pads if q.GetNetname() == "GND"), None)
        o = next((q for q in pads if q.GetNetname() not in ("GND", "")), None)
        if g is None or o is None:
            continue
        gx, gy = _xy(g.GetPosition())
        ox, oy = _xy(o.GetPosition())
        d = math.hypot(gx - ox, gy - oy)
        ux, uy = (gx - ox) / d, (gy - oy) / d
        vx, vy = -uy, ux
        b = g.GetBoundingBox()
        w, h = pcbnew.ToMM(b.GetWidth()) / 2, pcbnew.ToMM(b.GetHeight()) / 2
        along, across = (w, h) if abs(ux) > abs(uy) else (h, w)
        want = 2 if block in ("power", "boost") else 1
        want -= sum(math.hypot(x - gx, y - gy) < along + 1.0 for x, y in gnd_vias)
        cands = []
        for k in (0.0, 0.3, 0.7):
            cands += [
                (gx + ux * (along + 0.4 + k), gy + uy * (along + 0.4 + k)),
                (gx + vx * (across + 0.4 + k), gy + vy * (across + 0.4 + k)),
                (gx - vx * (across + 0.4 + k), gy - vy * (across + 0.4 + k)),
            ]
            cands += [
                (
                    gx + ux * (along + 0.4 + k) + s * vx * 0.6,
                    gy + uy * (along + 0.4 + k) + s * vy * 0.6,
                )
                for s in (-1, 1)
            ]
        for x, y in cands:
            if want <= 0:
                break
            if any(math.hypot(x - a, y - c) < 0.9 for a, c in gnd_vias):
                continue
            if cu.via_ok("GND", x, y) and cu.seg_ok("GND", "B", (gx, gy), (x, y), 0.3):
                add_track(board, cu, "GND", "B", (gx, gy), (x, y), 0.3)
                add_via(board, cu, "GND", x, y)
                gnd_vias.append((x, y))
                want -= 1
                added += 1
        missing += max(want, 0)
    print(f"  cap GND vias: {added} added, {missing} wanted but no room")


def btst1_hop(board, fps, tags):
    cu = Copper(board)
    c = fps[tags["C_BTST1"]][0]
    pad = next(q for q in c.Pads() if q.GetNetname() == "SW1")
    px, py = _xy(pad.GetPosition())
    ax, ay, _ = charger_to_board(*BTST1_SW1_VIA, 0)
    if not cu.via_ok("SW1", ax, ay):
        print("! BTST1 hop: no room for the SW1 via")
        return
    best = None
    for r10 in range(6, 20, 1):
        r = r10 / 10
        for k in range(24):
            a = 2 * math.pi * k / 24
            x, y = px + r * math.cos(a), py + r * math.sin(a)
            if not (cu.via_ok("SW1", x, y) and cu.seg_ok("SW1", "B", (px, py), (x, y), 0.3)):
                continue
            for path in (
                [(ax, ay), (x, y)],
                [(ax, ay), (ax, y), (x, y)],
                [(ax, ay), (x, ay), (x, y)],
            ):
                if all(cu.seg_ok("SW1", "In2", p, q, 0.3) for p, q in itertools.pairwise(path)):
                    L = sum(math.dist(p, q) for p, q in itertools.pairwise(path)) + r
                    if best is None or best[0] > L:
                        best = (L, (x, y), path)
                    break
    if best is None:
        print("! BTST1 hop: no In2 path")
        return
    L, (x, y), path = best
    add_via(board, cu, "SW1", ax, ay)
    add_via(board, cu, "SW1", x, y)
    add_track(board, cu, "SW1", "B", (px, py), (x, y), 0.3)
    for p, q in itertools.pairwise(path):
        add_track(board, cu, "SW1", "In2", p, q, 0.3)
    print(f"  BTST1 → SW1: {L:.1f} mm (was ~15 mm)")


def lga_keepout(board, fps, tags):
    """Rule area: no tracks/vias under the pressure sensor's body (review 4: mask-covered
    copper under a 2×2 mm LGA with almost no standoff can tilt it)."""
    fp = fps[tags["U_BME"]][0]
    x, y = _xy(fp.GetPosition())
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetLayer(pcbnew.B_Cu)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    for fn in ("SetDoNotAllowZoneFills", "SetDoNotAllowCopperPour"):
        if hasattr(z, fn):
            getattr(z, fn)(False)
    poly = z.Outline()
    poly.NewOutline()
    h = 0.5  # inside the pad ring (pads start 0.6 mm out)
    for cx, cy in ((-h, -h), (h, -h), (h, h), (-h, h)):
        poly.Append(mm(x + cx), mm(y + cy))
    board.Add(z)


def hole_keepouts(board):
    """Rule areas: no tracks/vias under the screw head / nut on either side."""
    for hx, hy in HOLE_XY:
        z = pcbnew.ZONE(board)
        z.SetIsRuleArea(True)
        ls = pcbnew.LSET()
        ls.AddLayer(pcbnew.F_Cu)
        ls.AddLayer(pcbnew.B_Cu)
        z.SetLayerSet(ls)
        z.SetDoNotAllowTracks(True)
        z.SetDoNotAllowVias(True)
        z.SetDoNotAllowPads(False)
        z.SetDoNotAllowFootprints(False)
        for fn in ("SetDoNotAllowZoneFills", "SetDoNotAllowCopperPour"):
            if hasattr(z, fn):
                getattr(z, fn)(False)
        poly = z.Outline()
        poly.NewOutline()
        r = HOLE_KEEP - 0.3
        for k in range(24):
            a = 2 * math.pi * k / 24
            poly.Append(mm(hx + r * math.cos(a)), mm(hy + r * math.sin(a)))
        board.Add(z)


# Silkscreen: board name/version and what every jumper and connector is for.
# (text, x, y, side, size) — x/y seen from the front. Every text is nudged off
# pads, edges and other texts by silkscreen(); one that can't fit is reported.
SILK = [
    # inside the MeshCore socket strips: the one roomy spot on the back
    ("Chytrá Budka rev4.4", 10.0 + M, 36.8 + M, "B", 1.0),
    ("Chytrá Budka rev4.4  2026-10", 16.0 + M, 1.6 + M, "F", 1.0),
    # beside the solar terminal's solder joints; the back is full since J_EXT moved there
    ("SOLAR Voc(STC)<=20V", BOARD_W - 2.0, 27.0, "F", 1.0),
    ("EXT: 3V3 logic", 25.0, BOARD_H - 7.5, "F", 1.0),  # RX takes 3.3 V, not 5 V
]
# Labels next to tagged parts: tag → (text, dx, dy) relative to the part, back side.
LABELS = {
    # between the plug's mouth and the board edge, where the cable goes in
    # polarity in the same text, "+" at the VBAT pin's end (pin 1 is at -y). Reading
    # bottom → top, the string's start is at +y: so "-" first (checked in the render)
    "J_BAT": ("- BAT +", 6.9, 0.0),
    "J_REED": ("REED", 0.0, -3.4),
    "J_QWIIC": ("QWIIC", 0.0, -4.2),
    "J_OLED": ("OLED", 0.0, 4.4),
    "J_MESH": ("RADIO / UART", 0.0, 0.0),
    "J_PIR": ("PIR", -3.4, 0.0, "F"),  # beside its 3 pins, not under the OLED's 4
}
# Jumper and indicator-LED labels: right by the part on the back, first fit wins, each
# tag's texts from clearest to shortest. The part's own reference is hidden (the label
# carries the jumper number). Placed in this order: the smallest spots first.
NEAR_LABELS = {
    "JP_GPIOINT": ["JP4 INT", "JP4"],  # open: expander ~INT → the shared IRQ (D5)
    "JP_XIAO5V": ["JP5 XIAO 5V", "JP5 5V", "JP5"],  # bridged; cut once the XIAO runs on BAT+
    "JP_IRLED": ["JP3 IR CHECK LED", "JP3 IR LED", "JP3"],  # bridged; cut: no red check LED
    "JP_BARO_SDA": ["JP6 JP7 PRESSURE", "JP6/7 PRESS", "JP6 JP7"],
    "JP_PULLUP": ["JP2 I2C PULL-UP", "JP2 PULLUP", "JP2"],
    "JP_BYPASS": ["JP1 BAT BYPASS", "JP1 BYPASS", "JP1"],  # open: emergency VBAT → SYS
    "D_CHG": ["CHG"],
    "D_IRCHK": ["IR ON", "IR"],
}
# Where the search starts, relative to the part (default: on it). JP1 sits by the BAT
# plug's edge label: start below the pad, so the two don't read as one "BAT JP1".
NEAR_START = {"JP_BYPASS": (1.5, 3.3)}
NEAR_TRIES = [  # (side, angle, reach mm) — 1 mm text only (the 1 mm text-height rule)
    ("B", 0, 2.5),
    ("B", 270, 2.5),
    ("B", 0, 4.5),
    ("B", 270, 4.5),
    ("B", 0, 6.5),
    ("B", 270, 6.5),
]
# One label per pin, at the pad (review round 2: a sentence-long label read
# backwards against the pins on the mirrored side). tag → (side, (dx, dy), angle, {pad: text})
# Upright text rule (the usual convention, "readable from the bottom or right edge"):
# vertical text reads bottom → top as seen from its own side — 270° on the
# (mirrored) back, 90° on the front.
PIN_LABELS = {
    # full names, upright along the board edge (3 letters don't fit the 2.54 pitch flat)
    "J_OLED": ("B", (0.0, -2.9), 270, {"1": "SDA", "2": "SCL", "3": "GND", "4": "VCC"}),
    "J_EXT": (
        "F",
        (0.0, -2.6),
        90,
        dict(
            zip(
                [str(i) for i in range(1, 15)],
                ["5V", "3V3", "G", "TX", "RX", "0", "1", "2", "3", "4", "5", "6", "G", "G"],
                strict=True,
            )
        ),
    ),
}
# J_EXT's body is on the back, but the charger crowds that side: the full row of pin
# names goes on the roomy front only (a back row with gaps read worse than none).
OPTIONAL_LABELS = set()
# Polarity marks right at the power connector pins: tag → {pad: mark}.
# Named, not bare +/-: the solar "-" and battery "+" share one gap (review 3).
# On the back the solar "-" would land on the battery plug, so only "+" there; the
# front (free around the terminal's joints) gets both.
PIN_MARKS = {"J_SOLAR": {"1": "SOL+"}}  # (the battery's polarity is in its edge label)
FRONT_MARKS = {"J_SOLAR": ({"1": "SOL+", "2": "SOL-"}, -3.4)}  # tag → (marks, dx)


# Every other part is packed as close as possible to its home (ref or x,y).
HOME = {  # block → tag or (x, y)
    "power": "U_CHG",
    "boost": "U_BOOST",
    "i2c": (39.0 + M, 19.5 + M),
    "ir": (9.0 + M, 21.0 + M),
    "buzzer": "BZ",
    "sense": (44.0 + M, 16.0 + M),
    "meshcore": (42.0 + M, 18.0 + M),
    "mcu": "SW_BTN",
    "flags": (BOARD_W / 2, BOARD_H / 2),
}
HOME_TAG = {  # tag → tag or (x, y)
    "D_XIAO5V": (23.5 + M, 31.0 + M),
    "R_REED": "J_REED",
    "C_PIR": "J_PIR",
    "TH_BAT": "J_BAT",
    "C_SHT": "U_SHT",
    "C_BME": "U_BME",
    "JP_BARO_SDA": "U_BME",
    "JP_BARO_SCL": "JP_BARO_SDA",
    "R_MCRX_PU": "U_UART",
    "JP_BYPASS": (40.0 + M, 38.5 + M),
    "U_UART": (42.0 + M, 18.0 + M),
    "Y_UART": "U_UART",
    "C_UART": "U_UART",
    "U_GPIO": "J_EXT",
    "C_GPIO": "U_GPIO",
    "C_OSC": "Y_UART",
    "Q_MESH": "D_MESH5V",
    "JP_XIAO5V": "D_XIAO5V",
    "Q_MESHEN": "Q_MESH",
    "JP_GPIOINT": "U_GPIO",
    "U_ESD": "J_QWIIC",
    "Q_REV": "J_BAT",
}
NET_HOME = {  # parts on these nets (untagged) gather around a tagged part
    "VSOLAR": "J_SOLAR",
    "SNUB": "J_SOLAR",
    "QREV_G": "Q_REV",
    "BUTTON": "SW_BTN",
    "MC_NRF_TX": "J_MESH",
    "MC_NRF_RX": "J_MESH",
    "MESH_5V": "J_MESH",
    "MESH_G": "Q_MESH",
    "EXT_RX": "J_EXT",
}
EDGE = 0.4  # copper/courtyard keep-in from the board edge
GAP = 0.15  # extra air between courtyards
GAP_POWER = 0.6  # charger/boost parts: leave escape lanes for vias around the QFNs


def mm(v):
    return pcbnew.FromMM(v)


# The OLED boot logo's artwork (house + bird + "CHYTRÁ BUDKA", rev4.4), made by
# ../logo_footprint.py from images/chytra-budka-house-mono.svg. 14 mm wide is the
# smallest with every line ≥ 0.15 mm. side → (width mm, preferred centre); a side
# with no free 14 mm spot goes without.
LOGO_FP = "rev4:Logo_ChytraBudka_House_{size:g}mm"
LOGOS = {"F": (14.0, (10.0, 20.0)), "B": (14.0, (23.0, 20.5))}
LOGO_BOX = []  # (side, box) once placed; SilkMap skips polygons, so texts get told


# Footprints whose KiCad 3D model isn't shipped (nor in kicad-packages3D):
# a plain body-sized box, so the renders don't show the part as bare pads.
# name → (x0, y0, x1, y1, height, rgb), footprint frame, mm (body from the Fab layer)
PLACEHOLDER_3D = {
    "JST_PH_S2B-PH-SM4-TB_1x02-1MP_P2.00mm_Horizontal": (
        -3.95,
        -1.6,
        3.95,
        4.4,
        4.8,
        (0.93, 0.93, 0.88),
    ),
    "SW_Push_1P1T_XKB_TS-1187A": (-2.55, -2.55, 2.55, 2.55, 1.5, (0.2, 0.2, 0.2)),
    "Oscillator_SMD_Abracon_ASE-4Pin_3.2x2.5mm": (-1.6, -1.25, 1.6, 1.25, 1.0, (0.75, 0.75, 0.75)),
    "Pogo_D2.0_SMD": (-1.0, -1.0, 1.0, 1.0, 2.5, (0.85, 0.7, 0.2)),
    "MagneticBuzzer_CUI_CMT-8504-100-SMT": (-4.25, -4.25, 4.25, 4.25, 3.0, (0.1, 0.1, 0.1)),
    "Texas_RQM0029A_VQFN-29_4x4mm_P0.4mm": (-2.0, -2.0, 2.0, 2.0, 0.9, (0.15, 0.15, 0.15)),
    "Sensirion_DFN-4_1.5x1.5mm_P0.8mm_SHT4x_NoCentralPad": (
        -0.75,
        -0.75,
        0.75,
        0.75,
        0.5,
        (0.15, 0.15, 0.15),
    ),
}
PLACEHOLDER_DIR = "rev4.3dshapes"


def write_placeholder_models():
    os.makedirs(os.path.join(HERE, PLACEHOLDER_DIR), exist_ok=True)
    for name, (x0, y0, x1, y1, h, rgb) in PLACEHOLDER_3D.items():
        u = 1 / 2.54  # VRML models in KiCad are in 0.1-inch units, +Y = board up
        with open(os.path.join(HERE, PLACEHOLDER_DIR, f"{name}.wrl"), "w") as f:
            f.write(
                "#VRML V2.0 utf8\n"
                f"Transform {{ translation {(x0 + x1) / 2 * u:.4f} {-(y0 + y1) / 2 * u:.4f} {h / 2 * u:.4f}\n"
                f"  children Shape {{ appearance Appearance {{ material Material {{ diffuseColor {rgb[0]} {rgb[1]} {rgb[2]} }} }}\n"
                f"    geometry Box {{ size {(x1 - x0) * u:.4f} {(y1 - y0) * u:.4f} {h * u:.4f} }} }} }}\n"
            )


def placeholder_model(fp):
    name = str(fp.GetFPID().GetLibItemName())
    if name not in PLACEHOLDER_3D:
        return
    fp.Models().clear()
    m = pcbnew.FP_3DMODEL()
    m.m_Filename = f"${{KIPRJMOD}}/{PLACEHOLDER_DIR}/{name}.wrl"
    fp.Models().push_back(m)


def load_fp(fpid):
    lib, name = fpid.split(":")
    path = LOCAL_LIB if lib == "rev4" else os.path.join(FP_DIR, f"{lib}.pretty")
    fp = pcbnew.FootprintLoad(path, name)
    if fp is None:
        raise FileNotFoundError(fpid)
    fp.SetFPID(pcbnew.LIB_ID(lib, name))
    placeholder_model(fp)
    return fp


def flip_to_back(fp):
    try:
        fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
    except (AttributeError, TypeError):
        fp.Flip(fp.GetPosition(), False)


CORNER_R = 2.0  # rounded corners (free at JLC); the M2.5 holes sit 3.4 mm in


def outline(board):
    r, w, h = CORNER_R, BOARD_W, BOARD_H
    edges = [((r, 0), (w - r, 0)), ((w, r), (w, h - r)), ((w - r, h), (r, h)), ((0, h - r), (0, r))]
    # corner arcs: start, mid, end (clockwise in board coordinates, y down)
    d = r * (1 - math.sqrt(0.5))
    arcs = [
        ((w - r, 0), (w - d, d), (w, r)),
        ((w, h - r), (w - d, h - d), (w - r, h)),
        ((r, h), (d, h - d), (0, h - r)),
        ((0, r), (d, d), (r, 0)),
    ]
    for a, b in edges:
        seg = pcbnew.PCB_SHAPE(board)
        seg.SetShape(pcbnew.SHAPE_T_SEGMENT)
        seg.SetStart(pcbnew.VECTOR2I(mm(a[0]), mm(a[1])))
        seg.SetEnd(pcbnew.VECTOR2I(mm(b[0]), mm(b[1])))
        seg.SetLayer(pcbnew.Edge_Cuts)
        seg.SetWidth(mm(0.1))
        board.Add(seg)
    for a, m_, b in arcs:
        arc = pcbnew.PCB_SHAPE(board)
        arc.SetShape(pcbnew.SHAPE_T_ARC)
        arc.SetArcGeometry(*(pcbnew.VECTOR2I(mm(p[0]), mm(p[1])) for p in (a, m_, b)))
        arc.SetLayer(pcbnew.Edge_Cuts)
        arc.SetWidth(mm(0.1))
        board.Add(arc)


def gnd_plane(board, net, layer):
    zone = pcbnew.ZONE(board)
    zone.SetLayer(layer)
    zone.SetNet(net)
    poly = zone.Outline()
    poly.NewOutline()
    for x, y in [
        (0.3, 0.3),
        (BOARD_W - 0.3, 0.3),
        (BOARD_W - 0.3, BOARD_H - 0.3),
        (0.3, BOARD_H - 0.3),
    ]:
        poly.Append(mm(x), mm(y))
    zone.SetLocalClearance(mm(0.25))
    zone.SetMinThickness(mm(0.2))
    board.Add(zone)


# JLCPCB 4-layer limits (jlcpcb.com/capabilities/pcb-capabilities, 2026-10):
# trace/space 0.09 mm, via 0.15/0.25 mm, PTH ring 0.15 mm, hole-hole 0.45 mm
# (pads), copper-edge 0.2 mm, silk 0.15 mm line / 1.0 mm text. We keep margin.
RULES = dict(
    track_min=0.1,
    clearance_min=0.127,
    via_min=0.45,
    drill_min=0.2,
    ring_min=0.1,
    hole_to_hole=0.25,
    hole_clearance=0.2,
    edge=0.3,
    silk_h=1.0,
    silk_w=0.15,
)
# Net classes: (track, clearance, via Ø, via drill) mm. 0.3 mm on the charger
# nets because the BQ25798 power pads are 0.2 mm wide at 0.4–0.45 mm pitch;
# carry current with copper pours after routing.
NETCLASSES = {
    "Default": (0.2, 0.13, 0.45, 0.25),
    "Charger": (0.3, 0.13, 0.5, 0.25),  # panel side ≤ 0.6 A; BQ pins pre-routed
    "Wide": (0.6, 0.15, 0.6, 0.3),  # SYS / battery: 1–1.7 A (review: 0.3 mm was too thin)
    "Power5V": (0.4, 0.15, 0.6, 0.3),  # SOT-563 pads at 0.5 mm pitch cap this
}
NET_TO_CLASS = {
    "Charger": ["VBUS", "VSOLAR", "SNUB", "PMID", "SW1", "SW2", "BQ_BATP", "BOOST_SW"],
    "Wide": ["SYS", "VBAT", "BAT_N"],
    "Power5V": [
        "+5V",
        "XIAO_5V",
        "XIAO_5V_PIN",
        "MESH_5V",
        "MESH_SW",
        "IR_K",
        "IR_A*",
        "BUZ_A",
        "BUZ_K",
    ],
}


def tidy_silk(board):
    """Silkscreen only where a human looks while bringing the board up:
    connectors, ICs, LEDs, jumpers, the buzzer. Passive refs stay on Fab."""
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        # connectors, jumpers and LEDs carry name labels instead (OLED, JP2 I2C PULL-UP, CHG…)
        keep = ref.startswith(("U", "BZ", "Q"))
        fp.Reference().SetVisible(keep)
        fp.Value().SetVisible(False)


class SilkMap:
    """Boxes a silkscreen text must stay off: pads (clipped by the mask anyway),
    footprint silk lines, texts already placed, the board edge."""

    def __init__(self, board):
        self.boxes = {"F": [], "B": []}
        for fp in board.GetFootprints():
            # tall bodies hide silk; so does the XIAO, 2.5 mm up on its headers
            if fp.GetReference().startswith(("J", "BZ", "SW")) or "XIAO" in fp.GetValue():
                side = "B" if fp.IsFlipped() else "F"
                cy = fp.GetCourtyard(pcbnew.B_CrtYd if side == "B" else pcbnew.F_CrtYd)
                for o in range(cy.OutlineCount()):  # per outline: the socket strips are two
                    self.boxes[side].append(self._box(cy.Outline(o).BBox()))
            for pad in fp.Pads():
                b = pad.GetBoundingBox()
                for side in ("F", "B"):
                    if pad.HasHole() or pad.IsOnLayer(pcbnew.B_Cu if side == "B" else pcbnew.F_Cu):
                        self.boxes[side].append(self._box(b, 0.15))
            for g in fp.GraphicalItems():
                lay = g.GetLayer()
                side = "F" if lay == pcbnew.F_SilkS else "B" if lay == pcbnew.B_SilkS else None
                if side is None or not isinstance(g, pcbnew.PCB_SHAPE):
                    continue
                if g.GetShape() == pcbnew.SHAPE_T_RECT:
                    pts = [g.GetStart(), g.GetEnd()]
                    x0, x1 = sorted(p.x for p in pts)
                    y0, y1 = sorted(p.y for p in pts)
                    for e in (
                        (x0, y0, x1, y0),
                        (x0, y1, x1, y1),
                        (x0, y0, x0, y1),
                        (x1, y0, x1, y1),
                    ):
                        self.boxes[side].append(tuple(pcbnew.ToMM(v) for v in e))
                elif g.GetShape() != pcbnew.SHAPE_T_POLY:
                    self.boxes[side].append(self._box(g.GetBoundingBox(), 0.1))
            for t in fp.GraphicalItems():  # footprint silk texts (pin-1 marks etc.)
                lay = t.GetLayer()
                if (
                    isinstance(t, pcbnew.PCB_TEXT)
                    and t.IsVisible()
                    and lay in (pcbnew.F_SilkS, pcbnew.B_SilkS)
                ):
                    self.boxes["F" if lay == pcbnew.F_SilkS else "B"].append(
                        self._box(t.GetBoundingBox(), 0.1)
                    )

    @staticmethod
    def _box(b, m=0.0):
        T = pcbnew.ToMM
        return (T(b.GetLeft()) - m, T(b.GetTop()) - m, T(b.GetRight()) + m, T(b.GetBottom()) + m)

    def fits(self, box, side):
        x0, y0, x1, y1 = box
        if x0 < 0.3 or y0 < 0.3 or x1 > BOARD_W - 0.3 or y1 > BOARD_H - 0.3:
            return False
        return not any(
            x0 < b[2] and b[0] < x1 and y0 < b[3] and b[1] < y1 for b in self.boxes[side]
        )

    def place(self, item, side, what, hide=False, quiet=False, reach=None):
        """Nudge item (text or field) to the nearest free spot: within 5 mm for
        board texts, 2 mm for references (hidden when there's no room)."""
        p0 = item.GetPosition()
        reach = reach if reach is not None else (2.0 if hide else 5.0)
        n = int(reach / 0.3)
        offs = sorted(
            ((i * 0.3, j * 0.3) for i in range(-n, n + 1) for j in range(-n, n + 1)),
            key=lambda o: math.hypot(*o),
        )
        for dx, dy in offs:
            item.SetPosition(pcbnew.VECTOR2I(p0.x + mm(dx), p0.y + mm(dy)))
            box = self._box(item.GetBoundingBox(), 0.05)
            if self.fits(box, side):
                self.boxes[side].append(box)
                return True
        item.SetPosition(p0)
        if quiet:
            return False
        if hide:
            item.SetVisible(False)
        else:
            self.boxes[side].append(self._box(item.GetBoundingBox(), 0.05))
            print(f"! silk: no clear spot for {what!r}")
        return False


def _text(board, silk, s, x, y, side, size=1.0, angle=0):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetLayer(pcbnew.B_SilkS if side == "B" else pcbnew.F_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(0.15 if size <= 1.0 else 0.18))
    t.SetTextAngleDegrees(angle)
    if side == "B":
        t.SetMirrored(True)
    board.Add(t)
    if not silk.place(t, side, s, quiet=True):
        t.SetTextAngleDegrees(angle + (270 if side == "B" else 90))  # upright text rule
        silk.place(t, side, s)


def _fixed_text(board, silk, s, x, y, side, angle):
    """Exactly here (rows of pin names line up); reserve its box for later texts."""
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetLayer(pcbnew.B_SilkS if side == "B" else pcbnew.F_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(mm(1.0), mm(1.0)))
    t.SetTextThickness(mm(0.15))
    t.SetTextAngleDegrees(angle)
    t.SetMirrored(side == "B")
    board.Add(t)
    silk.boxes[side].append(SilkMap._box(t.GetBoundingBox(), 0.1))


def _near_text(board, silk, s, x, y, side, angle, reach, size=1.0):
    """Within `reach` mm of (x, y) or not at all."""
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetLayer(pcbnew.B_SilkS if side == "B" else pcbnew.F_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(0.15))
    t.SetTextAngleDegrees(angle)
    t.SetMirrored(side == "B")
    board.Add(t)
    if silk.place(t, side, s, quiet=True, reach=reach):
        return True
    board.Remove(t)
    return False


def _optional_text(board, silk, s, x, y, side, angle):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetLayer(pcbnew.B_SilkS if side == "B" else pcbnew.F_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(mm(1.0), mm(1.0)))
    t.SetTextThickness(mm(0.15))
    t.SetTextAngleDegrees(angle)
    t.SetMirrored(side == "B")
    board.Add(t)
    if not silk.place(t, side, s, quiet=True, reach=0.3):
        board.Remove(t)


def place_logo(board, obstacles, side):
    """The free logo-sized square nearest the preferred spot on `side`, clear of
    every courtyard and THT pad."""
    size, prefer = LOGOS[side]
    fp = load_fp(LOGO_FP.format(size=size))
    board.Add(fp)
    lb = fp.GetBoundingBox()
    hw, hh = pcbnew.ToMM(lb.GetWidth()) / 2 + 0.3, pcbnew.ToMM(lb.GetHeight()) / 2 + 0.3
    half = max(hw, hh)
    best = None
    for gx in range(int((hw + 1) * 4), int((BOARD_W - hw - 1) * 4)):
        for gy in range(int((hh + 1) * 4), int((BOARD_H - hh - 1) * 4)):
            x, y = gx / 4, gy / 4
            d = math.hypot(x - prefer[0], y - prefer[1])
            if best and d >= best[0]:
                continue
            box = (mm(x - hw), mm(y - hh), mm(x + hw), mm(y + hh))
            if any(math.hypot(x - hx, y - hy) < HOLE_KEEP + half for hx, hy in HOLE_XY):
                continue
            if not any(
                box[0] < b[2] and b[0] < box[2] and box[1] < b[3] and b[1] < box[3]
                for b, _ in obstacles[side]
            ):
                best = (d, x, y)
    if best is None:
        print(f"! logo: no free spot on {side}")
        board.Remove(fp)
        return
    _, x, y = best
    fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    if side == "B":
        flip_to_back(fp)
    LOGO_BOX.append((side, (x - hw, y - hh, x + hw, y + hh)))
    print(f"  logo {size:g} mm on {side} at ({x:.1f}, {y:.1f})")


def silkscreen(board, fps, tags):
    silk = SilkMap(board)
    for side, box in LOGO_BOX:
        silk.boxes[side].append(box)
    for s, x, y, side, size in SILK:
        _text(board, silk, s, x, y, side, size)
    for tag, (side, (dx, dy), angle, labels) in PIN_LABELS.items():
        fp = fps[tags[tag.removesuffix("_B")]][0]
        for pad in fp.Pads():
            if pad.GetNumber() in labels:
                x, y = _xy(pad.GetPosition())
                s = labels[pad.GetNumber()]
                if tag in OPTIONAL_LABELS:
                    _optional_text(board, silk, s, x + dx, y + dy, side, angle)
                else:  # a row of pin names stays a row: no nudging one of them
                    _fixed_text(board, silk, s, x + dx, y + dy, side, angle)
    for tag, marks in PIN_MARKS.items():
        # outboard of the body along the pin row, where a fitted part can't hide it
        fp = fps[tags[tag]][0]
        pads = {
            q.GetNumber(): _xy(q.GetPosition()) for q in fp.Pads() if q.GetNumber() in ("1", "2")
        }
        (ax, ay), (bx, by) = pads["1"], pads["2"]
        d = math.hypot(bx - ax, by - ay)
        ux, uy = (bx - ax) / d, (by - ay) / d
        cy = SilkMap._box(fp.GetCourtyard(pcbnew.B_CrtYd).BBox())
        for num, sgn in (("1", -1), ("2", 1)):
            if num not in marks:
                continue
            x, y = pads[num]
            while cy[0] - 0.9 < x < cy[2] + 0.9 and cy[1] - 0.9 < y < cy[3] + 0.9:
                x, y = x + sgn * ux * 0.2, y + sgn * uy * 0.2
            _text(board, silk, marks[num], x, y, "B", 1.0)
    for tag, (marks, dx) in FRONT_MARKS.items():
        for q in fps[tags[tag]][0].Pads():
            if q.GetNumber() in marks:
                x, y = _xy(q.GetPosition())
                _text(board, silk, marks[q.GetNumber()], x + dx, y, "F")
    for tag, (s, dx, dy, *side) in LABELS.items():
        x, y = _xy(fps[tags[tag]][0].GetPosition())
        _text(board, silk, s, x + dx, y + dy, side[0] if side else "B")
    for tag, texts in NEAR_LABELS.items():
        fp = fps[tags[tag]][0]
        x, y = _xy(fp.GetPosition())
        sx, sy = NEAR_START.get(tag, (0.0, 0.0))
        x, y = x + sx, y + sy
        # nearest first, the clearest text that fits at that distance; never on the
        # front — a jumper's label belongs on the side where it is cut or bridged
        tries = [*NEAR_TRIES, ("B", 0, 9.0), ("B", 270, 9.0)]
        if not any(_near_text(board, silk, s, x, y, *t) for t in tries for s in texts):
            print(f"! silk: no room for '{texts[-1]}' by {fp.GetReference()}")
    for fp in board.GetFootprints():  # visible references last; hidden if no room
        ref = fp.Reference()
        if ref.IsVisible():
            silk.place(ref, "B" if fp.IsFlipped() else "F", fp.GetReference(), hide=True)


def write_project_rules():
    """kicad-cli DRC reads rules/net classes from the .kicad_pro, which the
    Python API doesn't write for a board built from scratch — write it here."""
    pro = os.path.splitext(OUT)[0] + ".kicad_pro"
    try:
        with open(pro) as f:
            data = json.load(f)
    except (FileNotFoundError, json.JSONDecodeError):
        data = {}
    r = RULES
    rules = data.setdefault("board", {}).setdefault("design_settings", {}).setdefault("rules", {})
    rules.update(
        min_clearance=r["clearance_min"],
        min_track_width=r["track_min"],
        min_via_diameter=r["via_min"],
        min_through_hole_diameter=r["drill_min"],
        min_via_annular_width=r["ring_min"],
        min_hole_to_hole=r["hole_to_hole"],
        min_hole_clearance=r["hole_clearance"],
        min_copper_edge_clearance=r["edge"],
        min_text_height=r["silk_h"],
        min_text_thickness=r["silk_w"],
    )
    ns = data.setdefault("net_settings", {})
    ns["classes"] = [
        {
            "name": n,
            "track_width": w,
            "clearance": c,
            "via_diameter": vd,
            "via_drill": vh,
            "microvia_diameter": 0.3,
            "microvia_drill": 0.1,
            "diff_pair_width": 0.2,
            "diff_pair_gap": 0.25,
            "diff_pair_via_gap": 0.25,
            "wire_width": 6,
            "bus_width": 12,
            "line_style": 0,
            "priority": 0 if n == "Default" else 1,
            "schematic_color": "rgba(0, 0, 0, 0.000)",
            "pcb_color": "rgba(0, 0, 0, 0.000)",
        }
        for n, (w, c, vd, vh) in NETCLASSES.items()
    ]
    ns["netclass_patterns"] = [
        {"netclass": cls, "pattern": pat} for cls, pats in NET_TO_CLASS.items() for pat in pats
    ]
    data.setdefault("meta", {"filename": os.path.basename(pro), "version": 3})
    with open(pro, "w") as f:
        json.dump(data, f, indent=2)


def design_rules(board):
    ds = board.GetDesignSettings()
    r = RULES
    ds.m_TrackMinWidth = mm(r["track_min"])
    ds.m_MinClearance = mm(r["clearance_min"])
    ds.m_ViasMinSize = mm(r["via_min"])
    ds.m_MinThroughDrill = mm(r["drill_min"])
    ds.m_ViasMinAnnularWidth = mm(r["ring_min"])
    ds.m_HoleToHoleMin = mm(r["hole_to_hole"])
    ds.m_HoleClearance = mm(r["hole_clearance"])
    ds.m_CopperEdgeClearance = mm(r["edge"])
    ds.m_MinSilkTextHeight = mm(r["silk_h"])
    ds.m_MinSilkTextThickness = mm(r["silk_w"])
    ns = ds.m_NetSettings
    for name, (w, c, vd, vh) in NETCLASSES.items():
        nc = ns.GetDefaultNetclass() if name == "Default" else pcbnew.NETCLASS(name)
        nc.SetTrackWidth(mm(w))
        nc.SetClearance(mm(c))
        nc.SetViaDiameter(mm(vd))
        nc.SetViaDrill(mm(vh))
        if name != "Default":
            ns.SetNetclass(name, nc)
    for cls, pats in NET_TO_CLASS.items():
        for pat in pats:
            ns.SetNetclassPatternAssignment(pat, cls)
    # In1 = solid GND plane; Freerouting treats a power layer as a plane.
    board.SetLayerType(pcbnew.In1_Cu, pcbnew.LT_POWER)


def main():
    write_xiao_footprint()
    write_placeholder_models()
    board = pcbnew.CreateEmptyBoard()
    board.SetCopperLayerCount(4)
    nets = {}

    def net(name):
        if name not in nets:
            n = pcbnew.NETINFO_ITEM(board, name)
            board.Add(n)
            nets[name] = n
        return nets[name]

    fps = {}
    for block, items in BLOCKS.items():
        for p in items:
            if p["ref"].startswith("#"):
                continue
            fp = load_fp(p["fp"])
            fp.SetReference(p["ref"])
            fp.SetValue(p["value"])
            if p["lcsc"]:
                fp.SetField("LCSC", p["lcsc"])
                fp.GetField("LCSC").SetVisible(False)
            for pad in fp.Pads():
                name = p["pins"].get(pad.GetNumber())
                if name:
                    pad.SetNet(net(name))
            board.Add(fp)
            fps[p["ref"]] = (fp, block)

    obstacles = {"F": [], "B": []}

    def put(fp, x, y, rot, side):
        if fp.IsFlipped():
            flip_to_back(fp)
        fp.SetOrientationDegrees(0)
        fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        fp.SetOrientationDegrees(rot)
        if side == "B":
            flip_to_back(fp)

    def boxes(fp, side):
        """Courtyard on its own side; THT pads block both sides."""
        layer = pcbnew.B_CrtYd if side == "B" else pcbnew.F_CrtYd
        cy = fp.GetCourtyard(layer)
        own = [
            (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
            for b in (cy.Outline(i).BBox() for i in range(cy.OutlineCount()))
        ]
        tht = [
            (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
            for b in (pad.GetBoundingBox() for pad in fp.Pads() if pad.HasHole())
        ]
        return own, tht

    def fits(fp, side, gap=GAP):
        own, tht = boxes(fp, side)
        other = "F" if side == "B" else "B"
        lo, hi = mm(EDGE), (mm(BOARD_W - EDGE), mm(BOARD_H - EDGE))
        if any(x0 < lo or y0 < lo or x1 > hi[0] or y1 > hi[1] for x0, y0, x1, y1 in own):
            last_clash[:] = ["board edge"]
            return False
        g = mm(gap)

        def hit(a, b):
            return a[0] < b[2] + g and b[0] < a[2] + g and a[1] < b[3] + g and b[1] < a[3] + g

        clash = [r for a in own for b, r in obstacles[side] if hit(a, b)]
        clash += [r for a in tht for b, r in obstacles[other] if hit(a, b)]
        last_clash[:] = clash
        return not clash

    last_clash = []

    def commit(fp, side):
        own, tht = boxes(fp, side)
        ref = fp.GetReference()
        obstacles[side] += [(b, ref) for b in own]
        obstacles["F" if side == "B" else "B"] += [(b, ref) for b in tht]

    all_parts = [p for items in BLOCKS.values() for p in items if not p["ref"].startswith("#")]
    tags = {p["tag"]: p["ref"] for p in all_parts if p.get("tag")}
    tag_of = {ref: tag for tag, ref in tags.items()}
    place = {tags[t]: v for t, v in PLACE.items()}
    for tag, xyr in CHARGER_LOCAL.items():
        place[tags[tag]] = (*charger_to_board(*xyr), "B")
    for ref, (x, y, rot, side) in place.items():
        fp = fps[ref][0]
        put(fp, x, y, rot, side)
        if not fits(fp, side, gap=0):
            who = sorted({tag_of.get(r, r) for r in last_clash if r != ref})
            print(f"! anchor {tag_of.get(ref, ref)} at ({x:.1f}, {y:.1f}) clashes with {who}")
        commit(fp, side)

    # Screw head / nut and the connector mouths are off limits for packed parts.
    for i in range(4):
        hx, hy = _xy(fps[tags[f"H{i}"]][0].GetPosition())
        HOLE_XY.append((hx, hy))
        box = (mm(hx - HOLE_KEEP), mm(hy - HOLE_KEEP), mm(hx + HOLE_KEEP), mm(hy + HOLE_KEEP))
        obstacles["B"].append((box, f"H{i}"))
        obstacles["F"].append((box, f"H{i}"))
    for tag, d in MOUTH.items():
        b = fps[tags[tag]][0].GetCourtyard(pcbnew.B_CrtYd).BBox()
        x0, y0, x1, y1 = b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom()
        box = (x0, 0, x1, y0) if d == "-y" else (x1, y0, mm(BOARD_W), y1)
        obstacles["B"].append((box, f"{tag} mouth"))

    # Pre-routes depend only on anchors, so lay them now and let the packer
    # treat their copper as obstacles (a packed part once landed on a stub via).
    preroute(
        board,
        fps,
        tags,
        CHARGER_TRACKS,
        CHARGER_VIAS,
        lambda p: charger_to_board(p[0], p[1], 0)[:2],
    )
    preroute(board, fps, tags, BOOST_TRACKS, BOOST_VIAS, lambda p: p)
    escape_stubs(board, fps, tags)
    # SHT40 decoupling cap: its +3V3 pad on the VDD stub end, body pointing out.
    end, ux, uy = stub_ends["C_SHT"]
    c = fps[tags["C_SHT"]][0]
    ex, ey = pcbnew.ToMM(end.x), pcbnew.ToMM(end.y)
    put(c, ex + ux * 0.8, ey + uy * 0.8, 0 if ux else 90, "B")
    vdd = next(q for q in c.Pads() if q.GetNetname() == "+3V3")
    if (pcbnew.ToMM(vdd.GetPosition().x) - ex) * ux + (
        pcbnew.ToMM(vdd.GetPosition().y) - ey
    ) * uy > 0.8:
        put(c, ex + ux * 0.8, ey + uy * 0.8, 180 if ux else 270, "B")  # pad 1 toward the stub
        vdd = next(q for q in c.Pads() if q.GetNetname() == "+3V3")
    tr = pcbnew.PCB_TRACK(board)
    tr.SetStart(end)
    tr.SetEnd(vdd.GetPosition())
    tr.SetWidth(mm(0.2))
    tr.SetLayer(pcbnew.B_Cu)
    tr.SetNet(vdd.GetNet())
    tr.SetLocked(True)
    board.Add(tr)
    place[tags["C_SHT"]] = (ex, ey, 0, "B")
    commit(c, "B")
    for tr in board.GetTracks():
        b = tr.GetBoundingBox()
        box = (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
        if isinstance(tr, pcbnew.PCB_VIA):
            obstacles["F"].append((box, "via"))
            obstacles["B"].append((box, "via"))
        else:
            obstacles["B" if tr.GetLayer() == pcbnew.B_Cu else "F"].append((box, "track"))

    def home_xy(ref, block):
        """Next to the pads of the home part that share a (non-GND) net with
        this part — e.g. a PMID cap lands at BQ25798 pin 29."""
        mine = {pad.GetNetname() for pad in fps[ref][0].Pads()} - {"GND", ""}
        h = HOME_TAG.get(tag_of.get(ref))
        if h is None:
            h = next((NET_HOME[n] for n in mine if n in NET_HOME), HOME[block])
        if isinstance(h, str):
            ic = fps[tags[h]][0]
            hits = [pad.GetPosition() for pad in ic.Pads() if pad.GetNetname() in mine]
            pts = hits or [ic.GetPosition()]
            return (
                sum(pcbnew.ToMM(q.x) for q in pts) / len(pts),
                sum(pcbnew.ToMM(q.y) for q in pts) / len(pts),
            )
        return h

    def depth(ref, seen=()):
        """Parts homed on a packed (not anchored) part go after it — rev4.1 packed
        the UART/GPIO decoupling caps before their ICs, at (0, 0)."""
        if ref in place:
            return 0
        mine = {pad.GetNetname() for pad in fps[ref][0].Pads()} - {"GND", ""}
        h = HOME_TAG.get(tag_of.get(ref))
        if h is None:
            h = next((NET_HOME[n] for n in mine if n in NET_HOME), HOME[fps[ref][1]])
        if not isinstance(h, str) or tags[h] in place or tags[h] in seen:
            return 0
        return 1 + depth(tags[h], (*seen, ref))

    def priority(item):
        ref, (fp, block) = item
        v = fp.GetValue()
        # BQ25798 datasheet 8.4.1 order: 100 nF on PMID/SYS first, then bulk caps
        # and the inductor, REGN, VBUS, BAT; everything else after.
        tag = tag_of.get(ref, "")
        rank = (
            0
            if v.startswith("100nF") or tag in ("C_BTST1", "C_BTST2", "C_REGN", "C_BOUT0", "C_BIN")
            else 1
            if ref.startswith(("C", "L"))
            else 2
        )
        return (depth(ref), 0 if block in ("power", "boost") else 1, rank)

    # Test pads must stay reachable: not under the plugged radio XIAO (review 3).
    jb = fps[tags["J_MESH"]][0].GetBoundingBox(False)
    rb = [pcbnew.ToMM(v) for v in (jb.GetLeft(), jb.GetTop(), jb.GetRight(), jb.GetBottom())]

    def under_radio(x, y):
        return rb[0] - 1.5 < x < rb[2] + 1.5 and rb[1] - 1.5 < y < rb[3] + 1.5

    for ref, (fp, block) in sorted(fps.items(), key=priority):
        if ref in place:
            continue
        hx, hy = home_xy(ref, block)
        done = False
        for r10 in range(0, 400, 5):  # spiral out to 40 mm in 0.5 mm rings
            r = r10 / 10
            steps = max(1, int(2 * math.pi * r / 0.5))
            for k in range(steps):
                a = 2 * math.pi * k / steps
                x, y = hx + r * math.cos(a), hy + r * math.sin(a)
                for rot in (0, 90):
                    put(fp, x, y, rot, "B")
                    if ref.startswith("TP") and under_radio(x, y):
                        continue
                    if fits(fp, "B", GAP_POWER if block in ("power", "boost") else GAP):
                        commit(fp, "B")
                        done = True
                        break
                if done:
                    break
            if done:
                break
        if not done:
            print(f"! no room for {ref}")

    for side in LOGOS:
        place_logo(board, obstacles, side)
    btst1_hop(board, fps, tags)
    cap_gnd_vias(board, fps)
    hole_keepouts(board)
    lga_keepout(board, fps, tags)
    design_rules(board)
    tidy_silk(board)
    silkscreen(board, fps, tags)
    outline(board)
    gnd_plane(board, net("GND"), pcbnew.In1_Cu)
    pcbnew.SaveBoard(OUT, board)
    write_project_rules()
    print(f"✓ {OUT} — {len(board.GetFootprints())} footprints, {len(nets)} nets")


def resilk():
    """Redo the silkscreen on the routed board in place (no re-placement, no re-route):
    drop the board-level texts and the logos, re-place the logos (LOGO_FP) on free
    silk-only ground, then tidy_silk + silkscreen."""
    board = pcbnew.LoadBoard(OUT)
    # `gone` keeps removed items alive: a GC'd removed item segfaults KiCad's swig
    gone = [d for d in board.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT)]
    gone += [fp for fp in board.GetFootprints() if fp.GetReference().startswith("LOGO")]
    for item in gone:
        board.Remove(item)
    parts = [p for items in BLOCKS.values() for p in items if not p["ref"].startswith("#")]
    fps = {
        p["ref"]: (board.FindFootprintByReference(p["ref"]), b)
        for b, items in BLOCKS.items()
        for p in items
        if not p["ref"].startswith("#")
    }
    tags = {p["tag"]: p["ref"] for p in parts if p.get("tag")}
    # logo obstacles: every courtyard on that side, every pad that reaches it, holes
    obstacles = {"F": [], "B": []}
    for fp in board.GetFootprints():
        side = "B" if fp.IsFlipped() else "F"
        cy = fp.GetCourtyard(pcbnew.B_CrtYd if side == "B" else pcbnew.F_CrtYd)
        if cy.OutlineCount():
            obstacles[side].append((cy.BBox(), fp.GetReference()))
        for pad in fp.Pads():
            b = pad.GetBoundingBox()
            box = (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
            for s in ("F", "B"):
                if pad.HasHole() or s == side:
                    obstacles[s].append((box, "pad"))
    for s in obstacles:
        obstacles[s] = [
            (
                (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
                if hasattr(b, "GetLeft")
                else b,
                w,
            )
            for b, w in obstacles[s]
        ]
    for fp in board.GetFootprints():
        if fp.GetReference().startswith("H"):
            HOLE_XY.append(_xy(fp.GetPosition()))
    for side in LOGOS:
        place_logo(board, obstacles, side)
    tidy_silk(board)
    silkscreen(board, fps, tags)
    pcbnew.SaveBoard(OUT, board)
    print(f"✓ {OUT} — silkscreen redone")


if __name__ == "__main__":
    resilk() if "--silk-only" in sys.argv else main()
