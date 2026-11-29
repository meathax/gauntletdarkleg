#!/usr/bin/env python3
"""Image metrics for the upscaler harness output.

usage: py -3.14 tools/upscale/metrics.py REFERENCE.png IMAGE.png [IMAGE.png ...] [--crop x,y,w,h]

Prints PSNR (dB, RGB, 8-bit), mean absolute error, and an edge-sharpness figure
(mean gradient magnitude of the image divided by that of the reference; below 1
means softer than the reference, above 1 means aliasing or ringing).
Needs numpy and Pillow (system Python, not the toolchain Python).
"""
import sys
import numpy as np
from PIL import Image


def load(path, crop):
    im = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)
    if crop:
        x, y, w, h = crop
        im = im[y:y + h, x:x + w]
    return im


def grad(im):
    g = im.mean(axis=2)
    return float(np.abs(np.diff(g, axis=0)).mean() + np.abs(np.diff(g, axis=1)).mean())


def metrics(ref, im):
    d = im - ref
    mse = float((d * d).mean())
    psnr = 99.0 if mse == 0 else 10.0 * np.log10(255.0 * 255.0 / mse)
    return psnr, float(np.abs(d).mean()), grad(im) / max(grad(ref), 1e-9)


def main():
    args = sys.argv[1:]
    crop = None
    if "--crop" in args:
        i = args.index("--crop")
        crop = [int(v) for v in args[i + 1].split(",")]
        del args[i:i + 2]
    ref = load(args[0], crop)
    for p in args[1:]:
        psnr, mae, sharp = metrics(ref, load(p, crop))
        print("%-48s PSNR %6.2f dB  MAE %5.2f  edge ratio %.3f" % (p.replace("\\", "/").split("/")[-1], psnr, mae, sharp))


if __name__ == "__main__":
    main()
