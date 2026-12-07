#!/usr/bin/env python3
"""
Place the garden board (chytra-budka-garden.kicad_pcb) from the parts/nets in
generate_sch.py. Adapted from ../rev4/generate_pcb.py (same packer, rules,
silkscreen helpers); the rev4-only blocks (charger pre-routes, radio socket,
IR ring) are gone.

A strip. Front: the XIAO at the left end (USB-C on the short edge, the Sense
camera looks out the front). Back: every SMD part (JLC economic PCBA is
single-sided) and every connector: Grove ports along the top edge, terminals
along the bottom edge, the inside sensors at the right end.

Run with the system python (pcbnew module):  python3 generate_pcb.py
"""

import json
import math
import os
import re
import sys

import pcbnew
from generate_sch import BLOCKS, PROJECT, VARIANT

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, f"{PROJECT}.kicad_pcb")
FP_DIR = "/usr/share/kicad/footprints"
LIBS = {
    "rev4": os.path.join(HERE, "..", "rev4", "rev4.pretty"),
    "garden": os.path.join(HERE, "garden.pretty"),
}

# Both variants share ONE layout; only the XIAO differs (THT: Sense on headers on the
# front; SMD: plain S3 soldered flat on the back by JLC). Everything else sits where
# the flat module leaves room: OLED socket in the strip above it, AUX header below it,
# the 5V diode beside it — and the back under the module stays empty in both.
# 100 mm wide: past 100 × 100 JLC adds a ~€22 engineering fee (quote 2026-10-30:
# 106 mm cost €24.41 for 5 PCBs instead of €7.13); the height is free.
BOARD_W, BOARD_H = 100.0, 38.0
HOLE_INSET = 3.9  # M3 holes, centres this far in from both edges
SX = 0.0  # x shift of everything right of the XIAO (kept for experiments)
BUCK_DX = 2.5  # room for the 5V diode beside the module
# A strip: signal flows left → right. XIAO at the left end, Grove ports along the top
# edge, terminals along the bottom, the inside sensors at the far right end, away from
# the buck by the VIN terminal.
# The XIAO's PCB end is flush with the left board edge (it ends 10.52 mm from the
# pin-field centre), so only its USB-C (1.5 mm) and, on the Sense, the microSD card
# above it stick out through the box wall. End castellations / header pads stay
# ≥ 1.9 mm in.
XIAO_XY = (10.55, BOARD_H / 2)
# Back side (SMD): 180° + the flip's X mirror keeps the USB-C on the left edge (pin 1
# moves to the top row, 5V to the bottom-left — the THT module has them the other way).
XIAO_ROT, XIAO_SIDE = (0, "F") if VARIANT == "tht" else (180, "B")

