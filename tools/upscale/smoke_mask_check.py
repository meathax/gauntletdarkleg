#!/usr/bin/env python3
"""Does the reactive mask change FSR smoke ghosting on exported game sets? docs/upscalers.md 16.5.

usage: py -3.14 -I tools/upscale/smoke_mask_check.py SET_PREFIX REF_PREFIX DIR_NOMASK DIR_MASK NAME OUT_PREFIX
           [--frame 63] [--from 16] [--box 192] [--scale 3]

SET_PREFIX  jittered input sets with _mask.png (gdl_scene_play --export --jitter)
REF_PREFIX  plain sets of the same frames (no jitter, MSAA 8) whose _3d.png is the reference
DIR_*       folders with NAME_NNNN.png outputs without / with the mask (stage or harness)

The plumes are found in the mask itself: pixels above 32/255 in the frame, grouped into connected
regions (4-neighbour), the largest ones kept. Per plume, over frames --from..last:
  PSNR inside the plume (mask > 32) and in a ring 16 pixels around it (where a trail would show),
  against the reference, without and with the mask; "trail" = mean |output - reference| in the ring.
Crops: OUT_PREFIX_plumeK.png, a row of tiles centred on the plume's centroid at --frame:
  input | reference | FSR without mask | FSR with mask | |difference| x4 without | with.
"""
import argparse
import numpy as np
from PIL import Image, ImageDraw


def img(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32)


def grey(p):
    return np.asarray(Image.open(p).convert("L"), dtype=np.float32)


def fit(a, shape, nearest):
    """Input sets rendered below the output size: scale the mask (nearest) and the input (bilinear) to it."""
    if a.shape[:2] == shape[:2]:
        return a
    im = Image.fromarray(a.astype(np.uint8))
    return np.asarray(im.resize((shape[1], shape[0]), Image.NEAREST if nearest else Image.BILINEAR), dtype=np.float32)


def components(m, minpix):
    h, w = m.shape
    lab = np.zeros((h, w), np.int32)
    out = []
    n = 0
    ys, xs = np.nonzero(m)
    for y0, x0 in zip(ys, xs):
        if lab[y0, x0]:
            continue
        n += 1
        stack = [(y0, x0)]
        lab[y0, x0] = n
        pts = []
        while stack:
            y, x = stack.pop()
            pts.append((y, x))
            for yy, xx in ((y - 1, x), (y + 1, x), (y, x - 1), (y, x + 1)):
                if 0 <= yy < h and 0 <= xx < w and m[yy, xx] and not lab[yy, xx]:
                    lab[yy, xx] = n
                    stack.append((yy, xx))
        if len(pts) >= minpix:
            a = np.array(pts)
            out.append((len(pts), n, a[:, 0].mean(), a[:, 1].mean(), a[:, 0].min(), a[:, 0].max(), a[:, 1].min(), a[:, 1].max()))
    out.sort(reverse=True)
    return lab, out


def dilate(m, r):
    o = m.copy()
    for _ in range(r):
        p = o.copy()
        p[1:] |= o[:-1]; p[:-1] |= o[1:]; p[:, 1:] |= o[:, :-1]; p[:, :-1] |= o[:, 1:]
        o = p
    return o


