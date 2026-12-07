#!/usr/bin/env python3
"""
A potrace SVG (images/*-mono.svg) → a silkscreen-only KiCad footprint.

  python3 logo_footprint.py <svg> <footprint name> <width mm> <out .pretty dir>

Same converter rev4's generate_pcb.py uses for the bird mark, shared so every
board can carry any of the project's logos. Prints the size and the thinnest
feature, which must stay ≥ 0.15 mm for JLC's silkscreen.

images/chytra-budka-house-mono.svg (the OLED boot logo's artwork) was made from
images/logo_bw.jpg:
  magick logo_bw.jpg -colorspace gray -trim +repage -resize 400% -threshold 50% house.pbm
  potrace -s --turdsize 20 --alphamax 1.0 -o chytra-budka-house-mono.svg house.pbm
"""

import os
import re
import sys
from functools import reduce

import pcbnew
from shapely.geometry import Polygon

JLC_MIN_SILK = 0.15  # mm, line width


def svg_subpaths(d):
    """Potrace-style path data (M/L/C/Z, absolute or relative) → point lists."""
    toks = re.findall(r"[MmLlCcZz]|-?\d*\.?\d+(?:e-?\d+)?", d)
    out, cur, pos, start, cmd, i = [], [], (0.0, 0.0), (0.0, 0.0), "M", 0
    while i < len(toks):
        if toks[i].isalpha():
            cmd, i = toks[i], i + 1
            if cmd in "Zz":
                if cur:
                    out.append(cur)
                cur, pos = [], start
                continue
        rel = cmd.islower()
        n = 6 if cmd in "Cc" else 2
        v = [float(t) for t in toks[i : i + n]]
        i += n
        if rel:
            v = [v[k] + pos[k % 2] for k in range(n)]
        if cmd in "Mm":
            if cur:
                out.append(cur)
            cur, start = [tuple(v)], tuple(v)
            cmd = "l" if rel else "L"  # implicit lineto after a moveto
        elif cmd in "Ll":
            cur.append(tuple(v))
        else:
            (x0, y0), (x1, y1, x2, y2, x3, y3) = pos, v
            for k in range(1, 9):
                t = k / 8
                a, b, c, e = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t**3
                cur.append((a * x0 + b * x1 + c * x2 + e * x3, a * y0 + b * y1 + c * y2 + e * y3))
        pos = tuple(v[-2:])
    if cur:
        out.append(cur)
    return out


def logo_shape(svg_path, width):
    """The artwork as one shapely geometry, `width` mm wide, centred on (0, 0)."""
    svg = open(svg_path).read()
    vb = [float(v) for v in re.search(r'viewBox="([^"]+)"', svg).group(1).split()]
    tx, ty, sx, sy = (
        float(v)
        for v in re.search(
            r"translate\(([-\d.]+),([-\d.]+)\)\s*scale\(([-\d.]+),([-\d.]+)\)", svg
        ).groups()
    )
    k = width / vb[2]
    cx, cy = vb[0] + vb[2] / 2, vb[1] + vb[3] / 2
    polys = []
    for d in re.findall(r'\sd="([^"]+)"', svg):
        for sub in svg_subpaths(d):
            pts = [((tx + sx * x - cx) * k, (ty + sy * y - cy) * k) for x, y in sub]
            if len(pts) >= 3:
                polys.append(Polygon(pts).buffer(0))
    return reduce(lambda a, b: a.symmetric_difference(b), polys).simplify(0.02)


def write_footprint(shape, name, out_dir):
    mm = pcbnew.FromMM
    out = []
    for g in getattr(shape, "geoms", [shape]):
        ps = pcbnew.SHAPE_POLY_SET()
        ps.NewOutline()
        for x, y in list(g.exterior.coords)[:-1]:
            ps.Append(mm(x), mm(y))
        for hole in g.interiors:
            ps.NewHole()
            for x, y in list(hole.coords)[:-1]:
                ps.Append(mm(x), mm(y), -1, ps.OutlineCount() - 1)
        ps.Fracture()
        for o in range(ps.OutlineCount()):
            line = ps.Outline(o)
            xy = " ".join(
                f"(xy {pcbnew.ToMM(line.CPoint(j).x):.3f} {pcbnew.ToMM(line.CPoint(j).y):.3f})"
                for j in range(line.PointCount())
            )
            out.append(
                f'  (fp_poly (pts {xy}) (stroke (width 0) (type solid)) (fill yes) (layer "F.SilkS"))'
            )
    with open(os.path.join(out_dir, f"{name}.kicad_mod"), "w") as f:
        f.write(
            f'(footprint "{name}" (version 20241229) (generator "chytra-budka") (layer "F.Cu")\n'
            "  (attr board_only exclude_from_pos_files exclude_from_bom)\n"
            '  (property "Reference" "LOGO1" (at 0 0 0) (layer "F.Fab") (hide yes)'
            " (effects (font (size 1 1) (thickness 0.15))))\n"
            '  (property "Value" "Logo" (at 0 0 0) (layer "F.Fab") (hide yes)'
            " (effects (font (size 1 1) (thickness 0.15))))\n" + "\n".join(out) + "\n)\n"
        )


def thinnest_ok(shape, w=JLC_MIN_SILK):
    """True if nothing of the artwork vanishes when eroded by half the minimum width."""
    eroded = shape.buffer(-w / 2).buffer(w / 2)
    lost = shape.difference(eroded).area / shape.area
    return lost, lost < 0.02


def main():
    svg, name, width, out_dir = sys.argv[1], sys.argv[2], float(sys.argv[3]), sys.argv[4]
    shape = logo_shape(svg, width)
    x0, y0, x1, y1 = shape.bounds
    lost, ok = thinnest_ok(shape)
    write_footprint(shape, name, out_dir)
    print(
        f"✓ {name}: {x1 - x0:.1f} × {y1 - y0:.1f} mm, "
        f"{lost * 100:.1f} % thinner than {JLC_MIN_SILK} mm {'(ok)' if ok else '(TOO THIN)'}"
    )


if __name__ == "__main__":
    main()