# Anchors by schematic tag → (x, y, rotation°, side), mm seen from the FRONT.
PLACE = {
    "U_XIAO": (*XIAO_XY, XIAO_ROT, XIAO_SIDE),
    # strips above / below the module and the gap right of it
    # OLED: the 27 × 27 mm module (pins VCC GND SCL SDA on one edge) lies flat over
    # the board from this socket — 270° puts VCC at +X, which turns its body inward
    # (+Y) instead of out over the top edge; pins centred at x ≈ 15 keep it off the
    # left edge too.
    "J_OLED": (11.2, 4.2, 270, "B"),
    "J_AUX": (20.5, BOARD_H - 4.2, 90, "B"),
    "D_XIAO5V": (23.0, BOARD_H / 2, 90, "B"),
    # far right end: the inside sensors, as far from the buck as it gets
    "U_SHT": (90.6 + SX, 9.6, 0, "B"),
    "U_BME": (89.0 + SX, 25.5, 0, "B"),
    # button on the bottom edge right of the terminals
    "SW_BTN": (70.0 + SX, BOARD_H - 3.4, 0, "B"),
    # buck under the Grove I2C port (it has no 3V3|5V header), next to the VIN terminal
    "U_BUCK": (27.0 + SX + BUCK_DX, 17.5 + BUCK_DX * 1.08, 0, "B"),
    # 180°: the SW pad faces U1 (review 2026-10-30: at 0° SW took an 8 mm detour on In2)
    "L_BUCK": (32.6 + SX, 16.0 - BUCK_DX * 0.4, 180, "B"),
    # 100 nF input cap straight across U1 pins 3 (VIN) and 1 (GND): smallest HF loop
    "C_VIN_HF": (33.0 + SX, 17.5 + BUCK_DX * 1.08, 90, "B"),
    # pump stages right above their terminals (edge stack: J_PUMP1..3 centres at
    # x ≈ 34.7 / 42.9 / 51.2): flyback diode on the row next to the terminal, FET above
    # it — short drain loop, the pump current doesn't cross the board (review 2026-10-30)
    **{f"D_PUMP{i}": (x + SX, 27.0, 0, "B") for i, x in ((1, 34.7), (2, 42.9), (3, 51.2))},
    # (Q_PUMP1 a bit right of its terminal: the buck's input cap sits left of it)
    **{f"Q_PUMP{i}": (x + SX, 23.4, 0, "B") for i, x in ((1, 36.4), (2, 42.9), (3, 51.2))},
    # "pump on" LEDs beside each flyback diode, inside their own terminal's width
    **{f"D_PUMP{i}_LED": (x + SX, 27.0, 90, "B") for i, x in ((1, 30.9), (2, 39.1), (3, 47.4))},
    # …and its 1k right above it (packed, they ended up 12+ mm away on a full board)
    **{f"R_PUMP{i}_LED": (x + SX, 24.4, 90, "B") for i, x in ((1, 30.9), (2, 39.1), (3, 47.4))},
    # pump supply jumper right above the VIN terminal it takes 12 V from
    "J_VPUMP": (28.3 + SX, 26.9, 90, "B"),  # origin = pin 1; body runs to -X
    # external-power LED (lit from the buck's +5V, dark on USB alone) by the VIN terminal
    "D_PWRLED": (25.3 + SX, 23.6, 0, "B"),
    "R_PWRLED": (26.0 + SX, 22.0, 0, "B"),
    "H0": (HOLE_INSET, HOLE_INSET, 0, "F"),
    "H1": (BOARD_W - HOLE_INSET, HOLE_INSET, 0, "F"),
    "H2": (HOLE_INSET, BOARD_H - HOLE_INSET, 0, "F"),
    "H3": (BOARD_W - HOLE_INSET, BOARD_H - HOLE_INSET, 0, "F"),
}
# Edge stacks: placed one after another along an edge, courtyard flush to it (EDGE in).
# (tags, edge, start, rot) — start = top y for side edges, left x for top/bottom.
EDGE_STACKS = [
    (["J_GROVE_I2C", "J_GROVE_A", "J_GROVE_B", "J_GROVE_C", "J_GROVE_D"], "top", 22.4 + SX, 180),
    (["J_VIN", "J_PUMP1", "J_PUMP2", "J_PUMP3", "J_LEVEL"], "bottom", 22.4 + SX, 0),
]
# Each analog port's 3V3|5V header right below its Grove, rot 90 = the three jumper
# positions run along X.
SEL_NEXT = {"A": "below", "B": "below", "C": "below", "D": "below"}


# Every other part is packed as close as possible to its home (tag or x,y).
HOME = {  # block → tag or (x, y)
    "power": "U_BUCK",
    "mcu": "SW_BTN",
    "i2c": (88.0 + SX, 17.0),
    "gpio": "U_GPIO",
    "groveA": "J_SEL_A",
    "groveB": "J_SEL_B",
    "groveC": "J_SEL_C",
    "groveD": "J_SEL_D",
    "pumps": "J_PUMP2",
    "level": "J_LEVEL",
    "flags": (BOARD_W / 2, BOARD_H / 2),
}
HOME_TAG = {  # tag → tag or (x, y)
    "U_GPIO": (52.0 + SX, 21.0),
    "C_SHT": "U_SHT",
    "C_BME": "U_BME",
    "JP_BARO_SDA": "U_BME",
    "JP_BARO_SCL": "JP_BARO_SDA",
    "U_ESD_BUS": "J_GROVE_I2C",
    "U_ESD_GROVE": (60.0 + SX, 21.0),
    "C_VPUMP": "J_VPUMP",
    "D_VIN": "J_VIN",
    # gate parts by their pump FET (anchored above its terminal)
    **{f"R_PUMP{i}_{k}": f"Q_PUMP{i}" for i in (1, 2, 3) for k in ("G", "PD")},
}
NET_HOME = {  # parts on these nets (untagged) gather around a tagged part
    "BUTTON": "SW_BTN",
}


