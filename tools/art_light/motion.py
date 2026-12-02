"""Motion runs of the lighting presets on the recorded streams (agent art-light): frames, per-frame luminance, consecutive
difference, the exposure log, and a strip (one row per run).

usage: motion.py WORK --stream NAME --window A:B --run TAG=EXE[;preset=high|medium|arcade][;K=V...] [--run ...] [--size 640x360]
                 [--rate 60] [--strip OUT.jpg] [--every 20] [--cols 8] [--keep]
The preset's environment comes from survey.CONFIGS (ray tracing: --rt high --rt-gi medium for preset high). The exposure log
(GDL_SCENE_EXPOSURE_LOG) of each run is summarised: range of the exposure, reversals of >= 0.05 stops, largest step.
"""
import argparse, os, pathlib, subprocess, sys
import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from survey import CONFIGS

MAIN = pathlib.Path(r"D:/Arcade/AI/aCORES/GDL DECOMP")
W = np.array([0.2126, 0.7152, 0.0722])


def exposure_summary(path):
    ev = []
    for line in open(path, errors="replace"):
        p = line.strip().split(",")
        if len(p) < 6 or p[0].startswith("#") or p[0] == "-":
            continue
        try:
            ev.append(float(p[4]))
        except ValueError:
            continue
    if len(ev) < 3:
        return "exposure log: -"
    ev = np.array(ev)
    d = np.diff(ev)
    rev, last, ext = 0, 0, ev[0]
    for x in ev[1:]:
        if last >= 0 and x < ext - 0.05:
            rev += last > 0; last = -1; ext = x
        elif last <= 0 and x > ext + 0.05:
            rev += last < 0; last = 1; ext = x
        elif (last > 0 and x > ext) or (last < 0 and x < ext):
            ext = x
    return f"ev {ev.min():+.3f}..{ev.max():+.3f} (span {ev.max() - ev.min():.3f}) reversals>=0.05: {rev} max step {np.abs(d).max():.4f}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--stream", required=True); ap.add_argument("--window", required=True)
    ap.add_argument("--run", action="append", required=True); ap.add_argument("--size", default="640x360")
    ap.add_argument("--rate", default="60"); ap.add_argument("--strip", default=""); ap.add_argument("--every", type=int, default=20)
    ap.add_argument("--cols", type=int, default=8); ap.add_argument("--keep", action="store_true")
    ap.add_argument("--cache", default="")
    a = ap.parse_args()
    work = pathlib.Path(a.work).resolve()
    cache = pathlib.Path(a.cache).resolve() if a.cache else work / "shader_cache"
    cache.mkdir(parents=True, exist_ok=True)
    rows = []
    for spec in a.run:
        tag, rest = spec.split("=", 1)
        parts = rest.split(";")
        exe, kv = parts[0], dict(p.split("=", 1) for p in parts[1:] if p)
        preset = kv.pop("preset", "arcade")
        out = work / f"{a.stream}_{tag}"
        out.mkdir(parents=True, exist_ok=True)
        for f in out.glob("*.png"):
            f.unlink()
        env = {k: v for k, v in os.environ.items() if not k.startswith("GDL_SCENE_")}
        penv = dict(CONFIGS[preset][0])
        rt = penv.pop("GDL_SCENE_RT", "off"); gi = penv.pop("GDL_SCENE_RT_GI", "")
        env.update(penv); env.update(kv)
        log = out / "exposure.log"
        env["GDL_SCENE_EXPOSURE_LOG"] = str(log)
        cmd = [str(pathlib.Path(exe).resolve()), str(MAIN / "build/agent_streams/streams" / f"{a.stream}.gdlscene"), "--rate", a.rate,
               "--render", a.window, "--disk", str(MAIN / "roms/gauntdl.img"), "--size", a.size, "--aspect", "16:9",
               "--frames", str(out / "f"), "--frames-max", "4000", "--rt", rt, "--shader-cache", str(cache)]
        if gi:
            cmd += ["--rt-gi", gi]
        r = subprocess.run(cmd, capture_output=True, text=True, env=env, cwd=str(MAIN))
        frames = sorted(out.glob("*.png"))
        if not frames:
            print(tag, "NO FRAMES", r.returncode, (r.stdout + r.stderr)[-800:])
            continue
        ys = [(np.asarray(Image.open(f).convert("RGB")).astype(np.float32) @ W) for f in frames]
        mean = np.array([y.mean() for y in ys])
        diff = np.array([np.abs(ys[i] - ys[i - 1]).mean() for i in range(1, len(ys))])
        med = float(np.median(diff)) if len(diff) else 0.0
        spikes = [i for i, d in enumerate(diff, 1) if d > 3 * max(med, 0.5)]
        first = " ".join(f"{m:.0f}" for m in mean[:6])
        print(f"{a.stream} {tag:10s} frames {len(frames):4d} luma min {mean.min():5.1f} med {np.median(mean):5.1f} max {mean.max():5.1f} "
              f"| diff med {med:4.2f} p95 {np.percentile(diff, 95) if len(diff) else 0:5.2f} max {diff.max() if len(diff) else 0:5.1f} "
              f"| first frames {first} | spikes {spikes[:8]} | {exposure_summary(log) if log.exists() else 'no exposure log'}")
        rows.append((tag, frames))
    if a.strip and rows:
        n = min(len(f) for _, f in rows)
        picks = list(range(0, n, a.every))[: a.cols]
        w = 320
        h = int(w * 9 / 16)
        sheet = Image.new("RGB", (w * len(picks), h * len(rows)))
        for r_i, (tag, frames) in enumerate(rows):
            for c_i, k in enumerate(picks):
                im = Image.open(frames[k]).convert("RGB").resize((w, h), Image.LANCZOS)
                d = ImageDraw.Draw(im)
                lab = f"{a.stream} {tag} #{k}"
                d.rectangle((0, 0, 6 * len(lab) + 4, 12), fill=(0, 0, 0))
                d.text((2, 0), lab, fill=(255, 255, 0))
                sheet.paste(im, (c_i * w, r_i * h))
        q = 85
        import io
        while True:
            buf = io.BytesIO(); sheet.save(buf, "JPEG", quality=q)
            if buf.tell() <= 390 * 1024 or q <= 40:
                break
            q -= 5
        pathlib.Path(a.strip).write_bytes(buf.getvalue())
        print("strip", a.strip, buf.tell() // 1024, "KB")
    if not a.keep:
        for _, frames in rows:
            for f in frames:
                f.unlink()


if __name__ == "__main__":
    main()
