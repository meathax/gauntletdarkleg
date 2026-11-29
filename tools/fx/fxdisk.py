"""Name directories of the game's objects.rom packs (read from the player's disk, nothing is written).

objects.rom layout used here (all little endian):
  +0x58  offset of the object-name directory   (24-byte entries: name[16], float radius, u32 object index)
  +0x5C  offset of the texture-name directory  (36-byte entries: name[30], u16 texture index, u16 w, u16 h)
         -- runtime/scene/scene_geometry.cpp TextureSource::texture_names reads the same words (pread at 92)
  +0x60  object count, +0x64 texture count; the texture-name directory runs to the end of the file.
Both directories are sparse: unnamed objects / textures keep an empty name.
"""
from __future__ import annotations

import struct
import sys
from functools import lru_cache
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gdl_disk  # noqa: E402

MAIN = Path("D:/Arcade/AI/aCORES/GDL DECOMP")
DEFAULT_DISK = MAIN / "roms" / "gauntdl.img"


class Packs:
    def __init__(self, disk: Path = DEFAULT_DISK):
        self.disk = gdl_disk.FsysDisk(disk)
        self.files = {e.path.lower(): e.path for e in self.disk.entries() if not e.is_directory}

    def dirs(self):
        return sorted({p.rsplit("/", 1)[0] for p in self.files if p.endswith("/objects.rom")})

    @lru_cache(maxsize=4096)
    def names(self, model_dir: str):
        """(object_names, texture_names) lists for a model directory such as /players/war/sfxred."""
        path = self.files.get(model_dir.rstrip("/").lower() + "/objects.rom")
        if not path:
            return [], []
        b = self.disk.read_file(path)
        if len(b) < 104:
            return [], []
        o_dir, t_dir, n_obj, n_tex = struct.unpack_from("<4I", b, 0x58)
        objs = [""] * min(n_obj, 65536)
        texs = [""] * min(n_tex, 65536)
        if 0 < o_dir <= t_dir <= len(b):
            for i in range(o_dir, t_dir - 23, 24):
                name = b[i:i + 16].split(b"\0", 1)[0].decode("latin1")
                idx = struct.unpack_from("<I", b, i + 20)[0]
                if idx < len(objs):
                    objs[idx] = name
        if 0 < t_dir < len(b) and (len(b) - t_dir) % 36 == 0:
            for i in range(t_dir, len(b), 36):
                name = b[i:i + 30].split(b"\0", 1)[0].decode("latin1")
                idx = struct.unpack_from("<H", b, i + 30)[0]
                if idx < len(texs):
                    texs[idx] = name
        return objs, texs


if __name__ == "__main__":
    import argparse
    import json
    import re
    ap = argparse.ArgumentParser(description="List object/texture names of model directories")
    ap.add_argument("prefix", nargs="*", default=["/players/war/sfxred"])
    ap.add_argument("--disk", type=Path, default=DEFAULT_DISK)
    a = ap.parse_args()
    # Git Bash rewrites "/players/..." into a Windows path: accept "players/..." and undo that rewrite.
    a.prefix = ["/" + re.sub(r"^.*?/(?=(players|weapons|powerups|shop|static|pdata|items|levels))", "", x.replace("\\", "/")).lstrip("/")
                for x in a.prefix]
    p = Packs(a.disk)
    out = {}
    for d in p.dirs():
        if any(d.startswith(x.lower()) for x in a.prefix):
            o, t = p.names(d)
            out[d] = {"objects": [x for x in o if x], "textures": [x for x in t if x]}
    print(json.dumps(out, indent=1))
