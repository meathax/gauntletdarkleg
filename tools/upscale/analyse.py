#!/usr/bin/env python3
"""Metrics for a tools/upscale/run_matrix.py output folder.

usage: py -3.14 tools/upscale/analyse.py DIR [--md] [--only prefix]

Against the accumulated-supersampling reference (same instant, 64 samples):
  PSNR      whole frame, mean of frames 60 and 119
  opaque / alpha-test / blended   PSNR restricted to pixel classes; the alpha-test
            region is the alpha-tested pixels dilated by 4 pixels (their edges)
  geoedg    PSNR within 2 pixels of depth discontinuities (polygon silhouettes),
            alpha-tested pixels excluded
  edge      mean gradient magnitude relative to the reference (1 = same sharpness)
  seqPSNR   mean PSNR over the 30-frame crop sequence
  flicker   mean absolute difference between the frame-to-frame change of the
            image and that of the reference over the crop sequence (8-bit levels);
            0 = changes exactly like the reference, larger = crawl / shimmer / lag
Needs numpy and Pillow (system Python, not the toolchain Python).
"""
import glob, json, os, sys
import numpy as np
from PIL import Image, ImageFilter


def load(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32)


def psnr(a, b, m=None):
    d = (a - b) ** 2
    mse = float(d[m].mean()) if m is not None else float(d.mean())
    return 99.0 if mse <= 0 else 10.0 * np.log10(255.0 * 255.0 / mse)


def grad(im):
    g = im.mean(axis=2)
    return float(np.abs(np.diff(g, axis=0)).mean() + np.abs(np.diff(g, axis=1)).mean())


def main():
    d = sys.argv[1]
    md = "--md" in sys.argv
    only = sys.argv[sys.argv.index("--only") + 1] if "--only" in sys.argv else ""
    stats = {}
    sp = os.path.join(d, "stats.jsonl")
    if os.path.exists(sp):
        for line in open(sp):
            j = json.loads(line)
            stats[j.get("config", j["mode"])] = j
    refs, masks = {}, {}
    for f in (60, 119):
        refs[f] = load(os.path.join(d, "ref_full_%04d.png" % f))
        c = Image.open(os.path.join(d, "class_full_%04d.png" % f)).convert("L")
        cut = c.point(lambda v: 255 if 100 < v < 160 else 0).filter(ImageFilter.MaxFilter(9))
        ca = np.asarray(c)
        cutm = np.asarray(cut) > 0
        blend = (ca > 200) & ~cutm
        dp = os.path.join(d, "depth_full_%04d.png" % f)
        geo = None
        if os.path.exists(dp):
            z = np.asarray(Image.open(dp).convert("L"), dtype=np.float32)
            e = np.zeros(z.shape, dtype=bool)
            e[:, 1:] |= np.abs(np.diff(z, axis=1)) > 6
            e[1:, :] |= np.abs(np.diff(z, axis=0)) > 6
            geo = np.asarray(Image.fromarray(e.astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(5))) > 0
            geo &= ~cutm
        masks[f] = (~cutm & ~blend, cutm, blend, geo)
    refseq = [load(os.path.join(d, "ref_crop_%04d.png" % f)) for f in range(90, 120)]
    names = sorted({os.path.basename(p)[:-len("_full_0060.png")] for p in glob.glob(os.path.join(d, "*_full_0060.png"))})
    order = list(stats.keys())
    names.sort(key=lambda n: order.index(n) if n in order else 999)
    rows = []
    for n in names:
        if n in ("ref", "class", "depth") or (only and not n.startswith(only)):
            continue
        acc = np.zeros(6)
        for f in (60, 119):
            im = load(os.path.join(d, "%s_full_%04d.png" % (n, f)))
            o, c, b, geo = masks[f]
            acc += np.array([psnr(im, refs[f]), psnr(im, refs[f], o), psnr(im, refs[f], c), psnr(im, refs[f], b), grad(im) / grad(refs[f]),
                             psnr(im, refs[f], geo) if geo is not None else 0.0])
        acc /= 2
        seq = [load(p) for p in sorted(glob.glob(os.path.join(d, "%s_crop_*.png" % n)))]
        sps, fl = 0.0, 0.0
        if len(seq) == len(refseq):
            sps = float(np.mean([psnr(a, b) for a, b in zip(seq, refseq)]))
            fl = float(np.mean([np.abs((seq[i] - seq[i - 1]) - (refseq[i] - refseq[i - 1])).mean() for i in range(1, len(seq))]))
        s = stats.get(n, {})
        g = s.get("gpu_ms", {})
        rows.append((n, s.get("render", [0, 0]), g.get("scene", 0), g.get("upscale", 0), g.get("post", 0), *acc, sps, fl))
    if md:
        print("| Configuration | Render size | PSNR | Opaque | Geometry edges | Alpha-test edges | Blended | Edge ratio | Sequence PSNR | Flicker |")
        print("|---|---|---|---|---|---|---|---|---|---|")
        for r in rows:
            print("| %s | %dx%d | %.2f | %.2f | %.2f | %.2f | %.2f | %.3f | %.2f | %.3f |" % (
                r[0], r[1][0], r[1][1], r[5], r[6], r[10], r[7], r[8], r[9], r[11], r[12]))
    else:
        print("%-20s %-10s | %6s %6s %6s %6s %6s %6s | %6s %7s" % ("config", "render", "PSNR", "opaq", "geoedg", "atest", "blend", "edge", "seqPS", "flicker"))
        for r in rows:
            print("%-20s %4dx%-5d | %6.2f %6.2f %6.2f %6.2f %6.2f %6.3f | %6.2f %7.3f" % (
                r[0], r[1][0], r[1][1], r[5], r[6], r[10], r[7], r[8], r[9], r[11], r[12]))


if __name__ == "__main__":
    main()