# Silkscreen. (text, x, y, side, size) — x/y seen from the front.
SILK = [
    (
        f"Chytrá Budka garden g1{'-smd' if VARIANT == 'smd' else ''}  2026-10",
        79.5 + SX,
        35.6,
        "F",
        1.0,
    ),
    # under the VIN terminal's pins, by the edge the wires come in from
    ("VIN 7-15V", 26.45 + SX, 35.6, "F", 1.0),
]
# Jumper and LED labels: right next to the part on the back (where the jumper is cut
# or bridged), first fit wins: (side, size, angle). The jumper's own reference text
# is hidden — the label carries its number. Optional ones are dropped if nothing fits.
# Each tag: texts from clearest to shortest; the first that fits by the part wins.
NEAR_LABELS = {  # placed in this order: the smallest spot first
    "JP_TCA_INT": ["JP4 INT-D9"],  # open; bridge for the expander's ~INT on D9 (AUX)
    # cut both to take the pressure sensor off I2C
    "JP_BARO_SDA": ["JP2 JP3 PRESSURE", "JP2/3 PRESSURE", "JP2/3 PRESS"],
    "JP_PULLUP": ["JP1 I2C PULL-UP", "JP1 PULL-UP", "JP1 PULLUP"],
}
# (side, angle, reach mm) — 1 mm text only: smaller trips the 1 mm text-height rule
NEAR_TRIES = [
    ("B", 0, 2.5),
    ("B", 270, 2.5),
    ("B", 0, 4.5),
    ("B", 270, 4.5),
    ("B", 0, 6.5),
    ("B", 270, 6.5),
]
NEAR_OPTIONAL = set()  # (EXT PWR has no room by its LED in both variants: PLAN.md)
# Labels next to tagged parts: tag → (text, dx, dy[, side]) relative to the part.
# The back is packed, so connector names go on the front, which is empty apart
# from the XIAO: THT pins show on both sides and the Grove ports sit at the edge.
LABELS = {
    "J_OLED": ("OLED", 0.0, -2.6),
    # one text over the three pins (seen from the front: 5V · PUMP · VIN, origin = pin 1
    # = VIN) — per-pin labels are wider than the pitch and pushed each other around
    "J_VPUMP": ("5V PUMP VIN", -1.9, -2.3, "F"),
    "J_AUX": ("AUX (no SD card)" if VARIANT == "tht" else "AUX", -5.08, 2.7, "F"),
}
for _g in "ABCD":
    LABELS[f"J_GROVE_{_g}"] = (f"GROVE {_g}", 0.0, 0.0, "F")
LABELS["J_GROVE_I2C"] = ("GROVE I2C", 0.0, 0.0, "F")
# Upright text rule (the usual convention, "readable from the bottom or right edge"):
# vertical text reads bottom → top as seen from its own side — 270° on the
# (mirrored) back, 90° on the front.
PIN_LABELS = {
    "J_OLED": ("B", (0.0, 2.9), 270, {"1": "SDA", "2": "SCL", "3": "GND", "4": "VCC"}),
    # front, one upright label per pin above the row (the back is the parts side)
    "J_AUX": ("F", (0.0, -3.0), 90, {"1": "3V3", "2": "D8", "3": "D9", "4": "D10", "5": "GND"}),
}
for _g in "ABCD":
    # above the header, in the free strip under the Grove name — same spot on every port
    PIN_LABELS[f"J_SEL_{_g}"] = ("F", (0.0, -5.0), 0, {"1": "3V3", "5": "5V"})