def psnr(a, b, sel):
    if sel.sum() == 0:
        return float("nan")
    mse = float(((a[sel] - b[sel]) ** 2).mean())
    return 99.0 if mse <= 0 else 10 * np.log10(255.0 ** 2 / mse)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("setp"); ap.add_argument("refp"); ap.add_argument("dno"); ap.add_argument("dyes"); ap.add_argument("name"); ap.add_argument("out")
    ap.add_argument("--frame", type=int, default=63)
    ap.add_argument("--from", dest="first", type=int, default=16)
    ap.add_argument("--box", type=int, default=192)
    ap.add_argument("--scale", type=int, default=3)
    ap.add_argument("--plumes", type=int, default=2)
    a = ap.parse_args()

    outshape = img("%s_f%03d_3d.png" % (a.refp, a.frame)).shape
    mask = fit(grey("%s_f%03d_mask.png" % (a.setp, a.frame)), outshape, True)
    lab, comps = components(mask > 32, 400)
    comps = comps[:a.plumes]
    print("frame %d: %d mask pixels > 32, plumes (pixels, centroid x,y, bbox):" % (a.frame, int((mask > 32).sum())))
    for c in comps:
        print("  %7d  (%6.1f, %6.1f)  x %d..%d  y %d..%d" % (c[0], c[3], c[2], c[6], c[7], c[4], c[5]))

    # per-frame metrics over the whole window, for each plume tracked by its mask in that frame
    frames = []
    f = a.first
    import os
    while os.path.exists("%s_f%03d_mask.png" % (a.setp, f)):
        frames.append(f)
        f += 1
    acc = {}
    for fr in frames:
        ref = img("%s_f%03d_3d.png" % (a.refp, fr))
        m = fit(grey("%s_f%03d_mask.png" % (a.setp, fr)), ref.shape, True) > 32
        no = img("%s/%s_%04d.png" % (a.dno, a.name, fr))
        yes = img("%s/%s_%04d.png" % (a.dyes, a.name, fr))
        inp = fit(img("%s_f%03d_3d.png" % (a.setp, fr)), ref.shape, False)
        ring = dilate(m, 16) & ~m
        for key, sel in (("plume", m), ("ring", ring)):
            s3 = np.repeat(sel[:, :, None], 3, axis=2)
            for tag, im in (("input", inp), ("nomask", no), ("mask", yes)):
                acc.setdefault((key, tag), []).append((psnr(im, ref, s3), float(np.abs(im - ref)[s3].mean()) if sel.any() else float("nan")))
    print("frames %d..%d, against the MSAA 8x reference (PSNR dB / mean abs difference in levels):" % (frames[0], frames[-1]))
    for key in ("plume", "ring"):
        row = []
        for tag in ("input", "nomask", "mask"):
            v = np.array(acc[(key, tag)])
            row.append("%s %.2f / %.2f" % (tag, np.nanmean(v[:, 0]), np.nanmean(v[:, 1])))
        print("  %-5s  %s" % (key, "   ".join(row)))

    # crops at --frame
    fr = a.frame
    tiles = [("input (jittered)", fit(img("%s_f%03d_3d.png" % (a.setp, fr)), outshape, False)), ("reference MSAA 8x", img("%s_f%03d_3d.png" % (a.refp, fr))),
             ("FSR, no mask", img("%s/%s_%04d.png" % (a.dno, a.name, fr))), ("FSR, mask", img("%s/%s_%04d.png" % (a.dyes, a.name, fr)))]
    ref = tiles[1][1]
    tiles.append(("|no mask - ref| x4", np.clip(np.abs(tiles[2][1] - ref) * 4, 0, 255)))
    tiles.append(("|mask - ref| x4", np.clip(np.abs(tiles[3][1] - ref) * 4, 0, 255)))
    tiles.append(("mask", np.repeat(mask[:, :, None], 3, axis=2)))
    H, W = mask.shape
    for k, c in enumerate(comps):
        cy, cx = int(c[2]), int(c[3])
        b = a.box
        x0 = min(max(cx - b // 2, 0), W - b)
        y0 = min(max(cy - b // 2, 0), H - b)
        s = a.scale
        sheet = Image.new("RGB", (len(tiles) * (b * s + 8), b * s + 24), (32, 32, 32))
        d = ImageDraw.Draw(sheet)
        for i, (label, im) in enumerate(tiles):
            t = Image.fromarray(im[y0:y0 + b, x0:x0 + b].astype(np.uint8)).resize((b * s, b * s), Image.NEAREST)
            sheet.paste(t, (i * (b * s + 8), 24))
            d.text((i * (b * s + 8) + 4, 4), label, fill=(255, 255, 255))
        path = "%s_plume%d.png" % (a.out, k)
        sheet.save(path)
        print("crop %s: box x %d..%d y %d..%d (centroid %d,%d)" % (path, x0, x0 + b, y0, y0 + b, cx, cy))


if __name__ == "__main__":
    main()
