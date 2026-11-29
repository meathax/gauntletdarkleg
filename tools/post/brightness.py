#!/usr/bin/env python3
"""Compare the light output of a preset with the pass-through picture.

  python -I tools/post/brightness.py PASSTHROUGH.png PRESET.png [--grid 4]

Both PNGs must show the same frame at the same size (gdl_post_test output).
Prints, for the whole picture and for each cell of a grid, mean linear light
(gamma 2.2) of PRESET divided by PASSTHROUGH per channel. Values near 1 with
equal R/G/B mean the preset keeps brightness and colour balance.
"""
import argparse
from PIL import Image

LUT = [(i / 255) ** 2.2 for i in range(256)]


def light(im):
    h = im.histogram()
    n = im.width * im.height
    return [sum(h[c * 256 + i] * LUT[i] for i in range(256)) / n for c in range(3)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("reference")
    ap.add_argument("preset")
    ap.add_argument("--grid", type=int, default=4)
    a = ap.parse_args()
    ref = Image.open(a.reference).convert("RGB")
    out = Image.open(a.preset).convert("RGB")
    if ref.size != out.size:
        raise SystemExit(f"sizes differ: {ref.size} and {out.size}")
    box = ref.getbbox() or (0, 0, ref.width, ref.height)   # ignore black bars
    def ratio(b):
        r, o = light(ref.crop(b)), light(out.crop(b))
        return " ".join(f"{y / max(x, 1e-6):5.2f}" for x, y in zip(r, o))
    print("whole picture  R G B:", ratio(box))
    w, h = (box[2] - box[0]) // a.grid, (box[3] - box[1]) // a.grid
    for gy in range(a.grid):
        print("  ".join(ratio((box[0] + gx * w, box[1] + gy * h, box[0] + (gx + 1) * w, box[1] + (gy + 1) * h)) for gx in range(a.grid)))


if __name__ == "__main__":
    main()
