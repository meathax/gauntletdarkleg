"""Whole-game art survey of the lighting (agent art-light, 2026-12-02): renders every gameplay snapshot at a preset, luminance
tables, per-realm contact sheets (arcade | main | this branch).

usage: survey.py WORK render --exe EXE --config high|medium|arcade --variant NAME [--slugs a,b] [--env K=V ...] [--jobs 2]
       survey.py WORK classes --exe EXE [--slugs ...]
       survey.py WORK table --config high --variants arcade,main,mine [--json OUT] [--slugs ...]
       survey.py WORK sheets OUT_DIR --config high --variants arcade,main,mine [--prefix NAME]

Configs follow the enhancement presets of runtime/settings.cpp as far as gdl_scene_render reads them:
  high:   lighting mood dark, auto exposure, baked light sources, hero light soft, living flames, highlights, weathering high,
          living fog high, sky ultra, RT High + RTGI medium, contact shadows high, PBR materials, enhancement mask of High
          (parallax relief left out: its shader variant takes FXC more than ten minutes cold, and it is not lighting)
  medium: mood moody, auto exposure, living flames, weathering low, living fog standard, sky enhanced, NO ray tracing, PBR
  arcade: everything off (the arcade picture)
WORK/<config>/<slug>_<variant>.png; WORK/classes/<slug>_cls.png (measurement view of the lighting mood: actor / prop masks).
"""
import argparse, concurrent.futures as cf, io, json, pathlib, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "relight"))
import render_moods as rm

COMMON = {"GDL_SCENE_MATERIALS": "1", "GDL_SCENE_PBR_TEXTURES": "2", "GDL_SCENE_TRANSPARENCY": "1", "GDL_SCENE_ENVIRONMENT": "1",
          "GDL_SCENE_CHARACTER_SHADING": "enhanced", "GDL_SCENE_PROPS": "1", "GDL_SCENE_AUTO_EXPOSURE": "on",
          "GDL_SCENE_LIVING_FLAMES": "on", "GDL_SCENE_RT_SPECULAR": "on"}
CONFIGS = {
    "high": ({**COMMON, "GDL_SCENE_LIGHTING_MOOD": "dark", "GDL_SCENE_BAKED_LIGHTS": "on", "GDL_SCENE_HERO_LIGHT": "soft",
              "GDL_SCENE_WEATHERING": "high", "GDL_SCENE_LIVING_FOG": "high", "GDL_SCENE_SKY": "2", "GDL_SCENE_RT": "high",
              "GDL_SCENE_RT_GI": "medium", "GDL_SCENE_RT_VOLUMETRICS": "low", "GDL_SCENE_CONTACT_SHADOWS": "high",
              "GDL_SCENE_MATERIAL_MAPS": "high", "GDL_SCENE_WATER_QUALITY": "enhanced",
              "GDL_SCENE_ENHANCEMENTS": "1979"}, 32),
    "medium": ({**COMMON, "GDL_SCENE_LIGHTING_MOOD": "moody", "GDL_SCENE_WEATHERING": "low", "GDL_SCENE_LIVING_FOG": "standard",
                "GDL_SCENE_SKY": "enhanced", "GDL_SCENE_CONTACT_SHADOWS": "low", "GDL_SCENE_WATER_QUALITY": "standard",
                "GDL_SCENE_ENHANCEMENTS": "1947"}, 0),
    "arcade": ({}, 0),
}
W = np.array([0.2126, 0.7152, 0.0722])
REALMS = ["castle", "mount", "desert", "forest", "temple", "hell", "town", "battle", "ice", "dream", "sky", "secret", "test"]


def all_slugs():
    return list(rm.captures())


