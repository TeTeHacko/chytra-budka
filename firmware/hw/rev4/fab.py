#!/usr/bin/env python3
"""
JLCPCB manufacturing outputs for the rev4 board → fab/:
  gerbers + drill (zip for the PCB order), bom.csv and cpl.csv for SMT
  assembly (JLC column names). kikit can't drive KiCad 10's API yet, so this
  uses kicad-cli for the CAM data and generate_sch's parts for the BOM.

THT parts (XIAO pins, IR LEDs, PIR, sockets) and solder jumpers are left out
of the assembly files — the economic service is single-sided SMT and those
are hand-soldered (or JLC's hand-soldering add-on).

Run:  python3 fab.py
"""

import csv
import os
import shutil
import subprocess
import tempfile

from generate_sch import BLOCKS

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.join(HERE, "chytra-budka-rev4.kicad_pcb")
FAB = os.path.join(HERE, "fab")
# Per-part rotation correction (degrees) between KiCad and JLC's EasyEDA
# footprints. U2 and BZ1 are symmetric packages: wrong there LOOKS right in
# JLC's preview (SOT-563 at 180° puts SW/VOUT on SYS and GND on FB, so no
# boost; the buzzer goes silent). Not a short you could measure unpowered (#57).
ROT_CORRECTION = {
    "C919459": 180.0,  # TPS61023 SOT-563 — pin 1 bottom-right in EasyEDA
    "C94599": 270.0,  # MLT-8530 buzzer
    "C407851": 270.0,  # SC16IS740 TSSOP-16
    "C783615": 270.0,  # TCA9534 TSSOP-16
    "C2836319": 270.0,  # SRV05-4 SOT-23-6
    "C20917": 180.0,  # AO3400A SOT-23
    "C15127": 180.0,  # AO3401A SOT-23 — same EasyEDA zero (seen in JLC's preview)
}
LAYERS = "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts"


def cli(*args):
    subprocess.run(["kicad-cli", *args], check=True, capture_output=True)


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
    shutil.make_archive(os.path.join(FAB, "chytra-budka-rev4-gerbers"), "zip", gerb)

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
                    w.writerow(
                        [
                            row["Ref"],
                            f"{float(row['PosX']):.3f}mm",
                            f"{float(row['PosY']):.3f}mm",
                            side,
                            f"{rot:.1f}",
                        ]
                    )

    hand = sorted(p["ref"] for p in parts if not p["lcsc"])
    print(f"✓ {FAB}: gerbers zip, bom.csv ({len(groups)} lines, {len(smt)} parts), cpl.csv")
    print(f"  hand-soldered / not assembled: {', '.join(hand)}")


if __name__ == "__main__":
    main()
