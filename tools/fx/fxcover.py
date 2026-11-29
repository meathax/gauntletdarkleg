"""Coverage table of traced moves: which move x class (and which player slots) has a trace.

  python -I tools/fx/fxcover.py build/agent_X/perf build/agent_X/perf2 ...
A move counts when its action ran and at least one effect draw (owned by the mover, from its slot's sfx set,
or nearest to it) appeared, except throws and team-combo phases, which count by the action alone.
"""
import json
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fxtrace  # noqa: E402

COLS = [("A close", {0x3F}), ("A med", {0x41}), ("A low", {0x3D}), ("A throw", {0x43}), ("B", {0x45}), ("C", {0x46}),
        ("combo start", {0x47}), ("throw", {0x4A, 0x4B, 0x4C, 0x4D}), ("magic blast", {0x5C}), ("magic shot", {0x5E}),
        ("super shot", {0x50, 0x51}), ("breath", {0x53}), ("hammer", {0x55}), ("gauntlet", {0x57, 0x59})]
COMBO = {0x6F: 0, 0x70: 0, 0x71: 0, 0x72: 1, 0x73: 2, 0x74: 3, 0x75: 4, 0x76: 4, 0x77: 4, 0x78: 5, 0x79: 6, 0x7A: 7}


def main(paths):
    cov = defaultdict(set)       # (class, col) -> slots
    for root in paths:
        for mj in Path(root).glob("*/moves.json"):
            for m in json.loads(mj.read_text(encoding="utf-8"))["moves"]:
                acts = {p[0] for p in m["phases"]}
                cls = m["class"] % 8
                fx = any(e["new"] and (e.get("owned") or e.get("slot_set") or e.get("nearest")) for e in m["draws"])
                for name, ids in COLS:
                    if acts & ids and (fx or name in ("throw", "combo start")):
                        cov[(cls, name)].add(m["player"])
                for a in acts:
                    if a in COMBO:   # the partner runs the initiator's class combo
                        cov[(COMBO[a], "class combo")].add(m["player"])
    cols = [c for c, _ in COLS[:8]] + ["class combo"] + [c for c, _ in COLS[8:]]
    print("| class | " + " | ".join(cols) + " |")
    print("|---" * (len(cols) + 1) + "|")
    for c in range(8):
        cells = []
        for col in cols:
            s = cov.get((c, col))
            cells.append(("yes " + "".join("YBRG"[p] for p in sorted(s))) if s else "-")
        print(f"| {fxtrace.CLASSES[c]} | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    main(sys.argv[1:])