def luma(path):
    im = np.asarray(Image.open(path).convert("RGB")).astype(np.float64)
    return (im @ W)[: im.shape[0] * 5 // 6]


def masks(work, s):
    p = work / "classes" / f"{s}_cls.png"
    if not p.exists():
        return None
    cls = np.asarray(Image.open(p).convert("RGB")).astype(np.int32)[..., 1]
    cls = cls[: cls.shape[0] * 5 // 6]
    er = lambda m: np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(3))) > 0
    actor = np.abs(cls - 102) <= 2
    prop = (np.abs(cls - 153) <= 2) | (np.abs(cls - 204) <= 2)
    keep = np.abs(cls - 230) <= 2
    ring = (np.asarray(Image.fromarray((actor * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(25))) > 0) & ~actor & (cls > 20)
    surf = er((cls > 20) & ~keep)
    return er(actor), er(prop), ring, surf


def stats(y, m):
    if m is None:
        return {"mean": float(y.mean()), "p10": float(np.percentile(y, 10)), "p50": float(np.percentile(y, 50)), "p90": float(np.percentile(y, 90))}
    actor, prop, ring, surf = m
    med = lambda k: float(np.median(y[k])) if k.sum() > 30 else None
    s = y[surf] if surf.sum() > 100 else y.ravel()
    return {"mean": float(y.mean()), "p10": float(np.percentile(s, 10)), "p50": float(np.percentile(s, 50)),
            "p90": float(np.percentile(s, 90)), "p99": float(np.percentile(s, 99)), "black": float((s < 8).mean()),
            "actor": med(actor), "prop": med(prop), "ring": med(ring)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("cmd"); ap.add_argument("out", nargs="?")
    ap.add_argument("--exe"); ap.add_argument("--variant", default="x"); ap.add_argument("--config", default="high")
    ap.add_argument("--slugs", default=""); ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--variants", default="arcade,main,mine"); ap.add_argument("--json", default="")
    ap.add_argument("--size", default="800x450"); ap.add_argument("--jobs", type=int, default=1); ap.add_argument("--prefix", default="")
    ap.add_argument("--warm", type=int, default=-1)
    a = ap.parse_args()
    work = pathlib.Path(a.work)
    slugs = [s for s in a.slugs.split(",") if s] or all_slugs()
    if a.cmd == "classes":
        rm.run(work / "classes", a.exe, slugs, tag="_cls", env={"GDL_SCENE_LIGHTING_MOOD_DEBUG": "1"}, msaa=1,
               args=["--no-gamma", "--no-particles"], quiet=True, size=a.size)
    elif a.cmd == "render":
        env, warm = CONFIGS[a.config]
        e = {**env, **dict(x.split("=", 1) for x in a.env)}
        if a.warm >= 0:
            warm = a.warm
        parts = [slugs[i::a.jobs] for i in range(a.jobs)]
        with cf.ThreadPoolExecutor(a.jobs) as ex:
            list(ex.map(lambda p: rm.run(work / a.config, a.exe, p, tag=f"_{a.variant}", env=e, warm=warm, quiet=True, size=a.size), parts))
        print("rendered", a.config, a.variant, len(slugs))
    elif a.cmd == "table":
        variants = a.variants.split(",")
        res = {}
        hdr = "mean p10 p50 p90 blk act prp rng"
        print(f"=== {a.config}: mean / p10 p50 p90 of scene surfaces / black share % / actor, prop, ring medians (0..255)")
        print(f"{'snapshot':10s} " + " | ".join(f"{v + ': ' + hdr:^40s}" for v in variants))
        f = lambda x: "  -" if x is None else f"{x:3.0f}"
        for s in slugs:
            m = masks(work, s)
            row = {}
            for v in variants:
                cfg, vv = v.split(":") if ":" in v else ("arcade" if v == "arcade" else a.config, v)
                p = work / cfg / f"{s}_{vv}.png"
                if p.exists():
                    row[v] = stats(luma(p), m)
            res[s] = row
            print(f"{s:10s} " + " | ".join(
                (f"{row[v]['mean']:4.0f} {f(row[v]['p10'])} {f(row[v]['p50'])} {f(row[v]['p90'])} {100 * row[v].get('black', 0):3.0f} {f(row[v].get('actor'))} {f(row[v].get('prop'))} {f(row[v].get('ring'))}" if v in row else " " * 40)
                for v in variants))
        if a.json:
            pathlib.Path(a.json).write_text(json.dumps(res, indent=1))
    elif a.cmd == "sheets":
        variants = a.variants.split(",")
        out = pathlib.Path(a.out)
        out.mkdir(parents=True, exist_ok=True)
        for realm in REALMS:
            rs = [s for s in slugs if s.split("-")[0] == realm]
            if not rs:
                continue
            for part in range(0, len(rs), 6):
                cells = []
                for s in rs[part: part + 6]:
                    for v in variants:
                        cfg, vv = v.split(":") if ":" in v else ("arcade" if v == "arcade" else a.config, v)
                        p = work / cfg / f"{s}_{vv}.png"
                        im = Image.open(p).convert("RGB") if p.exists() else Image.new("RGB", (800, 450))
                        im = im.crop((0, 0, im.width, im.height * 5 // 6))
                        im = im.resize((400, int(im.height * 400 / im.width)), Image.LANCZOS)
                        y = (np.asarray(im).astype(np.float64) @ W).mean()
                        d = ImageDraw.Draw(im)
                        label = f"{s} {v if ':' in v or v == 'arcade' else a.config + ' ' + v}  mean {y:.0f}"
                        d.rectangle((0, 0, 6 * len(label) + 8, 13), fill=(0, 0, 0))
                        d.text((4, 1), label, fill=(255, 255, 0))
                        cells.append(im)
                h = cells[0].height
                sheet = Image.new("RGB", (400 * len(variants), h * (len(cells) // len(variants))))
                for i, im in enumerate(cells):
                    sheet.paste(im, ((i % len(variants)) * 400, (i // len(variants)) * h))
                q = 88
                while True:
                    buf = io.BytesIO(); sheet.save(buf, "JPEG", quality=q)
                    if buf.tell() <= 390 * 1024 or q <= 40:
                        break
                    q -= 4
                name = f"{a.prefix}{realm}_{a.config}{'_' + str(part // 6 + 1) if len(rs) > 6 else ''}.jpg"
                (out / name).write_bytes(buf.getvalue())
                print(out / name, buf.tell() // 1024, "KB")


if __name__ == "__main__":
    main()
