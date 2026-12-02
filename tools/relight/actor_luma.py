"""Readability check of the lighting mood: luminance of the actors (characters, enemies) and of the props / pickups against
their surroundings, per snapshot and mood.

usage: actor_luma.py WORKDIR --exe EXE [--name off] [--env GDL_SCENE_RT=high ...] [--warm 32] [--slugs a,b] [--json OUT]

For every snapshot: the class view (GDL_SCENE_LIGHTING_MOOD_DEBUG, one sample per pixel) gives the mask of the game-lit actors
(code 0.4) and of the vertex-shaded props (codes 0.6 / 0.8); the picture is rendered arcade / moody / dark with the same camera.
Reported per mood: median luminance (0..255, display) of the actor pixels, of the props, of the ring of pixels around the
actors (their surroundings, 12 pixels wide), and the actor / surround ratio. A snapshot fails when its actors or props are
darker than --min (default 14) in a mood although they were above it in arcade, or lose more than --drop (default 0.6) of
their arcade luminance.
"""
import argparse, json, pathlib, sys
import numpy as np
from PIL import Image, ImageFilter

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import render_moods as rm

W = np.array([0.2126, 0.7152, 0.0722])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--exe", required=True); ap.add_argument("--name", default="off")
    ap.add_argument("--env", action="append", default=[]); ap.add_argument("--warm", type=int, default=0)
    ap.add_argument("--slugs", default=""); ap.add_argument("--json", default=""); ap.add_argument("--min", type=float, default=14.0)
    ap.add_argument("--drop", type=float, default=0.6); ap.add_argument("--moods", default="arcade,moody,dark")
    ap.add_argument("--skip-render", action="store_true")
    a = ap.parse_args()
    work = pathlib.Path(a.work)
    slugs = [s for s in a.slugs.split(",") if s] or list(rm.captures())
    moods = a.moods.split(",")
    env = dict(x.split("=", 1) for x in a.env)
    if not a.skip_render:
        rm.run(work, a.exe, slugs, tag="_cls", env={"GDL_SCENE_LIGHTING_MOOD_DEBUG": "1"}, msaa=1, args=["--no-gamma", "--no-particles"], quiet=True)
        for m in moods:
            e = dict(env)
            if m != "arcade":
                e["GDL_SCENE_LIGHTING_MOOD"] = m
            rm.run(work, a.exe, slugs, tag=f"_{a.name}_{m}", env=e, warm=a.warm, quiet=True)
    rows, fails = {}, []
    print(f"{'snapshot':11s} {'actor px':>8s} " + " ".join(f"{m[:6] + ' act':>10s} {'ring':>5s}" for m in moods) + "   " + " ".join(f"{m[:6] + ' prop':>11s}" for m in moods))
    for s in slugs:
        cls = np.asarray(Image.open(work / f"{s}_cls.png").convert("RGB")).astype(np.int32)[..., 1]
        actor = np.abs(cls - 102) <= 2
        prop = (np.abs(cls - 153) <= 2) | (np.abs(cls - 204) <= 2)
        # the pixel edge of a mask mixes with the background in the multisampled picture: erode by one pixel
        er = lambda m: np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(3))) > 0
        ring = (np.asarray(Image.fromarray((actor * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(25))) > 0) & ~actor & (cls > 20)
        actor_e, prop_e = er(actor), er(prop)
        row = {"actor_px": int(actor_e.sum()), "prop_px": int(prop_e.sum())}
        for m in moods:
            y = np.asarray(Image.open(work / f"{s}_{a.name}_{m}.png").convert("RGB")).astype(np.float64) @ W
            row[m] = {"actor": float(np.median(y[actor_e])) if actor_e.sum() > 30 else None,
                      "ring": float(np.median(y[ring])) if ring.sum() > 30 else None,
                      "prop": float(np.median(y[prop_e])) if prop_e.sum() > 30 else None}
        rows[s] = row
        f = lambda v: "    -" if v is None else f"{v:5.0f}"
        print(f"{s:11s} {row['actor_px']:8d} " + " ".join(f"{f(row[m]['actor']):>10s} {f(row[m]['ring'])}" for m in moods) + "   " + " ".join(f"{f(row[m]['prop']):>11s}" for m in moods))
        for m in moods[1:]:
            for kind in ("actor", "prop"):
                v0, v = row["arcade"][kind], row[m][kind]
                if v0 is None or v is None:
                    continue
                if (v < a.min <= v0) or (v0 > 1 and v < v0 * (1 - a.drop)):
                    fails.append((s, m, kind, round(v0, 1), round(v, 1)))
    for m in moods[1:]:
        ra = [rows[s][m]["actor"] / max(rows[s]["arcade"]["actor"], 1) for s in slugs if rows[s][m]["actor"] is not None and rows[s]["arcade"]["actor"]]
        rp = [rows[s][m]["prop"] / max(rows[s]["arcade"]["prop"], 1) for s in slugs if rows[s][m]["prop"] is not None and rows[s]["arcade"]["prop"]]
        rr = [rows[s][m]["ring"] / max(rows[s]["arcade"]["ring"], 1) for s in slugs if rows[s][m]["ring"] is not None and rows[s]["arcade"]["ring"]]
        q = lambda v: "n/a" if not v else f"median {np.median(v):.2f} min {min(v):.2f}"
        print(f"{m}: actors keep {q(ra)} of their arcade luminance; props {q(rp)}; surroundings {q(rr)}")
    print("FAILS:", fails if fails else "none")
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"rows": rows, "fails": fails}, indent=1))


if __name__ == "__main__":
    main()
