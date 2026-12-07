#!/usr/bin/env python3
"""
Run the generate_pcb.py + route.py pipeline N times in parallel and keep the
best board. Freerouting's result depends on KiCad's (random) DSN export order,
so a handful of independent runs reliably beats one long run.

Score = DRC errors × 10 + unconnected items (lower is better).

Run:  python3 best_of.py [N]      (default 8; each run ~2 min, one core;
      at most BEST_OF_PARALLEL=4 at a time — each is a Freerouting JVM)
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = "chytra-budka-rev4"
MAX_PARALLEL = int(os.environ.get("BEST_OF_PARALLEL", "4"))
FILES = ["generate_sch.py", "generate_pcb.py", "route.py", "fp-lib-table"]


def score(workdir):
    rpt = os.path.join(workdir, "drc.json")
    subprocess.run(
        [
            "kicad-cli",
            "pcb",
            "drc",
            "--format",
            "json",
            "--severity-error",
            "-o",
            rpt,
            os.path.join(workdir, f"{BOARD}.kicad_pcb"),
        ],
        capture_output=True,
        check=False,
    )
    with open(rpt) as f:
        d = json.load(f)
    errors, unconnected = len(d.get("violations", [])), len(d.get("unconnected_items", []))
    return errors * 10 + unconnected, errors, unconnected


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 8
    runs = []
    for i in range(n):
        # Each run is a Freerouting JVM: 24 at once starved the desktop into OOM
        # (2026-10-30). Keep at most MAX_PARALLEL alive, at low priority.
        while sum(p.poll() is None for _, p, _ in runs) >= MAX_PARALLEL:
            time.sleep(2)
        work = tempfile.mkdtemp(prefix=f"rev4-best{i}-")
        for name in FILES:
            shutil.copy(os.path.join(HERE, name), work)
        shutil.copytree(os.path.join(HERE, "rev4.pretty"), os.path.join(work, "rev4.pretty"))
        log = open(os.path.join(work, "run.log"), "w")
        proc = subprocess.Popen(
            "nice -n 15 python3 generate_pcb.py && nice -n 15 python3 route.py",
            shell=True,
            cwd=work,
            stdout=log,
            stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL,
        )
        runs.append((work, proc, log))
    print(f"{n} runs done launching", flush=True)
    results = []
    for work, proc, log in runs:
        proc.wait()
        log.close()
        if proc.returncode != 0:
            print(f"  {work}: failed (see run.log)", flush=True)
            continue
        s = score(work)
        results.append((s, work))
        print(f"  {work}: score {s[0]} ({s[1]} DRC errors, {s[2]} unconnected)", flush=True)
    if not results:
        sys.exit("all runs failed")
    (_, errors, unconnected), work = min(results)
    for ext in (".kicad_pcb", ".kicad_pro"):
        shutil.copy(os.path.join(work, BOARD + ext), os.path.join(HERE, BOARD + ext))
    print(f"✓ best: {errors} DRC errors, {unconnected} unconnected ← {work}")


if __name__ == "__main__":
    main()
