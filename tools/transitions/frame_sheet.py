#!/usr/bin/env python3
"""Contact sheet of the distinct presented pictures of a GDL_PRESENT_DUMP run between two times.

Usage: python -I tools/transitions/frame_sheet.py RUN_FOLDER FROM TO OUT.jpg [--cols 6] [--every 1] [--scale 1]
Times are seconds from the first present (as in audit.txt). Each tile is labelled time/state.
"""
import argparse, pathlib, sys
import numpy as np
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from frame_audit import read


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder"); ap.add_argument("t0", type=float); ap.add_argument("t1", type=float); ap.add_argument("out")
    ap.add_argument("--cols", type=int, default=6); ap.add_argument("--every", type=int, default=1); ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--all", action="store_true", help="also repeated presents")
    a = ap.parse_args()
    from PIL import Image, ImageDraw
    recs = read(pathlib.Path(a.folder) / "frames.bin")
    t_first = recs[0]["t"]
    sel = [r for r in recs if (a.all or not r["repeat"]) and a.t0 <= r["t"] - t_first <= a.t1][::a.every]
    if not sel: raise SystemExit("no frames")
    h, w = sel[0]["img"].shape[:2]
    tw, th = int(w * a.scale), int(h * a.scale)
    rows = (len(sel) + a.cols - 1) // a.cols
    sheet = Image.new("RGB", (a.cols * (tw + 2), rows * (th + 14)), (40, 0, 40))
    d = ImageDraw.Draw(sheet)
    for k, r in enumerate(sel):
        x, y = (k % a.cols) * (tw + 2), (k // a.cols) * (th + 14)
        sheet.paste(Image.fromarray(r["img"]).resize((tw, th)), (x, y + 14))
        d.text((x + 2, y + 1), f"{r['t'] - t_first:.3f} {r['state']:x} #{r['index']}{' R' if r['repeat'] else ''}", fill=(255, 255, 0))
    sheet.save(a.out, quality=80)
    print(f"{len(sel)} tiles -> {a.out}")


if __name__ == "__main__":
    main()
