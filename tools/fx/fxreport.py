"""Per class x move digest of traced draws (markdown), for docs/effect_trace.md.

  python -I tools/fx/fxreport.py build/agent_X/perf* > digest.md
For each (mover class, move) it lists the effect objects (name families) that the mover owned, drew from its
slot's sfx set, or was the nearest player to, with how many traced instances drew them and their frame range
relative to the move start (30 frames per second). Shared hit / blood / spark draws are listed separately.
"""
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fxmap  # noqa: E402
import fxtrace  # noqa: E402

KEYS = [("ATTPWRALOW", {0x3D}), ("ATTPWRACLOSE", {0x3F}), ("ATTPWRAMED", {0x41}), ("ATTPWRATHROW", {0x43}), ("ATTPWRB", {0x45}),
        ("ATTPWRC", {0x46}), ("COMBOACT1 (initiator)", {0x47}), ("class combo (partner)", set(range(0x6F, 0x7B))),
        ("THROW (shot)", {0x4A, 0x4B, 0x4C, 0x4D}), ("MAGICS (blast)", {0x5C}), ("THROWPOTION (shot)", {0x5E})]
NOISE = re.compile(r"^(BLOOD|SPARKS|HITCOL|HITDIE|EXPSMALL|FIREDIE|FIREHIT|ACIDDIE|LIGHTDIE|GENDEST|EXPLOSION|EXPRING|NULLFX)")


def main(paths):
    agg = defaultdict(lambda: defaultdict(lambda: [0, 99, -1, set()]))
    count = defaultdict(int)
    for root in paths:
        for mj in sorted(Path(root).glob("*/moves.json")):
            for m in json.loads(mj.read_text(encoding="utf-8"))["moves"]:
                acts = [p[0] for p in m["phases"]]
                for key, ids in KEYS:
                    if acts[0] in ids or (key.startswith("class") and set(acts) & ids):
                        if key.startswith("MAGICS") and m.get("magic_flags_pending", 0) & 2:
                            key = "MAGICS + Turbo (ring, flag 2)"
                        if key.startswith("class"):
                            key = fxtrace.ACTION_NAMES[next(a for a in acts if a in ids)]
                        k = (m["class"] % 8, key)
                        count[k] += 1
                        for e in m["draws"]:
                            d = e["draw"]
                            if not e["new"] or not (e.get("owned") or e.get("slot_set") or e.get("nearest")):
                                continue
                            if d["k"] != "obj":
                                name, dg = d["k"] + ":" + "/".join(t.split(":")[-1] for t in e["tex"]), ""
                            else:
                                if re.match(r"/players/\w+/(yel|blu|red|gre)", d["dir"]) and d["obj"] != "WEAP_HOLD":
                                    continue
                                name, dg = fxmap.family(d["obj"])[0], fxmap.dir_glob(d["dir"])
                            x = agg[k][(dg, name)]
                            x[0] += 1
                            x[1] = min(x[1], e["first"])
                            x[2] = max(x[2], e["last"])
                            x[3].add("YBRG"[m["player"]])
                        break
    for c in range(8):
        print(f"\n### {fxtrace.CLASSES[c]}\n")
        print("| move | traced | effect objects (instances, frames from move start, slots) | shared hits |")
        print("|---|---|---|---|")
        for key in sorted({k for (cc, k) in count if cc == c}, key=lambda k: [x for x, _ in KEYS].index(k) if k in [x for x, _ in KEYS] else 7):
            n = count[(c, key)]
            rows = sorted(agg[(c, key)].items(), key=lambda kv: (kv[1][1], kv[0][1]))
            fx = [f"`{name}` ({v[0]}, {v[1]}-{v[2]}, {''.join(sorted(v[3]))})" for (dg, name), v in rows
                  if not NOISE.match(name) and v[0] * 3 >= n]
            hits = sorted({name for (dg, name), v in rows if NOISE.match(name)})
            print(f"| {key} | {n} | {', '.join(fx) or 'no class effect object'} | {', '.join(hits)} |")


if __name__ == "__main__":
    main(sys.argv[1:])
