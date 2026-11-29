#!/usr/bin/env python3
"""What a window shows around the Start Game lift: the dumped presenter pictures (GDL_PRESENT_DUMP) under the front
end's black curtain (front_end.cpp: kLift 0.45 s smoothstep from 1 to 0, starting at the logged lift).

The lift time is the log line "the black lifts" when present (new front end), else "the title lifts" (old one).
Reports, per presented picture during the lift, its state and how visible it is (1 - curtain), flags pictures of the
old screen (state of the last picture before the lift request) that are more than 3 percent visible, and writes a
contact sheet. Usage: python -I tools/transitions/curtain_view.py RUN_FOLDER OUT.jpg [--old-lift]
"""
import argparse, pathlib, sys
import numpy as np
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from frame_audit import read

K_LIFT = 0.45


def smooth(x): x = min(max(x, 0.0), 1.0); return x * x * (3 - 2 * x)


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("folder"); ap.add_argument("out"); ap.add_argument("--old-lift", action="store_true")
    a = ap.parse_args()
    folder = pathlib.Path(a.folder)
    log = [l.split(" ", 1) for l in (folder / "run.log").read_text(encoding="utf-8", errors="replace").splitlines() if not l.startswith("#")]
    request = next(float(t) for t, x in log if "the title lifts" in x)
    lifts = [float(t) for t, x in log if "the black lifts" in x]
    lift = request if (a.old_lift or not lifts) else lifts[0]
    recs = read(folder / "frames.bin")   # every present (a frozen picture is presented again and again)
    old = [r for r in recs if r["t"] <= request]
    old_state = old[-1]["state"] if old else None
    from PIL import Image, ImageDraw
    tiles, bad = [], 0
    for r in recs:
        if not (request - 0.05 <= r["t"] <= lift + K_LIFT + 0.1): continue
        vis = 1.0 - (1.0 if r["t"] < lift else 1.0 - smooth((r["t"] - lift) / K_LIFT))
        stale = r["state"] == old_state
        if stale and vis > 0.03: bad += 1
        tiles.append((r, vis, stale))
    print(f"lift request {request - recs[0]['t']:.3f} s, lift {lift - recs[0]['t']:.3f} s; presents of the old screen visible over 3%: {bad}")
    for r, vis, stale in tiles:
        if r["repeat"] and not (stale and vis > 0.03): continue
        print(f"  {r['t'] - recs[0]['t']:.3f} #{r['index']} state {r['state']:x} visible {vis:.2f}{'  OLD SCREEN' if stale and vis > 0.03 else ''}")
    tiles = tiles[:: max(1, len(tiles) // 24)][:24]
    h, w = tiles[0][0]["img"].shape[:2]; tw, th = w // 2, h // 2; cols = 6
    sheet = Image.new("RGB", (cols * (tw + 2), ((len(tiles) + cols - 1) // cols) * (th + 14)), (40, 0, 40)); d = ImageDraw.Draw(sheet)
    for k, (r, vis, stale) in enumerate(tiles):
        x, y = (k % cols) * (tw + 2), (k // cols) * (th + 14)
        img = (r["img"].astype(np.float32) * vis).astype(np.uint8)
        sheet.paste(Image.fromarray(img).resize((tw, th)), (x, y + 14))
        d.text((x + 2, y + 1), f"{r['t'] - recs[0]['t']:.2f} {r['state']:x} v{vis:.2f}", fill=(255, 80, 80) if stale and vis > 0.03 else (255, 255, 0))
    sheet.save(a.out, quality=80)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
