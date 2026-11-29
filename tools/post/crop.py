#!/usr/bin/env python3
"""Crop and/or reduce PNGs written by gdl_post_test for the documentation.

  python -I tools/post/crop.py IN.png OUT.png [--crop X,Y,W,H] [--scale F] [--max-bytes N]
"""
import argparse
import os
from PIL import Image


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src")
    ap.add_argument("dst")
    ap.add_argument("--crop")
    ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--max-bytes", type=int, default=2_500_000)
    a = ap.parse_args()
    im = Image.open(a.src).convert("RGB")
    if a.crop:
        x, y, w, h = (int(v) for v in a.crop.split(","))
        im = im.crop((x, y, x + w, y + h))
    if a.scale != 1.0:
        im = im.resize((round(im.width * a.scale), round(im.height * a.scale)), Image.LANCZOS)
    os.makedirs(os.path.dirname(os.path.abspath(a.dst)), exist_ok=True)
    im.save(a.dst, optimize=True)
    size = os.path.getsize(a.dst)
    print(f"{a.dst}: {im.width}x{im.height} {size} bytes" + (" OVER LIMIT" if size > a.max_bytes else ""))


if __name__ == "__main__":
    main()
