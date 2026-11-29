#!/usr/bin/env python3
"""Labelled crop sheets from tools/upscale/run_matrix.py output.

usage: py -3.14 tools/upscale/make_crops.py DIR OUT.png --box x,y,w,h --frame 119
           --configs ref,none,msaa4,... [--scale 3] [--cols 4] [--labels "a|b|c"]

Each tile is the same box of one configuration, magnified with nearest-neighbour
sampling so that individual output pixels stay visible. Needs Pillow.
"""
import argparse, os
from PIL import Image, ImageDraw, ImageFont


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("out")
    ap.add_argument("--box", required=True)
    ap.add_argument("--frame", type=int, default=119)
    ap.add_argument("--configs", required=True)
    ap.add_argument("--labels", default="")
    ap.add_argument("--scale", type=int, default=3)
    ap.add_argument("--cols", type=int, default=4)
    ap.add_argument("--suffix", default="full")
    a = ap.parse_args()
    x, y, w, h = [int(v) for v in a.box.split(",")]
    names = a.configs.split(",")
    labels = a.labels.split("|") if a.labels else names
    try:
        font = ImageFont.truetype("arial.ttf", 22)
    except OSError:
        font = ImageFont.load_default()
    tw, th = w * a.scale, h * a.scale
    rows = (len(names) + a.cols - 1) // a.cols
    sheet = Image.new("RGB", (a.cols * tw + (a.cols - 1) * 4, rows * (th + 30)), (24, 24, 24))
    d = ImageDraw.Draw(sheet)
    for i, n in enumerate(names):
        p = os.path.join(a.dir, "%s_%s_%04d.png" % (n, a.suffix, a.frame))
        im = Image.open(p).convert("RGB").crop((x, y, x + w, y + h)).resize((tw, th), Image.NEAREST)
        cx, cy = (i % a.cols) * (tw + 4), (i // a.cols) * (th + 30)
        sheet.paste(im, (cx, cy + 30))
        d.text((cx + 6, cy + 3), labels[i], fill=(235, 235, 235), font=font)
    sheet.save(a.out, optimize=True)
    print(a.out, sheet.size, os.path.getsize(a.out))


if __name__ == "__main__":
    main()