OPTIONAL_LABELS = set()
PIN_MARKS = {}
# Terminal names on the front, above each pin (the wires enter from the bottom edge).
FRONT_MARKS = {
    "J_VIN": ({"1": "+", "2": "-"}, 0.0, -2.6),
    "J_PUMP1": ({"1": "P1+", "2": "-"}, 0.0, -2.6),
    "J_PUMP2": ({"1": "P2+", "2": "-"}, 0.0, -2.6),
    "J_PUMP3": ({"1": "P3+", "2": "-"}, 0.0, -2.6),
    "J_LEVEL": ({"1": "LVL", "2": "LVL"}, 0.0, -2.6),
}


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


HOLE_KEEP = 3.3  # radius around the M3 holes kept clear of parts/tracks/vias (head, nut)
# Side-entry connectors: keep the strip between the mouth and the board edge free
# (rev4 review round 2: a diode sat in front of the reed plug). tag → direction.
MOUTH = {}
for _t in ("J_GROVE_I2C", "J_GROVE_A", "J_GROVE_B", "J_GROVE_C", "J_GROVE_D"):
    MOUTH[_t] = "-y"
for _t in ("J_VIN", "J_PUMP1", "J_PUMP2", "J_PUMP3", "J_LEVEL"):
    MOUTH[_t] = "+y"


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
    """rev4 review round 2: every decoupling cap's GND pad gets its own via(s) into
    the In1 plane — two for the buck/pump caps, one elsewhere.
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
        want = 2 if block in ("power", "pumps") else 1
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


def xiao_keepout(board, fps, tags):
    """smd variant: no vias under the flat-soldered XIAO. Its underside carries bare
    test pads (VBAT, USB D+/D-, JTAG, EN, thermal) that would sit on an untented via.
    Tracks on B.Cu stay allowed: the solder mask covers them."""
    fp = fps[tags["U_XIAO"]][0]
    b = fp.GetCourtyard(pcbnew.B_CrtYd).BBox()
    x0, y0, x1, y1 = (
        pcbnew.ToMM(v) for v in (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
    )
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    ls = pcbnew.LSET()
    for layer in (pcbnew.F_Cu, pcbnew.In1_Cu, pcbnew.In2_Cu, pcbnew.B_Cu):
        ls.AddLayer(layer)
    z.SetLayerSet(ls)
    z.SetDoNotAllowTracks(False)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    for fn in ("SetDoNotAllowZoneFills", "SetDoNotAllowCopperPour"):
        if hasattr(z, fn):
            getattr(z, fn)(False)
    poly = z.Outline()
    poly.NewOutline()
    # inside the castellation rows (pads reach 6.7 mm in from the module's centre line)
    m = 3.0
    for x, y in ((x0 + 0.5, y0 + m), (x1 - 0.5, y0 + m), (x1 - 0.5, y1 - m), (x0 + 0.5, y1 - m)):
        poly.Append(mm(x), mm(y))
    board.Add(z)


# The plain XIAO S3's underside pads in our footprint frame (from Seeed's OPL
# XIAO-ESP32-S3-SMD, pads 15–25: 8 test/JTAG pads, the two battery pads, a large
# pad), with 0.5 mm margin. Not soldered, but bare — so no copper pour under them:
# a mask pinhole would short VBAT or a GPIO to the GND pour (review 2026-10-31).
XIAO_UNDERSIDE = (-9.98, -2.59, 3.88, 6.22)  # x0, y0, x1, y1 mm, footprint-local


def local_to_board(fp, lx, ly):
    """Footprint-local mm → board mm, through the footprint's own pads (handles the
    rotation and the back-side mirror)."""
    import numpy as np

    pads = [(p.GetFPRelativePosition(), p.GetPosition()) for p in fp.Pads()]
    L = np.array([[pcbnew.ToMM(a.x), pcbnew.ToMM(a.y), 1.0] for a, _ in pads])
    B = np.array([[pcbnew.ToMM(b.x), pcbnew.ToMM(b.y)] for _, b in pads])
    T = np.linalg.lstsq(L, B, rcond=None)[0]
    return tuple(float(v) for v in np.array([lx, ly, 1.0]) @ T)


def xiao_underside_keepout(board, fp):
    """smd variant: no GND pour on B.Cu under the module's bare underside pads."""
    x0, y0, x1, y1 = XIAO_UNDERSIDE
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetLayer(pcbnew.B_Cu)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    for fn in ("SetDoNotAllowZoneFills", "SetDoNotAllowCopperPour"):
        if hasattr(z, fn):
            getattr(z, fn)(True)
    poly = z.Outline()
    poly.NewOutline()
    for lx, ly in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        x, y = local_to_board(fp, lx, ly)
        poly.Append(mm(x), mm(y))
    board.Add(z)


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


