"""GPU cost of the hero light + baked light sources (and of the lighting mood) per ray-tracing pass.

usage: bench_cost.py OUTDIR --exe EXE [--exe2 EXE2] [--slugs town-g5] [--size 2560x1440] [--reps 3] [--frames 40]
                     [--mood dark] [--env K=V ...]

Configurations per mode (RT High, PT High), each with the mood, traced highlights and auto exposure on as the presets have them:
lights off, lights on (baked light sources + hero light soft). Every configuration runs --reps times interleaved; the smallest
value of each number is kept (shared GPU). Prints the whole-frame GPU time (best frame), the sum of the ray-tracing pass medians
and each pass median, and the difference lights on - off. With --exe2 the same table for a second executable.
"""
import argparse, json, os, pathlib, re, subprocess

MAIN = pathlib.Path(r"D:/Arcade/AI/aCORES/GDL DECOMP")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out"); ap.add_argument("--exe", required=True); ap.add_argument("--exe2", default="")
    ap.add_argument("--slugs", default="town-g5"); ap.add_argument("--size", default="2560x1440")
    ap.add_argument("--reps", type=int, default=3); ap.add_argument("--frames", default="40")
    ap.add_argument("--mood", default="dark"); ap.add_argument("--env", action="append", default=[])
    a = ap.parse_args()
    out = pathlib.Path(a.out).resolve(); out.mkdir(parents=True, exist_ok=True)
    seen = {}
    for line in open(MAIN / "build/cinematic-grade-tools/captures.jsonl"):
        c = json.loads(line); seen.setdefault(c["slug"], c["file"])
    modes = {"rt high": {"GDL_SCENE_RT": "high"}, "pt high": {"GDL_SCENE_RT": "high", "GDL_SCENE_PT": "high"}}
    common = {"GDL_SCENE_LIGHTING_MOOD": a.mood, "GDL_SCENE_RT_SPECULAR": "1", "GDL_SCENE_AUTO_EXPOSURE": "1", "GDL_SCENE_MATERIALS": "1",
              **dict(x.split("=", 1) for x in a.env)}
    variants = {"off": {}, "lights": {"GDL_SCENE_BAKED_LIGHTS": "1", "GDL_SCENE_HERO_LIGHT": "soft"}}
    exes = [("A", a.exe)] + ([("B", a.exe2)] if a.exe2 else [])
    plan = [(x, s, m, v) for x, _ in exes for s in a.slugs.split(",") for m in modes for v in variants]
    best, passes = {}, {}
    for rep in range(a.reps):
        for key in plan:
            x, s, m, v = key
            exe = str(pathlib.Path(dict(exes)[x]).resolve())
            snap = out / "bench.snap"; snap.write_bytes(bytes(824) + (MAIN / seen[s].replace("\\", "/")).read_bytes())
            env = {k: val for k, val in os.environ.items() if not k.startswith("GDL_SCENE_")}
            env.update(GDL_SCENE_RT_PROFILE="1", GDL_SCENE_WARM="20", **modes[m], **common, **variants[v])
            r = subprocess.run([exe, str(snap), "--disk", str(MAIN / "roms/gauntdl.img"), "--out", str(out / "bench"), "--size", a.size,
                                "--aspect", "16:9", "--msaa", "1", "--aniso", "8", "--no-hud", "--draw-distance", "max",
                                "--shader-cache", str(pathlib.Path(__file__).resolve().parents[2] / "build/agent_lightfix/eval/shader_cache"), "--bench", a.frames], capture_output=True, text=True, env=env, cwd=str(MAIN))
            text = r.stdout + r.stderr
            g = re.search(r"gpu mean [\d.]+ ms, best ([\d.]+) ms", text)
            prof = re.search(r"rt profile:(.*)", text)
            row = {"gpu": float(g.group(1)) if g else float("nan")}
            if prof:
                for name, val in re.findall(r"([a-z_]+) ([\d.]+)", prof.group(1)):
                    row[name] = float(val)
                sm = re.search(r"sum of medians ([\d.]+)", prof.group(1))
                if sm: row["sum"] = float(sm.group(1))
            b = best.setdefault(key, row)
            for k, val in row.items():
                if val == val and not (b.get(k, 1e9) <= val): b[k] = val
    for x, exe in exes:
        print(f"=== {x}: {exe}")
        for s in a.slugs.split(","):
            for m in modes:
                off, on = best[(x, s, m, "off")], best[(x, s, m, "lights")]
                keys = [k for k in on if k not in ("gpu", "sum") and abs(on.get(k, 0) - off.get(k, 0)) >= 0.005]
                print(f"{s} {a.size} {m}: frame {off['gpu']:.3f} -> {on['gpu']:.3f} ({on['gpu'] - off['gpu']:+.3f}); rt passes {off.get('sum', 0):.3f} -> {on.get('sum', 0):.3f} ({on.get('sum', 0) - off.get('sum', 0):+.3f}); "
                      + ", ".join(f"{k} {off.get(k, 0):.3f}->{on.get(k, 0):.3f}" for k in keys))
    (out / "bench_cost.json").write_text(json.dumps({" | ".join(k): v for k, v in best.items()}, indent=1))


if __name__ == "__main__":
    main()
