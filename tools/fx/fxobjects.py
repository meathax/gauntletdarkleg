"""List every object of a loaded model directory with the textures its mesh draws (read from one RAM image).

  python -I tools/fx/fxobjects.py IMAGE.bin weapons [players/war/sfxyel ...] --out objects.json
Object records are at model base + 0x68 + index * 0x8C (count at base + 0x60, as TextureSource reads them);
textures come from the decoded LOD 0 mesh (tools/scene_export/export_scene.py). Unnamed objects / textures are
listed as #index. Useful for the unnamed flip-book objects that magic and some turbo moves draw.
"""
import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fxdisk  # noqa: E402
import fxtrace  # noqa: E402

es = fxtrace.es


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", type=Path)
    ap.add_argument("dirs", nargs="+")
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    s = fxtrace.Ram(a.image.read_bytes())
    tr = fxtrace.Tracer(fxdisk.Packs())
    want = {"/" + re.sub(r"^.*?/(?=(players|weapons|powerups|static|shop)\b)", "", d.replace("\\", "/")).strip("/").lower() for d in a.dirs}
    out = {}
    for m in range(min(max(s.i32(es.G_MODEL_COUNT), 0), 0x700)):
        d = tr.model_dir(s, m)
        if d not in want:
            continue
        base = s.u32(es.G_MODEL_BASE + 4 * m)
        if not s.ok(base, 0x68):
            continue
        onames = tr.packs.names(d)[0]
        rows = []
        for i in range(min(s.i32(base + 0x60), 4096)):
            o = es.Obj()
            o.obj_id, o.objdef, o.lod = (m << 16) | i, base + 0x68 + i * 0x8C, 0
            o.tex_override, o.tex_sel = 0, -1
            texs = []
            try:
                g = es.decode_object(s, o, Counter())
                for t in sorted({x[3] for x in g.tris if x[3] is not None}) if g else []:
                    n = tr.tex_name(s, t)
                    if n:
                        texs.append(n[1] if n[0] == d else f"{n[0]}:{n[1]}")
            except Exception as e:  # noqa: BLE001  (an undecodable record is listed, not fatal)
                texs = [f"undecoded: {e}"]
            rows.append({"index": i, "name": onames[i] if i < len(onames) else "", "tex": texs})
        out[d] = rows
    a.out.write_text(json.dumps(out, indent=1), encoding="utf-8")
    print({d: len(r) for d, r in out.items()})


if __name__ == "__main__":
    main()
