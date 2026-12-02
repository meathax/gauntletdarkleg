"""Lighting-mood evaluation of the combined look (mood + auto exposure + traced lights): renders, luminance tables, sheets.

usage: evalmood.py WORK render --exe EXE --variant NAME --mood dark [--configs off,rt,pt] [--slugs ...] [--env K=V ...]
       evalmood.py WORK classes --exe EXE [--slugs ...]
       evalmood.py WORK table --variants arcade,olddark,newdark [--configs off,rt,pt] [--json OUT]
       evalmood.py WORK sheet OUT_PREFIX --variants arcade,olddark,newdark --config rt [--per 8]

Every configuration has auto exposure on and the material model on (the bloom), as the presets do; the ray-traced ones add
the traced highlights, baked light sources, hero light (soft) and volumetric lighting high. WORK/<config>/<slug>_<variant>.png.
Luminance (display code 0..255, Rec.709 weights) over the 3D view (the hidden HUD strip, the bottom sixth, cut off):
mean, p10 / p50 / p90 of the scene surfaces (class view: not void, not sky), and from the class view the median of the actors
(code 0.4), of the props (0.6 / 0.8) and of a 12-pixel ring around the actors (their surroundings).
"""
import argparse, json, pathlib, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "relight"))
import render_moods as rm

SLUGS = ["castle-a1", "castle-a2", "castle-a4", "castle-a5", "mount-b2", "mount-b4", "desert-c1", "forest-d2", "forest-d3",
         "temple-e1", "hell-f1", "hell-f2", "town-g4", "town-g5", "battle-h2", "battle-h3", "ice-i2", "dream-j2", "sky-k3", "secret-s2"]
BASE = {"GDL_SCENE_AUTO_EXPOSURE": "1", "GDL_SCENE_MATERIALS": "1"}
RTX = {"GDL_SCENE_RT_SPECULAR": "1", "GDL_SCENE_BAKED_LIGHTS": "1", "GDL_SCENE_HERO_LIGHT": "soft", "GDL_SCENE_RT_VOLUMETRICS": "high"}
CONFIGS = {"off": ({}, 0), "rt": ({"GDL_SCENE_RT": "high", **RTX}, 32), "pt": ({"GDL_SCENE_RT": "high", "GDL_SCENE_PT": "high", **RTX}, 32)}
W = np.array([0.2126, 0.7152, 0.0722])


