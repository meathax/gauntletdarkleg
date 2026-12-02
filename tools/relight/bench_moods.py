"""GPU cost of the lighting mood and of the specular lobe of the traced lights.

usage: bench_moods.py WORKDIR --exe EXE [--slugs castle-a4,hell-f2,mount-b5] [--sizes 2560x1440,3840x2160] [--frames 60] [--reps 3]

Each configuration is benchmarked with gdl_scene_render --bench (GPU time of the whole frame from the renderer's own
timestamps); the configurations are interleaved --reps times and the best "best frame" of each is kept (this PC's GPU is
shared: the minimum is the stable number). Prints the cost of each option against its base configuration.
"""
import argparse, pathlib, re, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import render_moods as rm

RT = {"GDL_SCENE_RT": "high"}
PT = {"GDL_SCENE_RT": "high", "GDL_SCENE_PT": "high"}
M, D, S = {"GDL_SCENE_LIGHTING_MOOD": "moody"}, {"GDL_SCENE_LIGHTING_MOOD": "dark"}, {"GDL_SCENE_RT_SPECULAR": "1"}
CONFIGS = [("off arcade", {}, None), ("off moody", M, "off arcade"), ("off dark", D, "off arcade"),
           ("off moody, no effect lights", {**M, "GDL_SCENE_LIGHTING_MOOD_LIGHTS": "0"}, "off arcade"),
           ("rt arcade", RT, None), ("rt dark", {**RT, **D}, "rt arcade"), ("rt arcade + specular", {**RT, **S}, "rt arcade"),
           ("rt dark + specular", {**RT, **D, **S}, "rt arcade"),
           ("pt arcade", PT, None), ("pt dark", {**PT, **D}, "pt arcade"), ("pt dark + specular", {**PT, **D, **S}, "pt arcade")]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--exe", required=True); ap.add_argument("--slugs", default="castle-a4,hell-f2,mount-b5")
    ap.add_argument("--sizes", default="2560x1440,3840x2160"); ap.add_argument("--frames", type=int, default=60); ap.add_argument("--reps", type=int, default=3)
    a = ap.parse_args()
    best = {}
    for size in a.sizes.split(","):
        for slug in a.slugs.split(","):
            for rep in range(a.reps):
                for name, env, _ in CONFIGS:
                    out = rm.run(a.work, a.exe, [slug], size, "_bench", env, warm=8, bench=a.frames, quiet=True)[slug]
                    m = re.search(r"gpu mean ([\d.]+) ms, best ([\d.]+) ms", out)
                    if m:
                        k = (size, slug, name)
                        best[k] = min(best.get(k, 1e9), float(m.group(2)))
            print(f"--- {slug} {size} (best GPU frame, ms)")
            for name, _, base in CONFIGS:
                v = best.get((size, slug, name))
                if v is None:
                    print(f"  {name:30s} n/a"); continue
                d = "" if base is None else f"  {v - best[(size, slug, base)]:+.3f} against {base}"
                print(f"  {name:30s} {v:7.3f}{d}")


if __name__ == "__main__":
    main()
