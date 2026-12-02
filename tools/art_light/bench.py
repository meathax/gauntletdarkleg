"""Paired A/B GPU cost of the art-light changes against main at a preset (gdl_scene_render --bench: GPU time of the whole frame
from the renderer's timestamps). Interleaved A, B, A, B ... per scene; best and median of the per-run means.

usage: bench.py WORK --a EXE --b EXE [--config high|medium] [--slugs castle-a4,temple-e1,town-g5,hell-f2] [--size 2560x1440]
                [--reps 3] [--frames 60]
"""
import argparse, pathlib, re, sys
import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "relight"))
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import render_moods as rm
from survey import CONFIGS


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--a", required=True); ap.add_argument("--b", required=True)
    ap.add_argument("--config", default="high"); ap.add_argument("--slugs", default="castle-a4,temple-e1,town-g5,hell-f2")
    ap.add_argument("--size", default="2560x1440"); ap.add_argument("--reps", type=int, default=3); ap.add_argument("--frames", type=int, default=60)
    a = ap.parse_args()
    env, _ = CONFIGS[a.config]
    print(f"config {a.config} size {a.size} frames {a.frames} reps {a.reps}")
    for slug in a.slugs.split(","):
        res = {"A": [], "B": []}
        for r in range(a.reps):
            for tag, exe in (("A", a.a), ("B", a.b)):
                out = rm.run(a.work, exe, [slug], a.size, "_bench", env, warm=8, bench=a.frames, quiet=True)[slug]
                m = re.search(r"gpu mean ([\d.]+) ms, best ([\d.]+) ms", out)
                if m:
                    res[tag].append((float(m.group(1)), float(m.group(2))))
        if res["A"] and res["B"]:
            ma = np.median([x[0] for x in res["A"]]); mb = np.median([x[0] for x in res["B"]])
            ba = min(x[1] for x in res["A"]); bb = min(x[1] for x in res["B"])
            print(f"{slug:10s} main mean {ma:6.2f} best {ba:6.2f} | branch mean {mb:6.2f} best {bb:6.2f} | delta mean {mb - ma:+.2f} best {bb - ba:+.2f} ms")
        else:
            print(slug, "no bench output", res)


if __name__ == "__main__":
    main()
