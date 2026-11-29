"""Self-test of the material pack tools: python -I tools/materials/test_gdlmat.py"""
import hashlib
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_materials as B  # noqa: E402
import gdlmat  # noqa: E402
import profiles as P  # noqa: E402


def check(cond, msg):
    if not cond:
        print("FAIL:", msg)
        sys.exit(1)


# the same vector as tests/scene_material_tests.cpp (material_content_hash)
check(gdlmat.content_hash(bytes(range(256)) * 4, 16, 16) == 0x5C8B1A219910F372, "content hash vector")

# BC5: smooth ramps are within 3 levels, flat blocks are exact
ramp = np.tile((np.arange(32) * 8).astype(np.uint8), (16, 1))
flat = np.full((16, 32), 77, np.uint8)
r, g = gdlmat.decode_bc5(gdlmat.encode_bc5(ramp, flat), 32, 16)
check(np.abs(r.astype(int) - ramp).max() <= 3 and (g == 77).all(), "BC5 round trip")

# deterministic pack from a synthetic texture set, validated by the reader
rng = np.random.RandomState(7)
tex = {}
for k, (w, h) in enumerate([(32, 32), (64, 16), (16, 16)]):
    rgba = np.clip(rng.normal(128, 40, (h, w, 4)), 0, 255).astype(np.uint8)
    rgba[:, :, 3] = 255
    hx = format(gdlmat.content_hash(rgba.tobytes(), w, h), "016x")
    tex[hx] = dict(name="?", model=9, w=w, h=h, rgba=rgba)
packs = []
for _ in range(2):
    entries = []
    for hx, t in tex.items():
        entries.append(B.build_entry(hx, t, "stone")[0])
    with tempfile.TemporaryDirectory() as d:
        path = Path(d) / "m.gdlmat"
        gdlmat.write_pack(path, entries)
        packs.append(hashlib.sha256(path.read_bytes()).hexdigest())
        back = gdlmat.read_pack(path)
        check(len(back) == len(tex), "entry count")
        for e in back:
            check(e["mips"] == gdlmat.mip_count(e["w"], e["h"]), "mip count")
            for k, (fmt, data) in e["maps"].items():
                expect = sum(((max(1, e["w"] >> l) + 3) // 4) * ((max(1, e["h"] >> l) + 3) // 4) * 16 for l in range(e["mips"]))
                check(len(data) == expect, "map size %d" % k)
check(packs[0] == packs[1], "pack bytes are deterministic")

# classifier: names and the flat-colour rule
flat_rgba = np.full((32, 32, 4), 90, np.uint8)
check(P.classify("LAVA", 9, 32, 32, P.features(flat_rgba)) == "lava", "name rule")
check(P.classify("RAIN", 9, 32, 32, P.features(flat_rgba)) is None, "vapour keeps the arcade look")
check(P.classify("?", 9, 32, 32, P.features(flat_rgba)) is None, "flat colour has nothing to derive")
d = P.derive(flat_rgba, "stone")
check(np.abs(d["sx"]).max() < 1e-6 and abs(float(d["height"].mean()) - 0.5) < 1e-3, "flat texture gives a flat normal")
print("PASS tools/materials")