EDGE = 0.4  # copper/courtyard keep-in from the board edge
GAP = 0.15  # extra air between courtyards
GAP_POWER = 0.6  # charger/boost parts: leave escape lanes for vias around the QFNs


def mm(v):
    return pcbnew.FromMM(v)


# side → (size mm, preferred centre). Front only: the back is full of connectors.
# On the free side of the XIAO: tht → the back between its header rows (the module sits
# on the front), smd → the front where the module would be (it is soldered to the back).
LOGOS = {("B" if VARIANT == "tht" else "F"): (14.0, XIAO_XY)}
# The OLED boot logo's artwork (house + bird + "CHYTRÁ BUDKA"), made by
# ../logo_footprint.py from images/chytra-budka-house-mono.svg; 14 mm wide is the
# smallest with every line ≥ 0.15 mm, and fits between the tht XIAO's header rows.
LOGO_FP = "garden:Logo_ChytraBudka_House_{size:g}mm"
LOGO_BOX = []  # (side, box) once placed; SilkMap skips polygons, so texts get told


# Footprints whose KiCad 3D model isn't shipped (nor in kicad-packages3D):
# a plain body-sized box, so the renders don't show the part as bare pads.
# name → (x0, y0, x1, y1, height, rgb), footprint frame, mm (body from the Fab layer)
PLACEHOLDER_3D = {
    "Grove_HY2.0-4P-WT_SMD_RA": (-5.0, -2.8, 5.0, 5.1, 5.2, (0.93, 0.93, 0.88)),
    "SW_Push_1P1T_XKB_TS-1187A": (-2.55, -2.55, 2.55, 2.55, 1.5, (0.2, 0.2, 0.2)),
    "Sensirion_DFN-4_1.5x1.5mm_P0.8mm_SHT4x_NoCentralPad": (
        -0.75,
        -0.75,
        0.75,
        0.75,
        0.5,
        (0.15, 0.15, 0.15),
    ),
}
PLACEHOLDER_DIR = "garden.3dshapes"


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
    path = LIBS.get(lib) or os.path.join(FP_DIR, f"{lib}.pretty")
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


CORNER_R = 2.0  # rounded corners (free at JLC)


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
# Net classes: (track, clearance, via Ø, via drill) mm.
NETCLASSES = {
    "Default": (0.2, 0.13, 0.45, 0.25),
    "Power": (1.0, 0.15, 0.6, 0.3),  # VIN / pumps: ~0.75 A even on a 0.5 oz inner layer
    "Power5V": (0.4, 0.15, 0.6, 0.3),  # SOT-23-6 buck pads at 0.95 mm pitch
}
NET_TO_CLASS = {
    "Power": ["VIN", "VIN_RAW", "VPUMP", "PUMP*_A", "PUMP*_K"],
    "Power5V": ["+5V", "XIAO_5V", "BUCK_SW"],
}


def tidy_silk(board):
    """Silkscreen only where a human looks while bringing the board up:
    connectors, ICs, LEDs, jumpers, the buzzer. Passive refs stay on Fab."""
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        # connectors and jumpers carry a name label instead (OLED, AUX, GROVE A, …)
        keep = ref.startswith(("U", "BZ", "Q")) or (
            ref.startswith("D") and "LED" in str(fp.GetFPID().GetLibItemName()).upper()
        )
        fp.Reference().SetVisible(keep)
        fp.Value().SetVisible(False)


