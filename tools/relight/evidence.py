"""Before / after evidence of the lighting mood: arcade | moody | dark over the evidence snapshots (every realm), as contact
sheets under 400 KB, plus the mean luminance of every picture.

usage: evidence.py WORKDIR --exe EXE --name rt_off [--env GDL_SCENE_RT=high ...] [--warm 32] [--slugs a,b] [--sheets DIR]
                   [--moods arcade,moody,dark] [--size 800x450]
Writes WORKDIR/<slug>_<name>_<mood>.png and DIR/relight_<name>_{1,2}.jpg (8 snapshots each).
"""
import argparse, pathlib, subprocess, sys
import numpy as np
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import render_moods as rm


def luma(path):
    a = np.asarray(Image.open(path).convert("RGB")).astype(np.float64)
    a = a[: int(a.shape[0] * 5 / 6)]          # without the (hidden) HUD strip
    return float((a @ np.array([0.2126, 0.7152, 0.0722])).mean())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--exe", required=True); ap.add_argument("--name", required=True)
    ap.add_argument("--env", action="append", default=[]); ap.add_argument("--warm", type=int, default=0)
    ap.add_argument("--slugs", default=""); ap.add_argument("--sheets", default=""); ap.add_argument("--moods", default="arcade,moody,dark")
    ap.add_argument("--size", default="800x450"); ap.add_argument("--w", type=int, default=400)
    a = ap.parse_args()
    slugs = [s for s in a.slugs.split(",") if s] or rm.EVIDENCE
    moods = a.moods.split(",")
    env = dict(x.split("=", 1) for x in a.env)
    for m in moods:
        e = dict(env)
        if m != "arcade":
            e["GDL_SCENE_LIGHTING_MOOD"] = m
        rm.run(a.work, a.exe, slugs, a.size, f"_{a.name}_{m}", e, a.warm, quiet=True)
    print(f"{'snapshot':12s} " + " ".join(f"{m:>8s}" for m in moods))
    for s in slugs:
        print(f"{s:12s} " + " ".join(f"{luma(pathlib.Path(a.work) / f'{s}_{a.name}_{m}.png'):8.1f}" for m in moods))
    sheets = pathlib.Path(a.sheets or a.work)
    tags = ",".join(f"_{a.name}_{m}" for m in moods)
    for k in range(0, len(slugs), 8):
        subprocess.run([sys.executable, str(HERE / "mood_sheet.py"), str(sheets / f"relight_{a.name}_{k // 8 + 1}.jpg"), a.work,
                        "--slugs", ",".join(slugs[k:k + 8]), "--tags", tags, "--w", str(a.w), "--crop-hud"], check=True)


if __name__ == "__main__":
    main()
