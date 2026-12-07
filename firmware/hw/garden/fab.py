#!/usr/bin/env python3
"""
JLCPCB manufacturing outputs for the garden board → fab/:
  gerbers + drill (zip for the PCB order), bom.csv and cpl.csv for SMT
  assembly (JLC column names). kikit can't drive KiCad 10's API yet, so this
  uses kicad-cli for the CAM data and generate_sch's parts for the BOM.

THT parts (XIAO pins, terminals, headers, sockets) and solder jumpers are left out
of the assembly files — the economic service is single-sided SMT and those
are hand-soldered (or JLC's hand-soldering add-on).

Run:  python3 fab.py
"""

import csv
import os
import shutil
import subprocess
import tempfile

from generate_sch import BLOCKS, PROJECT, VARIANT

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, f"{PROJECT}.kicad_pcb")
FAB = os.path.join(HERE, "fab" if VARIANT == "tht" else "fab-smd")
# Per-part rotation correction (degrees) between KiCad and JLC's EasyEDA
# footprints, carried over from rev4 (checked in its JLC preview). Parts new on
# the garden board get theirs from the garden's own JLC placement preview.
ROT_CORRECTION = {
    "C783615": 270.0,  # TCA9534 TSSOP-16
    "C20467913": 90.0,  # XIAO ESP32-S3 (smd variant): EasyEDA has the pins along Y
    "C2836319": 270.0,  # SRV05-4 SOT-23-6 (rev4)
    "C7420376": 270.0,  # SRV05-4 preferred (low-cost): same EasyEDA zero — check in the preview
    "C191884": 270.0,  # TPS54202 SOT-23-6: EasyEDA pin rows along X (garden preview)
    "C20917": 180.0,  # AO3400A SOT-23
    "C15127": 180.0,  # AO3401A SOT-23 — same EasyEDA zero (seen in JLC's preview)
}
# JLC places its EasyEDA footprint's origin at our CPL point. Where that origin is not
# where ours is, shift it: LCSC → (dx, dy) mm in OUR footprint's local frame.
# XIAO: EasyEDA's origin sits 0.51 mm toward the USB end from the pin-field centre
# (pins 1/7 at y -7.11/+8.13 there); ours is the pin-field centre, USB at local -X.
ORIGIN_OFFSET = {"C20467913": (-0.51, 0.0)}
LAYERS = "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts"


def cli(*args):
    subprocess.run(["kicad-cli", *args], check=True, capture_output=True)


def origin_offsets():
    """ref → (dx, dy) board mm for the parts in ORIGIN_OFFSET: the local offset taken
    through the footprint's own pad geometry (rotation and the back-side mirror)."""
    import pcbnew

    board = pcbnew.LoadBoard(BOARD)
    lcsc = {p["ref"]: p["lcsc"] for items in BLOCKS.values() for p in items}
    out = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        if lcsc.get(ref) not in ORIGIN_OFFSET:
            continue
        dx, dy = ORIGIN_OFFSET[lcsc[ref]]
        import itertools

        import numpy as np

        # solve board = pos + A·local from three non-collinear pads (A: rotation, maybe
        # mirrored by the flip to the back)
        pads = [(q.GetFPRelativePosition(), q.GetPosition()) for q in fp.Pads()]
        for (l0, b0), (l1, b1), (l2, b2) in itertools.combinations(pads, 3):
            L = np.array([[l1.x - l0.x, l2.x - l0.x], [l1.y - l0.y, l2.y - l0.y]], float)
            if abs(np.linalg.det(L)) > 1e9:  # nm², well clear of collinear
                break
        B = np.array([[b1.x - b0.x, b2.x - b0.x], [b1.y - b0.y, b2.y - b0.y]], float)
        A = B @ np.linalg.inv(L)
        ox, oy = A @ np.array([dx, dy])
        out[ref] = (ox, oy)
    return out


def main():
    shutil.rmtree(FAB, ignore_errors=True)
    gerb = os.path.join(FAB, "gerber")
    os.makedirs(gerb)
    cli(
        "pcb",
        "export",
        "gerbers",
        "--layers",
        LAYERS,
        "--subtract-soldermask",
        "--no-protel-ext",
        "-o",
        gerb + "/",
        BOARD,
    )
    cli(
        "pcb",
        "export",
        "drill",
        "--format",
        "excellon",
        "--drill-origin",
        "absolute",
        "--excellon-units",
        "mm",
        "--excellon-separate-th",
        "-o",
        gerb + "/",
        BOARD,
    )
    shutil.make_archive(os.path.join(FAB, f"{PROJECT}-gerbers"), "zip", gerb)

    parts = [p for items in BLOCKS.values() for p in items if not p["ref"].startswith("#")]
    smt = {p["ref"]: p for p in parts if p["lcsc"]}

    # BOM: one line per LCSC part
    groups = {}
    for p in smt.values():
        groups.setdefault(p["lcsc"], []).append(p)
    with open(os.path.join(FAB, "bom.csv"), "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
        for lcsc, ps in sorted(groups.items(), key=lambda kv: kv[1][0]["ref"]):
            refs = sorted(
                (p["ref"] for p in ps),
                key=lambda r: (r.rstrip("0123456789"), int(r[len(r.rstrip("0123456789")) :] or 0)),
            )
            w.writerow([ps[0]["value"], ",".join(refs), ps[0]["fp"].split(":")[-1], lcsc])

    shift = origin_offsets()
    # CPL from KiCad's position file, filtered to the assembled parts
    with tempfile.TemporaryDirectory() as tmp:
        pos = os.path.join(tmp, "pos.csv")
        cli(
            "pcb",
            "export",
            "pos",
            "--side",
            "both",
            "--format",
            "csv",
            "--units",
            "mm",
            "--exclude-dnp",
            "-o",
            pos,
            BOARD,
        )
        with open(pos) as f, open(os.path.join(FAB, "cpl.csv"), "w", newline="") as out:
            w = csv.writer(out, lineterminator="\n")
            w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
            for row in csv.DictReader(f):
                if row["Ref"] in smt:
                    side = "Bottom" if row["Side"].lower().startswith("b") else "Top"
                    rot = float(row["Rot"])
                    if side == "Bottom":
                        # KiCad reports bottom parts mirrored; JLC wants them as seen
                        # from below — kikit/KiBot convert with 180 - θ. JLC has
                        # changed this before: always check their placement preview.
                        rot = 180.0 - rot
                    # JLC places against its EasyEDA footprint, whose zero differs
                    # from KiCad's for some packages (pad-by-pad comparison, review
                    # round 2). Same convention as kikit / Bouni's tools: add on top.
                    rot = (rot + ROT_CORRECTION.get(smt[row["Ref"]]["lcsc"], 0.0)) % 360.0
                    # the pos file's Y axis points up (board Y down): flip the shift's Y
                    sx, sy = shift.get(row["Ref"], (0.0, 0.0))
                    w.writerow(
                        [
                            row["Ref"],
                            f"{float(row['PosX']) + sx:.3f}mm",
                            f"{float(row['PosY']) - sy:.3f}mm",
                            side,
                            f"{rot:.1f}",
                        ]
                    )

    hand = sorted(p["ref"] for p in parts if not p["lcsc"])
    print(f"✓ {FAB}: gerbers zip, bom.csv ({len(groups)} lines, {len(smt)} parts), cpl.csv")
    print(f"  hand-soldered / not assembled: {', '.join(hand)}")


if __name__ == "__main__":
    main()
