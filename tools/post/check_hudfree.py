#!/usr/bin/env python3
"""Check the HUD-free inputs the presenter hands to a frame generator (docs/upscalers.md 13.1).

Run the offscreen presenter with GDL_PRESENT_TEST_HUDFREE=1 and shots (GDL_SCENE_SHOTS); every capture then also
writes SHOT.ppm.<frame>.hudless.rgba, .ui.rgba and .back.rgba ("GDLRGBA width height", then width*height*4 bytes).
For each triple this script checks

    back buffer == ui + hudless * (1 - ui.alpha)      (premultiplied; 8-bit rounding allowed)

reports how many pixels the UI covers, and (with --out) writes PNGs: the hudless picture, the UI coverage (alpha as grey)
and the back buffer.

  python -I tools/post/check_hudfree.py SHOT_DIR [--out OUT_DIR]
"""
import argparse
import pathlib
import sys

import numpy as np
from PIL import Image


def load(path):
    data = pathlib.Path(path).read_bytes()
    nl = data.index(b"\n")
    parts = data[:nl].split()
    assert parts[0] == b"GDLRGBA", path
    w, h = int(parts[1]), int(parts[2])
    return np.frombuffer(data, np.uint8, w * h * 4, nl + 1).reshape(h, w, 4)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    d = pathlib.Path(a.dir)
    out = pathlib.Path(a.out) if a.out else None
    if out:
        out.mkdir(parents=True, exist_ok=True)
    triples = []
    for back in sorted(d.glob("*.back.rgba")):
        stem = back.name[:-len(".back.rgba")]
        h, u = d / (stem + ".hudless.rgba"), d / (stem + ".ui.rgba")
        if h.exists() and u.exists():
            triples.append((stem, back, h, u))
    if not triples:
        print("no capture triples found")
        return 1
    bad = 0
    for stem, back, hp, up in triples:
        b, h, u = (load(p).astype(np.float64) for p in (back, hp, up))
        alpha = u[..., 3:4] / 255.0
        comp = u[..., :3] + h[..., :3] * (1.0 - alpha)
        err = np.abs(comp - b[..., :3])
        covered = int((u[..., 3] > 0).sum())
        full = int((u[..., 3] > 250).sum())
        # pixels the generator would NOT have to guess: hudless == back where the UI is empty
        outside = u[..., 3] == 0
        same_outside = float(np.mean(np.abs(h[..., :3] - b[..., :3])[outside].max(axis=-1) <= 1.0)) if outside.any() else 1.0
        status = "ok" if err.max() <= 2.0 else "MISMATCH"
        if status != "ok":
            bad += 1
        print(f"{stem}: ui covers {covered} px ({full} opaque); max |back - (ui + hudless*(1-a))| = {err.max():.1f}/255, mean {err.mean():.4f}; "
              f"hudless == back outside the ui: {same_outside*100:.2f}%  {status}")
        if out:
            name = stem.replace(".ppm", "")
            Image.fromarray(h[..., :3].astype(np.uint8)).save(out / f"{name}_hudless.png")
            ui_img = np.concatenate([u[..., :3], u[..., 3:4]], axis=-1).astype(np.uint8)
            Image.fromarray(ui_img[..., 3]).save(out / f"{name}_ui_alpha.png")
            Image.fromarray(b[..., :3].astype(np.uint8)).save(out / f"{name}_back.png")
    print(f"{len(triples)} captures, {bad} mismatches")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