def luma(path):
    im = np.asarray(Image.open(path).convert("RGB")).astype(np.float64)
    return (im @ W)[: im.shape[0] * 5 // 6]


def masks(work, s):
    cls = np.asarray(Image.open(work / "classes" / f"{s}_cls.png").convert("RGB")).astype(np.int32)[..., 1]
    cls = cls[: cls.shape[0] * 5 // 6]
    er = lambda m: np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(3))) > 0
    actor = np.abs(cls - 102) <= 2
    prop = (np.abs(cls - 153) <= 2) | (np.abs(cls - 204) <= 2)
    keep = np.abs(cls - 230) <= 2
    ring = (np.asarray(Image.fromarray((actor * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(25))) > 0) & ~actor & (cls > 20)
    surf = er((cls > 20) & ~keep)
    # pools of traced light / surroundings away from every light: from the emitted-light view (GDL_SCENE_RT_VIEW=5) of the
    # ray-traced arcade picture with dark-mood surfaces (one fixed mask per snapshot, `pools` command)
    pool = away = np.zeros_like(surf)
    pe = work / "classes" / f"{s}_emit.png"
    if pe.exists():
        e = luma(pe)
        pool = surf & (e > 48) & ~actor & ~prop
        away = surf & (e < 6) & ~actor & ~prop
    return er(actor), er(prop), ring, surf, pool, away


def stats(y, m):
    actor, prop, ring, surf, pool, away = m
    med = lambda k: float(np.median(y[k])) if k.sum() > 30 else None
    s = y[surf] if surf.sum() > 100 else y.ravel()
    return {"mean": float(y.mean()), "p10": float(np.percentile(s, 10)), "p50": float(np.percentile(s, 50)),
            "p90": float(np.percentile(s, 90)), "actor": med(actor), "prop": med(prop), "ring": med(ring),
            "pool": med(pool) if pool.sum() > 200 else None, "away": med(away) if away.sum() > 200 else None,
            "away10": float(np.percentile(y[away], 10)) if away.sum() > 200 else None}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("cmd"); ap.add_argument("out", nargs="?")
    ap.add_argument("--exe"); ap.add_argument("--variant"); ap.add_argument("--mood", default="dark")
    ap.add_argument("--configs", default="off,rt,pt"); ap.add_argument("--config", default="rt")
    ap.add_argument("--slugs", default=",".join(SLUGS)); ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--variants", default="arcade,olddark,newdark"); ap.add_argument("--json", default="")
    ap.add_argument("--per", type=int, default=7); ap.add_argument("--size", default="800x450")
    a = ap.parse_args()
    work = pathlib.Path(a.work)
    slugs = [s for s in a.slugs.split(",") if s]
    if a.cmd == "classes":
        rm.run(work / "classes", a.exe, slugs, tag="_cls", env={"GDL_SCENE_LIGHTING_MOOD_DEBUG": "1"}, msaa=1,
               args=["--no-gamma", "--no-particles"], quiet=True, size=a.size)
    elif a.cmd == "pools":
        env, warm = CONFIGS["rt"]
        rm.run(work / "classes", a.exe, slugs, tag="_emit", env={**BASE, **env, "GDL_SCENE_LIGHTING_MOOD": "dark", "GDL_SCENE_RT_VIEW": "5"},
               warm=warm, msaa=1, quiet=True, size=a.size)
    elif a.cmd == "render":
        extra = dict(x.split("=", 1) for x in a.env)
        for c in a.configs.split(","):
            env, warm = CONFIGS[c]
            e = {**BASE, **env, **extra}
            if a.mood != "arcade":
                e["GDL_SCENE_LIGHTING_MOOD"] = a.mood
            rm.run(work / c, a.exe, slugs, tag=f"_{a.variant}", env=e, warm=warm, quiet=True, size=a.size)
            print("rendered", c, a.variant)
    elif a.cmd == "table":
        variants = a.variants.split(",")
        res = {}
        for c in a.configs.split(","):
            print(f"\n=== {c}: mean / p10 p50 p90 of scene surfaces / pools of traced light (P) and away from lights (W, w = its p10) / actors / props / ring around actors (display code 0..255)")
            print(f"{'snapshot':10s} " + " | ".join(f"{v:^49s}" for v in variants))
            for s in slugs:
                m = masks(work, s)
                row = {}
                for v in variants:
                    p = work / c / f"{s}_{v}.png"
                    if p.exists():
                        row[v] = stats(luma(p), m)
                res[f"{c}/{s}"] = row
                f = lambda x: "  -" if x is None else f"{x:3.0f}"
                print(f"{s:10s} " + " | ".join(
                    (f"{row[v]['mean']:3.0f} {f(row[v]['p10'])} {f(row[v]['p50'])} {f(row[v]['p90'])} P{f(row[v]['pool'])} W{f(row[v]['away'])} w{f(row[v]['away10'])} a{f(row[v]['actor'])} p{f(row[v]['prop'])} r{f(row[v]['ring'])}" if v in row else " " * 49)
                    for v in variants))
            for v in variants[1:]:
                r = lambda k: [res[f"{c}/{s}"][v][k] / max(res[f"{c}/{s}"][variants[0]][k], 1) for s in slugs
                               if v in res[f"{c}/{s}"] and res[f"{c}/{s}"][v][k] is not None and res[f"{c}/{s}"][variants[0]][k]]
                q = lambda k: (f"median {np.median(r(k)):.2f} min {min(r(k)):.2f} max {max(r(k)):.2f}") if r(k) else "n/a"
                print(f"  {v} / {variants[0]}: mean {q('mean')}; p10 {q('p10')}; p50 {q('p50')}; p90 {q('p90')}; pools {q('pool')}; away {q('away')}; actors {q('actor')}; props {q('prop')}; ring {q('ring')}")
        if a.json:
            pathlib.Path(a.json).write_text(json.dumps(res, indent=1))
    elif a.cmd == "sheet":
        variants = a.variants.split(",")
        for part in range(0, len(slugs), a.per):
            cells = []
            for s in slugs[part: part + a.per]:
                for v in variants:
                    p = work / a.config / f"{s}_{v}.png"
                    im = Image.open(p).convert("RGB") if p.exists() else Image.new("RGB", (800, 450))
                    im = im.crop((0, 0, im.width, im.height * 5 // 6))
                    im = im.resize((400, int(im.height * 400 / im.width)), Image.LANCZOS)
                    y = (np.asarray(im).astype(np.float64) @ W).mean()
                    d = ImageDraw.Draw(im)
                    label = f"{s} {a.config} {v}  mean {y:.0f}"
                    d.rectangle((0, 0, 6 * len(label) + 8, 13), fill=(0, 0, 0))
                    d.text((4, 1), label, fill=(255, 255, 0))
                    cells.append(im)
            h = cells[0].height
            sheet = Image.new("RGB", (400 * len(variants), h * (len(cells) // len(variants))))
            for i, im in enumerate(cells):
                sheet.paste(im, ((i % len(variants)) * 400, (i // len(variants)) * h))
            q = 88
            import io
            while True:
                buf = io.BytesIO(); sheet.save(buf, "JPEG", quality=q)
                if buf.tell() <= 390 * 1024 or q <= 40:
                    break
                q -= 4
            out = pathlib.Path(f"{a.out}_{part // a.per + 1}.jpg")
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(buf.getvalue())
            print(out, buf.tell() // 1024, "KB")


if __name__ == "__main__":
    main()
