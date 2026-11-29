#!/usr/bin/env python3
"""Check the temporal inputs of an exported frame sequence (docs/scene_render.md section 10)
without any upscaler: fetch the previous frame through the motion vectors and compare.

usage: py -3.14 tools/upscale/check_inputs.py PREFIX_tPREV PREFIX_tCUR

Prints the mean absolute colour difference (8-bit levels, 3D window only, pixels with
depth > 0) between the current frame and the previous frame
  a) at the same pixel (no vectors),
  b) fetched at pixel + motion (the documented convention: previous minus current),
  c) fetched at pixel - motion (wrong sign),
  d) as b plus the jitter difference with the documented sign,
  e) as b plus the jitter difference with the opposite sign.
b must be far below a and c; d must be below e if the jitter sign is as documented.
Needs numpy and Pillow.
"""
import json, sys
import numpy as np
from PIL import Image


def load(prefix):
    j = json.load(open(prefix + ".json"))
    w, h = j["width"], j["height"]
    col = np.asarray(Image.open(prefix + "_3d.png").convert("RGB"), dtype=np.float32)
    depth = np.fromfile(prefix + "_depth.f32", dtype=np.float32).reshape(h, w)
    mv = np.fromfile(prefix + "_motion.f32", dtype=np.float32).reshape(h, w, 2)
    return j, col, depth, mv


def bilinear(img, x, y):
    h, w = img.shape[:2]
    x = np.clip(x, 0, w - 1.001)
    y = np.clip(y, 0, h - 1.001)
    x0 = np.floor(x).astype(np.int32)
    y0 = np.floor(y).astype(np.int32)
    fx = (x - x0)[..., None]
    fy = (y - y0)[..., None]
    return (img[y0, x0] * (1 - fx) * (1 - fy) + img[y0, x0 + 1] * fx * (1 - fy) +
            img[y0 + 1, x0] * (1 - fx) * fy + img[y0 + 1, x0 + 1] * fx * fy)


def main():
    jp, cp, dp, _ = load(sys.argv[1])
    jc, cc, dc, mv = load(sys.argv[2])
    h, w = dc.shape
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    valid = dc > 0
    dj = np.array(jc["jitter_pixels"]) - np.array(jp["jitter_pixels"])

    def err(sx, sy):
        return float(np.abs(bilinear(cp, xs + sx, ys + sy) - cc).mean(axis=2)[valid].mean())

    print("jitter previous %s current %s" % (jp["jitter_pixels"], jc["jitter_pixels"]))
    print("a) same pixel                      %.3f" % err(0, 0))
    print("b) pixel + motion                  %.3f" % err(mv[..., 0], mv[..., 1]))
    print("c) pixel - motion                  %.3f" % err(-mv[..., 0], -mv[..., 1]))
    # the picture is shifted by +jitter, so the previous frame holds the same point at +motion - dj
    print("d) pixel + motion - (jc - jp)      %.3f" % err(mv[..., 0] - dj[0], mv[..., 1] - dj[1]))
    print("e) pixel + motion + (jc - jp)      %.3f" % err(mv[..., 0] + dj[0], mv[..., 1] + dj[1]))


if __name__ == "__main__":
    main()
