#!/usr/bin/env python3
"""Finds transition anomalies in a GDL_PRESENT_DUMP file (see capture_transitions.py).

Per distinct presented picture: mean level, change against the picture before. Reported:
  pop     a picture that differs from both neighbours while the neighbours agree (one-frame flash,
          stale/garbage frame, wrong-layer flash); also per 8x8-cell region
  black   a (near) black picture between two non-black ones / white likewise
  cut     a hard change (mean abs difference over CUT) with its neighbours, for review
  gap     no new picture for over GAP ms (load hitch), with the log event before it
Each finding gets a strip PNG (before | picture | after) in OUT/strips/.

Usage: python -I tools/transitions/frame_audit.py RUN_FOLDER [--from S] [--to S] [--strips N]
"""
import argparse, bisect, pathlib, struct, sys
import numpy as np

HEAD = struct.Struct("<4sIdIIBBHHQ")


def read(path):
    data = path.read_bytes()
    off, recs, prev = 0, [], None
    while off + HEAD.size <= len(data):
        magic, index, t, state, field, fresh, repeat, w, h, seq = HEAD.unpack_from(data, off)
        if magic != b"GDLF": raise SystemExit(f"bad record at {off}")
        off += HEAD.size
        if repeat:
            img = prev
        else:
            n = w * h * 3
            if off + n > len(data): break
            img = np.frombuffer(data, np.uint8, n, off).reshape(h, w, 3)
            off += n
        recs.append(dict(index=index, t=t, state=state, field=field, fresh=fresh, repeat=repeat, img=img))
        prev = img
    return recs


def load_log(folder):
    events = []
    for line in (folder / "run.log").read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("#"): continue
        t, _, text = line.partition(" ")
        try: events.append((float(t), text))
        except ValueError: pass
    return events


def context(events, times, t):
    k = bisect.bisect_right(times, t) - 1
    for j in range(k, max(-1, k - 400), -1):
        txt = events[j][1]
        if txt.startswith(("Front end", "Movie", "movie", "Title", "title", "Select", "select", "Level", "level", "Scene", "PC menu", "Pause")):
            return f"{t - events[j][0]:+.2f}s after '{txt[:90]}'"
    return "-"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--from", dest="t_from", type=float, default=0)
    ap.add_argument("--to", type=float, default=1e9)
    ap.add_argument("--strips", type=int, default=60)
    ap.add_argument("--gap", type=float, default=120.0)
    ap.add_argument("--cut", type=float, default=40.0)
    args = ap.parse_args()
    folder = pathlib.Path(args.folder)
    recs = read(folder / "frames.bin")
    events = load_log(folder)
    times = [e[0] for e in events]
    t_first = recs[0]["t"] if recs else 0
    pics = [r for r in recs if not r["repeat"] and args.t_from <= r["t"] - t_first <= args.to]
    out = []
    strips = folder / "strips"
    strips.mkdir(exist_ok=True)
    from PIL import Image
    nstrip = 0

    def strip(name, a, b, c):
        nonlocal nstrip
        if nstrip >= args.strips: return ""
        nstrip += 1
        p = strips / f"{nstrip:03d}_{name}.png"
        Image.fromarray(np.concatenate([a, np.full((a.shape[0], 2, 3), 255, np.uint8), b, np.full((a.shape[0], 2, 3), 255, np.uint8), c], 1)).save(p)
        return p.name

    f32 = [p["img"].astype(np.int16) for p in pics]
    mean = [float(x.mean()) for x in f32]
    def mad(a, b): return float(np.abs(a - b).mean()) if a.shape == b.shape else 255.0
    d = [0.0] + [mad(f32[i - 1], f32[i]) for i in range(1, len(f32))]
    rel = lambda t: t - t_first
    for i in range(1, len(pics) - 1):
        a, b, c = f32[i - 1], f32[i], f32[i + 1]
        if a.shape != b.shape or b.shape != c.shape: continue
        ac, ab, bc = mad(a, c), d[i], d[i + 1]
        t = pics[i]["t"]
        if ab > 6 and bc > 6 and ac < 0.35 * min(ab, bc):
            out.append((t, "pop", f"frame {pics[i]['index']} differs {ab:.1f}/{bc:.1f} from neighbours that differ {ac:.1f}; level {mean[i-1]:.0f}/{mean[i]:.0f}/{mean[i+1]:.0f}", strip("pop", pics[i-1]["img"], pics[i]["img"], pics[i+1]["img"])))
            continue
        # region pop: 8x8 cells changed vs both neighbours, neighbours similar there
        h, w = b.shape[0] // 8 * 8, b.shape[1] // 8 * 8
        def cells(x, y): return np.abs(x[:h, :w] - y[:h, :w]).reshape(h // 8, 8, w // 8, 8, 3).mean(axis=(1, 3, 4))
        cab, cbc, cac = cells(a, b), cells(b, c), cells(a, c)
        mask = (cab > 30) & (cbc > 30) & (cac < 8)
        if mask.sum() >= 2:
            out.append((t, "region-pop", f"frame {pics[i]['index']}: {int(mask.sum())} cells flash for one picture", strip("region", pics[i-1]["img"], pics[i]["img"], pics[i+1]["img"])))
            continue
        if mean[i] < 3 and mean[i - 1] > 12 and mean[i + 1] > 12:
            out.append((t, "black", f"frame {pics[i]['index']} black between {mean[i-1]:.0f} and {mean[i+1]:.0f}", strip("black", pics[i-1]["img"], pics[i]["img"], pics[i+1]["img"])))
        elif mean[i] > 240 and mean[i - 1] < 200 and mean[i + 1] < 200:
            out.append((t, "white", f"frame {pics[i]['index']} white", strip("white", pics[i-1]["img"], pics[i]["img"], pics[i+1]["img"])))
    for i in range(1, len(pics)):
        if d[i] > args.cut:
            out.append((pics[i]["t"], "cut", f"frame {pics[i]['index']} hard change {d[i]:.1f} level {mean[i-1]:.0f}->{mean[i]:.0f} state {pics[i-1]['state']:#x}->{pics[i]['state']:#x}",
                        strip("cut", pics[i-1]["img"], pics[i]["img"], pics[i+1]["img"] if i + 1 < len(pics) else pics[i]["img"])))
        gap = (pics[i]["t"] - pics[i - 1]["t"]) * 1000
        if gap > args.gap:
            out.append((pics[i - 1]["t"], "gap", f"{gap:.0f} ms without a new picture after frame {pics[i-1]['index']} (state {pics[i-1]['state']:#x}->{pics[i]['state']:#x}, change {d[i]:.1f})", ""))
    out.sort()
    lines = [f"{len(recs)} presents, {len(pics)} distinct pictures, {rel(recs[-1]['t']) if recs else 0:.1f} s"]
    for t, kind, text, png in out:
        lines.append(f"{rel(t):8.2f}s {kind:10s} {text} [{context(events, times, t)}] {png}")
    (folder / "audit.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    # level/change timeline for plotting
    with open(folder / "timeline.csv", "w") as f:
        f.write("t,index,state,mean,change\n")
        for p, m, dd in zip(pics, mean, d): f.write(f"{rel(p['t']):.4f},{p['index']},{p['state']:#x},{m:.2f},{dd:.2f}\n")
    print("\n".join(lines[:200]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