class SilkMap:
    """Boxes a silkscreen text must stay off: pads (clipped by the mask anyway),
    footprint silk lines, texts already placed, the board edge."""

    def __init__(self, board):
        self.boxes = {"F": [], "B": []}
        for fp in board.GetFootprints():
            if fp.GetReference().startswith(("J", "BZ", "SW")):  # tall bodies hide silk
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
    t.SetTextThickness(mm(0.15 if size >= 1.0 else 0.13))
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
                for b, what in obstacles[side]
                if what != "XIAO module"  # reserved for parts, silk may go there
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
        fp = fps[tags[tag.removesuffix("_B") if tag in OPTIONAL_LABELS else tag]][0]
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
    for tag, (marks, dx, dy) in FRONT_MARKS.items():
        for q in fps[tags[tag]][0].Pads():
            if q.GetNumber() in marks:
                x, y = _xy(q.GetPosition())
                _text(board, silk, marks[q.GetNumber()], x + dx, y + dy, "F")
    for tag, (s, dx, dy, *side) in LABELS.items():
        s = re.sub(r"^JP\d+", fps[tags[tag]][0].GetReference(), s)  # number = the real ref
        x, y = _xy(fps[tags[tag]][0].GetPosition())
        _text(board, silk, s, x + dx, y + dy, side[0] if side else "B")
    for tag, texts in NEAR_LABELS.items():
        fp = fps[tags[tag]][0]
        x, y = _xy(fp.GetPosition())
        if not any(_near_text(board, silk, s, x, y, *t) for s in texts for t in NEAR_TRIES):
            s = texts[0]
            if tag in NEAR_OPTIONAL:
                print(f"  silk: no room for '{s}' by {fp.GetReference()} (documented instead)")
            else:
                _text(board, silk, s, x, y, "F")  # last resort: over it, on the front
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

    def anchor(ref, x, y, rot, side):
        fp = fps[ref][0]
        put(fp, x, y, rot, side)
        if not fits(fp, side, gap=0):
            who = sorted({tag_of.get(r, r) for r in last_clash if r != ref})
            print(f"! anchor {tag_of.get(ref, ref)} at ({x:.1f}, {y:.1f}) clashes with {who}")
        commit(fp, side)
        place[ref] = (x, y, rot, side)

    for ref, (x, y, rot, side) in list(place.items()):
        anchor(ref, x, y, rot, side)
    # Edge stacks: courtyard flush to the edge, one after another.
    for stack, edge, start, rot in EDGE_STACKS:
        pos = start
        for tag in stack:
            fp = fps[tags[tag]][0]
            put(fp, 0, 0, rot, "B")
            b = fp.GetCourtyard(pcbnew.B_CrtYd).BBox()
            x0, y0, x1, y1 = (
                pcbnew.ToMM(v) for v in (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())
            )
            if edge == "right":
                x, y = BOARD_W - EDGE - x1, pos - y0
                pos += y1 - y0 + GAP
            elif edge == "left":
                x, y = EDGE - x0, pos - y0
                pos += y1 - y0 + GAP
            elif edge == "top":
                x, y = pos - x0, EDGE - y0
                pos += x1 - x0 + GAP
            else:
                x, y = pos - x0, BOARD_H - EDGE - y1
                pos += x1 - x0 + GAP
            anchor(tags[tag], x, y, rot, "B")

    def crt(fp):
        b = fp.GetCourtyard(pcbnew.B_CrtYd).BBox()
        return [pcbnew.ToMM(v) for v in (b.GetLeft(), b.GetTop(), b.GetRight(), b.GetBottom())]

    for g, where in SEL_NEXT.items():
        gx0, gy0, gx1, gy1 = crt(fps[tags[f"J_GROVE_{g}"]][0])
        hdr = fps[tags[f"J_SEL_{g}"]][0]
        put(hdr, 0, 0, 90, "B")
        hx0, hy0, hx1, hy1 = crt(hdr)
        if where == "right":
            x, y = gx1 + GAP - hx0, (gy0 + gy1) / 2 - (hy0 + hy1) / 2
        elif where == "below":
            x, y = (gx0 + gx1) / 2 - (hx0 + hx1) / 2, gy1 + GAP - hy0
        else:
            x, y = (gx0 + gx1) / 2 - (hx0 + hx1) / 2, gy0 - GAP - hy1
        anchor(tags[f"J_SEL_{g}"], x, y, 90, "B")

    # The back under the XIAO stays empty in both variants (the SMD module sits there),
    # so the two layouts differ only in the XIAO itself.
    # = the SMD land pattern's courtyard (XIAO_ESP32S3_SMD), so both variants pack
    # around exactly the same hole
    xb = (
        mm(XIAO_XY[0] - 12.05),
        mm(XIAO_XY[1] - 9.75),
        mm(XIAO_XY[0] + 10.5),
        mm(XIAO_XY[1] + 9.75),
    )
    obstacles["B"].append((xb, "XIAO module"))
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
        box = {
            "-y": (x0, 0, x1, y0),
            "+y": (x0, y1, x1, mm(BOARD_H)),
            "-x": (0, y0, x0, y1),
            "+x": (x1, y0, mm(BOARD_W), y1),
        }[d]
        obstacles["B"].append((box, f"{tag} mouth"))

    # Escape stubs (SHT40 keep-out) before packing, so packed parts avoid them.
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
        # Buck first (datasheet 9.4: input cap, inductor, boot cap tight), then
        # decoupling caps, then everything else.
        tag = tag_of.get(ref, "")
        rank = (
            0
            if v.startswith("100nF") or tag in ("C_VIN0", "C_BOOT", "L_BUCK", "C_5V0")
            else 1
            if ref.startswith(("C", "L"))
            else 2
        )
        return (depth(ref), 0 if block == "power" else 1, rank)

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
                    if fits(fp, "B", GAP_POWER if block == "power" else GAP):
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
    cap_gnd_vias(board, fps)
    hole_keepouts(board)
    lga_keepout(board, fps, tags)
    if VARIANT == "smd":
        xiao_keepout(board, fps, tags)
        xiao_underside_keepout(board, fps[tags["U_XIAO"]][0])
    design_rules(board)
    tidy_silk(board)
    silkscreen(board, fps, tags)
    outline(board)
    gnd_plane(board, net("GND"), pcbnew.In1_Cu)
    pcbnew.SaveBoard(OUT, board)
    write_project_rules()
    print(f"✓ {OUT} — {len(board.GetFootprints())} footprints, {len(nets)} nets")


