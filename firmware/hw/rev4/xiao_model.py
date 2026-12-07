"""
Seeed's XIAO ESP32-S3 3D models → the XIAO footprint frame used by both boards:
pin-field centre at the origin, USB-C at -X, Z up.

  rev4.3dshapes/XIAO_ESP32S3_Sense.step   — Sense, 2.5 mm up on header plastic
                                            (XIAO_DIP14, rev4 + garden THT)
  rev4.3dshapes/XIAO_ESP32S3_SMD.step     — plain S3 soldered flat by its castellations
                                            (garden SMD variant, JLC-assembled)

Both zips come from the Seeed wiki (downloaded once into ~/.cache/chytra-budka/xiao3d).
Seeed's frame: Y up, USB at +X → (x, y, z) ↦ (-x + 1.76, z + 6.11, y + lift).
The 3D files are not in git (5 MB, Seeed's).

Run:  freecadcmd xiao_model.py
"""

import os
import urllib.request
import zipfile

import Part
from FreeCAD import Placement, Rotation, Vector

WIKI = "https://files.seeedstudio.com/wiki/SeeedStudio-XIAO-ESP32S3/res/"
CACHE = os.path.expanduser("~/.cache/chytra-budka/xiao3d")
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rev4.3dshapes")
MODELS = [  # (zip, STEP inside it, output, lift above the board in mm)
    (
        "seeed-studio-xiao-esp32s3-sense-3d_model.zip",
        "Seeed Studio XIAO-ESP32-S3-Sense.step",
        "XIAO_ESP32S3_Sense.step",
        2.5,
    ),
    (
        "seeed-studio-xiao-esp32s3-3d_model.zip",
        "XIAO-ESP32S3 v2.step",
        "XIAO_ESP32S3_SMD.step",
        0.1,
    ),
]


def fetch(zip_name, member):
    os.makedirs(CACHE, exist_ok=True)
    zpath = os.path.join(CACHE, zip_name)
    if not os.path.exists(zpath):
        urllib.request.urlretrieve(WIKI + zip_name, zpath)
    with zipfile.ZipFile(zpath) as z:
        return z.extract(member, CACHE)


for zip_name, member, out, lift in MODELS:
    s = Part.Shape()
    s.read(fetch(zip_name, member))
    T = Placement(Vector(1.76, 6.11, lift), Rotation(Vector(0, 0, 1), 180)).multiply(
        Placement(Vector(0, 0, 0), Rotation(Vector(1, 0, 0), 90))
    )
    s = s.transformGeometry(T.toMatrix())
    b = s.BoundBox
    print(out, [round(v, 2) for v in (b.XMin, b.XMax, b.YMin, b.YMax, b.ZMin, b.ZMax)])
    os.makedirs(OUT, exist_ok=True)
    s.exportStep(os.path.join(OUT, out))
