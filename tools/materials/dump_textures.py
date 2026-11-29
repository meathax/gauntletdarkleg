"""Dumps every world texture that a set of captures draws (input of build_materials.py).

  python -I tools/materials/dump_textures.py --exe <gdl_scene_render.exe> --disk roms/gauntdl.img --out <dir> SNAP_OR_RAM ...

SNAP_OR_RAM: a gdl_port snapshot, or a bare 8 MB guest RAM image (the 824-byte header is added). The renderer writes
<hash>.rgba (u32 width, u32 height, RGBA bytes) and index.tsv ("hash name model width height") for each distinct
decoded texture it uploads; the hash is material_content_hash (runtime/scene_render/material_pack.h). Run it over captures
of every level, hero and boss you want covered; textures that no capture draws get no entry (they keep the derived PBR path).
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument("--exe", required=True)
ap.add_argument("--disk", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("captures", nargs="+")
a = ap.parse_args()
out = Path(a.out)
out.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, GDL_SCENE_DUMP_TEXTURES=str(out.resolve()), GDL_SCENE_MATERIALS="1", GDL_SCENE_MATERIAL_MAPS="off")
for cap in a.captures:
    data = Path(cap).read_bytes()
    with tempfile.TemporaryDirectory() as tmp:
        snap = Path(tmp) / "capture.snap"
        snap.write_bytes((bytes(824) + data) if len(data) == 8 * 1024 * 1024 else data)
        r = subprocess.run([a.exe, str(snap), "--disk", a.disk, "--size", "640x480", "--msaa", "1", "--out", str(Path(tmp) / "x")],
                           env=env, capture_output=True, text=True)
    print(cap, "exit", r.returncode, "textures so far", len(list(out.glob("*.rgba"))))
    if r.returncode:
        sys.stderr.write(r.stderr[-400:])