def resilk():
    """Redo the silkscreen texts on the routed board in place (no re-placement, no
    re-route): drop the board-level texts, keep the logo, run tidy_silk + silkscreen."""
    board = pcbnew.LoadBoard(OUT)
    gone = [d for d in board.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT)]
    for d in gone:  # `gone` keeps them alive: a GC'd removed item segfaults KiCad's swig
        board.Remove(d)
    # the logo: whatever LOGO_FP is now, at the old one's place (silk only, no copper)
    for old in [fp for fp in board.GetFootprints() if fp.GetReference().startswith("LOGO")]:
        side = "B" if old.IsFlipped() else "F"
        pos = old.GetPosition()
        gone.append(old)
        board.Remove(old)
        fp = load_fp(LOGO_FP.format(size=LOGOS[side][0]))
        board.Add(fp)
        fp.SetPosition(pos)
        if side == "B":
            flip_to_back(fp)
        LOGO_BOX.append((side, SilkMap._box(fp.GetBoundingBox())))
    parts = [p for items in BLOCKS.values() for p in items if not p["ref"].startswith("#")]
    fps = {
        p["ref"]: (board.FindFootprintByReference(p["ref"]), b)
        for b, items in BLOCKS.items()
        for p in items
        if not p["ref"].startswith("#")
    }
    tags = {p["tag"]: p["ref"] for p in parts if p.get("tag")}
    tidy_silk(board)
    silkscreen(board, fps, tags)
    pcbnew.SaveBoard(OUT, board)
    print(f"✓ {OUT} — silkscreen redone")


if __name__ == "__main__":
    resilk() if "--silk-only" in sys.argv else main()
