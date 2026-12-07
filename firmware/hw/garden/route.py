#!/usr/bin/env python3
"""
Route the placed garden board: Specctra DSN → Freerouting (headless) → SES back,
then GND pours on F/B, GND stitching vias, zone fill. Output overwrites
chytra-budka-garden.kicad_pcb (re-run generate_pcb.py first for a clean start).

Needs Freerouting on PATH (Arch: freerouting-bin from the AUR).

Run:  python3 generate_pcb.py && python3 route.py [existing.ses]
"""

import json
import os
import signal
import subprocess
import sys
import tempfile
import time

import pcbnew
from generate_pcb import BOARD_H, BOARD_W, OUT, mm

PASSES = 30
STITCH_PITCH = 2.0  # mm grid for GND stitching vias
VIA = (0.6, 0.3)  # Ø, drill


def gnd_zone(board, layer):
    zone = pcbnew.ZONE(board)
    zone.SetLayer(layer)
    zone.SetNet(board.FindNet("GND"))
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
    zone.SetAssignedPriority(0)
    # Solid joints for SMD (reflow), thermal spokes only where someone hand-solders.
    zone.SetPadConnection(pcbnew.ZONE_CONNECTION_THT_THERMAL)
    zone.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    board.Add(zone)


def drc_violations(path):
    with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as f:
        rpt = f.name
    subprocess.run(
        ["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error", "-o", rpt, path],
        check=False,
        capture_output=True,
    )
    with open(rpt) as f:
        data = json.load(f)
    os.unlink(rpt)
    return data


def drc_violations_all(path):
    """Like drc_violations, warnings included (dangling vias are warnings)."""
    with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as f:
        rpt = f.name
    subprocess.run(
        ["kicad-cli", "pcb", "drc", "--format", "json", "--severity-all", "-o", rpt, path],
        check=False,
        capture_output=True,
    )
    with open(rpt) as f:
        data = json.load(f)
    os.unlink(rpt)
    return data


def stitch(board):
    """Drop a GND via on every grid point, then keep only those DRC accepts."""
    gnd = board.FindNet("GND")
    added = []
    y = 1.5
    row = 0
    while y < BOARD_H - 1.0:
        x = 1.5 + (STITCH_PITCH if row % 2 else 0.0)  # checkerboard: ~2.8 mm diagonal
        while x < BOARD_W - 1.0:
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
            v.SetWidth(mm(VIA[0]))
            v.SetDrill(mm(VIA[1]))
            v.SetNet(gnd)
            board.Add(v)
            added.append(v)
            x += 2 * STITCH_PITCH
        y += STITCH_PITCH
        row += 1
    return added


def log(msg, t0=time.monotonic()):
    print(f"[{time.monotonic() - t0:6.1f}s] {msg}", flush=True)


def freeroute(dsn, ses, logfile, tries=3, start_timeout=90, run_timeout=240):
    """Run Freerouting with a watchdog. It sometimes stalls right after
    'Job … started' (races its own update check) and then sits idle forever;
    a healthy run logs pass #1 within seconds and finishes in ~30 s."""
    for attempt in range(1, tries + 1):
        with open(logfile, "w") as flog:
            proc = subprocess.Popen(
                ["freerouting", "--gui.enabled=false", "-de", dsn, "-do", ses, "-mp", str(PASSES)],
                stdin=subprocess.DEVNULL,
                stdout=flog,
                stderr=subprocess.STDOUT,
                start_new_session=True,  # own process group: the wrapper + its JVM
            )
            t0 = time.monotonic()
            while proc.poll() is None:
                time.sleep(1)
                elapsed = time.monotonic() - t0
                with open(logfile) as f:
                    started = "pass #1" in f.read()
                if (not started and elapsed > start_timeout) or elapsed > run_timeout:
                    # /usr/bin/freerouting is a shell wrapper; killing only it
                    # would orphan the JVM, so take down the whole group.
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait()
                    break
            if proc.returncode == 0 and os.path.exists(ses):
                return
        log(f"  Freerouting stalled/failed (attempt {attempt}), retrying")
    raise RuntimeError(f"Freerouting failed {tries}x, see {logfile}")


