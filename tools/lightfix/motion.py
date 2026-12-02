"""Motion check of the lighting mood on a recorded stream (gdl_scene_play): per-frame mean luminance and the mean absolute
difference of consecutive frames (flicker / pumping), for one or more executables and environments.

usage: motion.py WORK --stream NAME --window 4.3:10.3 --run TAG=EXE[;K=V;K=V] [--run ...] [--rt high] [--pt] [--size 640x360]
         [--rate 30] [--strip OUT.jpg --every 15]
Prints per run: frames, mean luminance (min / median / max), consecutive difference (median / 95th pct / max) and the frames
whose difference exceeds 3x the median (cuts are listed by the player's log as well). The strip shows every N-th frame of each
run in one row per run.
"""
import argparse, os, pathlib, subprocess, sys
import numpy as np
from PIL import Image, ImageDraw

MAIN = pathlib.Path(r"D:/Arcade/AI/aCORES/GDL DECOMP")
W = np.array([0.2126, 0.7152, 0.0722])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--stream", required=True); ap.add_argument("--window", required=True)
    ap.add_argument("--run", action="append", required=True); ap.add_argument("--rt", default="off"); ap.add_argument("--pt", default="")
    ap.add_argument("--size", default="640x360"); ap.add_argument("--rate", default="30")
    ap.add_argument("--strip", default=""); ap.add_argument("--every", type=int, default=15)
    a = ap.parse_args()
    work = pathlib.Path(a.work).resolve()
    rows = []
    for spec in a.run:
        tag, rest = spec.split("=", 1)
        parts = rest.split(";")
        exe, env_extra = parts[0], dict(p.split("=", 1) for p in parts[1:] if p)
        out = work / tag
        out.mkdir(parents=True, exist_ok=True)
        for f in out.glob("*.png"):
            f.unlink()
        env = {k: v for k, v in os.environ.items() if not k.startswith("GDL_SCENE_")}
        env.update(env_extra)
        cmd = [str(pathlib.Path(exe).resolve()), str(MAIN / "build/agent_streams/streams" / f"{a.stream}.gdlscene"), "--rate", a.rate,
               "--render", a.window, "--disk", str(MAIN / "roms/gauntdl.img"), "--size", a.size, "--aspect", "16:9",
               "--frames", str(out / "f"), "--frames-max", "2000", "--rt", a.rt]
        if a.pt:
            cmd += ["--pt", a.pt]
        r = subprocess.run(cmd, capture_output=True, text=True, env=env, cwd=str(MAIN))
        frames = sorted(out.glob("*.png"))
        if not frames:
            print(tag, "NO FRAMES", r.returncode, (r.stdout + r.stderr)[-600:])
            continue
        ims = [np.asarray(Image.open(f).convert("RGB")).astype(np.float32) for f in frames]
        ys = [im @ W for im in ims]
        mean = np.array([y.mean() for y in ys])
        diff = np.array([np.abs(ys[i] - ys[i - 1]).mean() for i in range(1, len(ys))])
        med = float(np.median(diff)) if len(diff) else 0.0
        spikes = [i for i, d in enumerate(diff, 1) if d > 3 * max(med, 0.5)]
        print(f"{tag:12s} frames {len(frames):4d}  luminance min {mean.min():6.1f} median {np.median(mean):6.1f} max {mean.max():6.1f}  "
              f"consecutive diff median {med:5.2f} p95 {np.percentile(diff, 95) if len(diff) else 0:5.2f} max {diff.max() if len(diff) else 0:6.2f}  "
              f"spikes {spikes[:12]}{' ...' if len(spikes) > 12 else ''}")
        rows.append((tag, frames))
    if a.strip and rows:
        n = min(len(f) for _, f in rows)
        picks = list(range(0, n, a.every))[:8]
        w = 240
        h = int(w * 9 / 16)
        sheet = Image.new("RGB", (w * len(picks), h * len(rows)))
        for r_i, (tag, frames) in enumerate(rows):
            for c_i, k in enumerate(picks):
                im = Image.open(frames[k]).convert("RGB").resize((w, h))
                d = ImageDraw.Draw(im)
                d.rectangle((0, 0, 6 * (len(tag) + 6) + 4, 12), fill=(0, 0, 0))
                d.text((2, 0), f"{tag} #{k}", fill=(255, 255, 0))
                sheet.paste(im, (c_i * w, r_i * h))
        sheet.save(a.strip, quality=82)
        print("strip", a.strip)


if __name__ == "__main__":
    main()
