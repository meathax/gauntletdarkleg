"""Measure the baked light of the 63 gameplay snapshots and write the per-realm table of runtime/scene_render/scene_relight.h.

usage: measure_baked.py WORKDIR --exe gdl_scene_render.exe [--table] [--json OUT.json] [--keep]

Each snapshot is rendered with GDL_SCENE_LIGHTING_MOOD_DEBUG=1 (r = baked level, g = surface class code, b = luma of the
light-map texel / ambient share of a game-lit surface), one sample per pixel, no DAC table, no particles. Per snapshot and per
realm (all pixels of its snapshots together, so the numbers are screen-weighted): the share of each surface class and the
percentiles of its baked level. --table rewrites the block between @@BAKED_BEGIN and @@BAKED_END in scene_relight.h.
"""
import argparse, json, pathlib, re, sys
import numpy as np
from PIL import Image

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import render_moods as rm

CODES = {"lm": 51, "lit": 102, "pre": 153, "flat": 204, "keep": 230, "back": 255}
NAMES = ["test", "castle", "mountain", "desert", "forest", "temple", "underworld", "town", "battlefield", "ice", "dream", "sky", "secret"]


def classes(img):
    a = np.asarray(img.convert("RGB")).astype(np.int32)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    out = {}
    for name, code in CODES.items():
        m = np.abs(g - code) <= 2
        out[name] = (r[m] / 255.0, b[m] / 255.0)
    return out, int((g > 20).sum())


def pct(x, q):
    return float(np.percentile(x, q)) if len(x) else 0.0


def stats(cls, total):
    s = {}
    for name, (lvl, extra) in cls.items():
        s[name] = {"share": len(lvl) / max(total, 1), "p05": pct(lvl, 5), "p25": pct(lvl, 25), "p50": pct(lvl, 50), "p75": pct(lvl, 75),
                   "p95": pct(lvl, 95), "p99": pct(lvl, 99), "mean": float(lvl.mean()) if len(lvl) else 0.0,
                   "extra50": pct(extra, 50)}
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--exe", required=True); ap.add_argument("--table", action="store_true")
    ap.add_argument("--json", default=""); ap.add_argument("--keep", action="store_true"); ap.add_argument("--size", default="800x450")
    a = ap.parse_args()
    work = pathlib.Path(a.work)
    caps = rm.captures()
    rm.run(work, a.exe, list(caps), a.size, "_baked", {"GDL_SCENE_LIGHTING_MOOD_DEBUG": "1"}, msaa=1,
           args=["--no-gamma", "--no-particles"], quiet=True)
    per_snap, pools, totals = {}, {}, {}
    for slug, c in caps.items():
        img = Image.open(work / (slug + "_baked.png"))
        cls, total = classes(img)
        per_snap[slug] = stats(cls, total)
        realm = c["id"] >> 8
        totals[realm] = totals.get(realm, 0) + total
        for name, (lvl, extra) in cls.items():
            p = pools.setdefault(realm, {}).setdefault(name, [[], []])
            p[0].append(lvl); p[1].append(extra)
        if not a.keep:
            (work / (slug + "_baked.png")).unlink()
    realms = {}
    for realm, cl in sorted(pools.items()):
        realms[realm] = stats({n: (np.concatenate(v[0]), np.concatenate(v[1])) for n, v in cl.items()}, totals[realm])
    print(f"{'realm':12s} {'lm%':>5s} {'lm50':>5s} {'lm95':>5s} {'lm05':>5s} | {'pre%':>5s} {'pre50':>5s} {'pre95':>5s} | {'flat%':>5s} {'keep%':>5s} {'back%':>5s} | {'lit%':>5s} {'sh50':>5s} {'amb':>5s}")
    for realm, s in realms.items():
        print(f"{NAMES[realm]:12s} {s['lm']['share']*100:5.1f} {s['lm']['p50']:5.2f} {s['lm']['p95']:5.2f} {s['lm']['p05']:5.2f} | "
              f"{s['pre']['share']*100:5.1f} {s['pre']['p50']:5.2f} {s['pre']['p95']:5.2f} | {s['flat']['share']*100:5.1f} {s['keep']['share']*100:5.1f} "
              f"{s['back']['share']*100:5.1f} | {s['lit']['share']*100:5.1f} {s['lit']['p50']:5.2f} {s['lit']['extra50']:5.2f}")
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"realms": {NAMES[k]: v for k, v in realms.items()}, "snapshots": per_snap}, indent=1))
    if a.table:
        rows = []
        for realm in range(13):
            s = realms.get(realm)
            if not s:
                rows.append("    {0.00f, 0.60f, 0.95f, 0.00f, 0.70f, 1.00f, 0.00f, 0.00f, 0.50f},   // " + NAMES[realm] + " (not measured)")
                continue
            lm, pre = s["lm"], s["pre"]
            # a class that covers almost nothing has no meaningful percentiles: fall back to the other baked class
            lm50, lm95 = (lm["p50"], lm["p95"]) if lm["share"] > 0.02 else (pre["p50"], pre["p95"])
            pr50, pr95 = (pre["p50"], pre["p95"]) if pre["share"] > 0.02 else (lm50, lm95)
            rows.append(f"    {{{lm['share']:.2f}f, {lm50:.3f}f, {lm95:.3f}f, {pre['share']:.2f}f, {pr50:.3f}f, {pr95:.3f}f, {s['flat']['share']:.2f}f, "
                        f"{s['lit']['share']:.3f}f, {s['lit']['extra50']:.2f}f}},   // {NAMES[realm]}")
        hdr = pathlib.Path(__file__).resolve().parents[2] / "runtime/scene_render/scene_relight.h"
        t = hdr.read_text(encoding="utf-8")
        block = "// @@BAKED_BEGIN\ninline constexpr Baked kBaked[kRealms] = {\n" + "\n".join(rows) + "\n};\n// @@BAKED_END"
        t2 = re.sub(r"// @@BAKED_BEGIN.*?// @@BAKED_END", lambda m: block, t, flags=re.S)
        lrows = []
        for slug, c in sorted(caps.items(), key=lambda kv: kv[1]["id"]):
            s = per_snap[slug]
            lrows.append(f"    {{0x{c['id']:03X}u, {s['lm']['share']:.2f}f, {s['lm']['p50']:.3f}f, {s['pre']['share']:.2f}f, {s['pre']['p50']:.3f}f, {s['keep']['share']:.2f}f}},   // {slug}")
        lblock = "// @@LEVELS_BEGIN\ninline constexpr Level kLevels[] = {\n" + "\n".join(lrows) + "\n};\n// @@LEVELS_END"
        t2 = re.sub(r"// @@LEVELS_BEGIN.*?// @@LEVELS_END", lambda m: lblock, t2, flags=re.S)
        hdr.write_text(t2, encoding="utf-8", newline="\n")
        print("wrote the table into", hdr)


if __name__ == "__main__":
    main()