def main():
    board = pcbnew.LoadBoard(OUT)
    if len(sys.argv) > 1:  # reuse an existing Freerouting session file
        log("import SES")
        pcbnew.ImportSpecctraSES(board, sys.argv[1])
    else:
        # Two passes: the second run sees the first one's wiring and only has
        # the leftovers to solve, which it does far better than one long run.
        work = tempfile.mkdtemp(prefix="garden-route-")
        for rnd in (1, 2):
            dsn = os.path.join(work, f"board{rnd}.dsn")
            ses = os.path.join(work, f"board{rnd}.ses")
            pcbnew.ExportSpecctraDSN(board, dsn)
            log(f"Freerouting round {rnd} ({PASSES} passes) …")
            freeroute(dsn, ses, os.path.join(work, f"freerouting{rnd}.log"))
            pcbnew.ImportSpecctraSES(board, ses)
    # Freerouting 2.5 sometimes pairs a via drill with a too-small pad (0.05 mm
    # ring) — legal at JLC but marginal; enforce Ø ≥ drill + 0.2 mm.
    for tr in board.GetTracks():
        if isinstance(tr, pcbnew.PCB_VIA):
            need = max(tr.GetDrillValue() + mm(0.2), mm(0.45))
            if tr.GetWidth(pcbnew.F_Cu) < need:
                tr.SetWidth(need)
    gnd_zone(board, pcbnew.F_Cu)
    gnd_zone(board, pcbnew.B_Cu)

    # Stitching: add a via grid, save, ask DRC which ones collide, drop those.
    # Match by UUID — a via dropped onto a foreign track gets that track's net
    # on reload, so its description no longer says GND. Two rounds: removing a
    # via can change the fill and expose a neighbour.
    vias = stitch(board)
    # Geometric pre-filter: a via dropped on a foreign track/pad must go before
    # any DRC — on reload KiCad hands it that track's net, hiding the short.
    gnd = board.FindNet("GND").GetNetCode()
    keep = mm(VIA[0] / 2 + 0.2)
    foreign = [t for t in board.GetTracks() if t.GetNetCode() != gnd and t not in vias]
    foreign += [p for fp in board.GetFootprints() for p in fp.Pads() if p.GetNetCode() != gnd]
    for v in list(vias):
        if any(item.HitTest(v.GetPosition(), keep) for item in foreign):
            board.Remove(v)
            vias.remove(v)
    # …and keep their drills clear of every other hole (JLC: via-via ≥ 0.2 mm,
    # we keep 0.5 mm edge-to-edge so nothing breaks out next to a THT pad).
    holes = [
        (p.GetPosition(), p.GetDrillSizeX())
        for fp in board.GetFootprints()
        for p in fp.Pads()
        if p.HasHole()
    ]
    holes += [
        (t.GetPosition(), t.GetDrillValue())
        for t in board.GetTracks()
        if isinstance(t, pcbnew.PCB_VIA) and t not in vias
    ]
    for v in list(vias):
        vp, vd = v.GetPosition(), v.GetDrillValue()
        if any(
            ((vp.x - hp.x) ** 2 + (vp.y - hp.y) ** 2) ** 0.5 - (vd + hd) / 2 < mm(0.5)
            for hp, hd in holes
        ):
            board.Remove(v)
            vias.remove(v)
        else:
            holes.append((vp, vd))
    # …and never in or next to an SMD pad of ANY net, GND included: an open via in
    # a pad wicks the solder away during reflow (review 2026-10-30, 8 cases).
    smd = [p for fp in board.GetFootprints() for p in fp.Pads() if not p.HasHole()]
    near = mm(VIA[0] / 2 + 0.2)
    for v in list(vias):
        if any(p.HitTest(v.GetPosition(), near) for p in smd):
            board.Remove(v)
            vias.remove(v)
    log(f"stitch pre-filter: {len(vias)} vias left")
    for rnd in range(2):
        log(f"stitch round {rnd + 1}: fill + DRC")
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        pcbnew.SaveBoard(OUT, board)
        bad = {
            item["uuid"]
            for v in drc_violations(OUT).get("violations", [])
            for item in v.get("items", [])
        }
        for v in [v for v in vias if v.m_Uuid.AsString() in bad]:
            board.Remove(v)
            vias.remove(v)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    pcbnew.SaveBoard(OUT, board)
    # Freerouting leaves the odd via with copper on one layer only (an abandoned
    # layer change); DRC flags them as dangling — drop them.
    dangling = {
        item["uuid"]
        for v in drc_violations_all(OUT).get("violations", [])
        if v["type"] == "via_dangling"
        for item in v.get("items", [])
    }
    for t in [t for t in board.GetTracks() if isinstance(t, pcbnew.PCB_VIA)]:
        if t.m_Uuid.AsString() in dangling:
            board.Remove(t)
    if dangling:
        log(f"removed {len(dangling)} dangling vias")
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        pcbnew.SaveBoard(OUT, board)
    kept = len(vias)
    print(f"✓ routed + {kept} GND stitching vias → {OUT}")


if __name__ == "__main__":
    main()
