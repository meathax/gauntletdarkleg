"""Which level model sets does each retained scene snapshot load? (for per-level in-engine HD comparisons)

Usage: hd_snapshot_levels.py --out levels.json snap1.snap snap2.snap ...
Writes {snapshot: {"levels": ["/levels/levelA1", ...], "items": [...]}}.
"""
import argparse, json, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/scene_export')]
from export_scene import Snap, Textures, G_MODEL_BASE


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('snaps', nargs='+', type=Path)
    a = ap.parse_args()
    out = {}
    for p in a.snaps:
        try:
            s = Snap(p)
            t = Textures(s, None)
            lv, it = set(), set()
            for m in range(min(t.nmodels, 0x700)):
                if not s.ok(s.u32(G_MODEL_BASE + 4 * m), 0x68):
                    continue
                n = '/' + t.model_name(m).strip('/')
                if n.startswith('/levels/'):
                    lv.add(n)
                elif n.startswith('/items/level'):
                    it.add(n)
            out[str(p)] = dict(levels=sorted(lv), items=sorted(it))
        except Exception as e:  # unreadable snapshot: skip
            out[str(p)] = dict(error=repr(e)[:120])
    a.out.write_text(json.dumps(out, indent=1))
    print(len(out), 'snapshots')


if __name__ == '__main__':
    main()
