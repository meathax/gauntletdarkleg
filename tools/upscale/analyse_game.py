#!/usr/bin/env python3
"""Quality of upscaler output on exported game sequences (docs/scene_render.md section 10) against the
supersampled reference delivered with them (PREFIX_fNNN_ref3d.png).

usage: py -3.14 tools/upscale/analyse_game.py REF_PREFIX OUT_DIR NAME [NAME ...] [--from 16]

REF_PREFIX  sequence at the OUTPUT resolution, e.g. build/agent_scene2/dlss_samples/camera128_3840x2160/camera128
OUT_DIR     folder with the harness dumps NAME_NNNN.png (written with --dump-hudless: 3D layer before gamma)
--plain-ref: the reference is a plain set (no jitter, MSAA) whose own _3d.png is the reference image
(gdl_scene_play --export without --jitter), instead of PREFIX_fNNN_ref3d.png.
The special name "input" evaluates the sequence's own _3d.png (rendered at output resolution, no AA).

Per configuration, over frames --from .. last, inside the 3D window only:
  PSNR     mean PSNR against the reference (dB)
  worst    lowest single-frame PSNR
  edge     gradient magnitude relative to the reference
  flicker  mean |frame-to-frame change of the image - that of the reference| (8-bit levels)
Needs numpy and Pillow.
"""
import glob, json, os, sys
import numpy as np
from PIL import Image


def load(p, win):
    im = np.asarray(Image.open(p).convert("RGB"), dtype=np.float32)
    l, t, r, b = win
    return im[t:b, l:r]


def grad(im):
    g = im.mean(axis=2)
    return float(np.abs(np.diff(g, axis=0)).mean() + np.abs(np.diff(g, axis=1)).mean())


def main():
    args = sys.argv[1:]
    first = 16
    plain = "--plain-ref" in args
    if plain:
        args.remove("--plain-ref")
    if "--from" in args:
        i = args.index("--from")
        first = int(args[i + 1])
        del args[i:i + 2]
    refp, outd, names = args[0], args[1], args[2:]
    n = len(glob.glob(refp + "_f*.json"))
    j = json.load(open(refp + "_f000.json"))
    win = j.get("window_ltrb", [0, 0, j["width"], j["height"]])
    frames = list(range(first, n))
    refs = [load("%s_f%03d_%s.png" % (refp, f, "3d" if plain else "ref3d"), win) for f in frames]
    print("%d frames (%d..%d), window %s" % (len(frames), frames[0], frames[-1], win))
    print("%-28s %7s %7s %7s %8s" % ("configuration", "PSNR", "worst", "edge", "flicker"))
    for name in names:
        if name == "input":
            ims = [load("%s_f%03d_3d.png" % (refp, f), win) for f in frames]
        else:
            ims = [load(os.path.join(outd, "%s_%04d.png" % (name, f)), win) for f in frames]
        ps = []
        for a, r in zip(ims, refs):
            mse = float(((a - r) ** 2).mean())
            ps.append(99.0 if mse <= 0 else 10 * np.log10(255.0 * 255.0 / mse))
        fl = float(np.mean([np.abs((ims[i] - ims[i - 1]) - (refs[i] - refs[i - 1])).mean() for i in range(1, len(ims))]))
        ed = float(np.mean([grad(a) / grad(r) for a, r in zip(ims, refs)]))
        print("%-28s %7.2f %7.2f %7.3f %8.3f" % (name, float(np.mean(ps)), min(ps), ed, fl))


if __name__ == "__main__":
    main()
