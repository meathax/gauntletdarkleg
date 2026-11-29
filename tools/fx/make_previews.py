#!/usr/bin/env python3
"""Tinted preview / style-compare sheets for assets/fx (build output only, not shipped).

python tools/fx/make_previews.py [--ref-dir <turbo_fx_survey dir>]
Writes build/agent_fxart/previews/*.jpg.  The style-compare sheet crops original effect
textures from the local survey contact sheet for side-by-side review only; nothing from the
original art is written into assets/.
"""
import argparse
import json
import os

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

# (rim_dark, rim, core) per element, sampled by eye from the survey sheets
PAL = {
    "fire": ((0.40, 0.03, 0.0), (1.0, 0.38, 0.03), (1.0, 0.86, 0.35)),
    "ice": ((0.03, 0.10, 0.40), (0.30, 0.62, 1.0), (0.82, 0.95, 1.0)),
    "holy": ((0.32, 0.20, 0.0), (1.0, 0.80, 0.25), (1.0, 1.0, 0.82)),
    "arcane": ((0.30, 0.12, 0.0), (0.95, 0.62, 0.10), (1.0, 0.92, 0.55)),
    "nature": ((0.05, 0.22, 0.02), (0.36, 0.80, 0.10), (0.90, 1.0, 0.50)),
    "earth": ((0.30, 0.06, 0.0), (0.95, 0.42, 0.05), (1.0, 0.78, 0.42)),
    "steel": ((0.05, 0.08, 0.22), (0.55, 0.70, 1.0), (0.95, 0.97, 1.0)),
    "venom": ((0.05, 0.22, 0.0), (0.30, 0.90, 0.10), (0.85, 1.0, 0.60)),
    "electric": ((0.0, 0.16, 0.38), (0.20, 0.80, 1.0), (0.85, 1.0, 1.0)),
    "smoke": ((0.10, 0.09, 0.09), (0.42, 0.38, 0.36), (0.86, 0.83, 0.78)),
    "toon_red": ((0.4, 0.0, 0.05), (1.0, 0.25, 0.25), (1.0, 0.95, 0.9)),
    "toon_yel": ((0.4, 0.3, 0.0), (1.0, 0.85, 0.1), (1.0, 1.0, 0.9)),
    "toon_blu": ((0.0, 0.1, 0.4), (0.25, 0.55, 1.0), (0.9, 0.95, 1.0)),
    "toon_grn": ((0.0, 0.3, 0.05), (0.2, 0.9, 0.3), (0.9, 1.0, 0.9)),
    "toon_wht": ((0.3, 0.3, 0.3), (0.85, 0.85, 0.85), (1.0, 1.0, 1.0)),
}
DEFAULT_EL = {
    "flame_fb": "fire", "puff_fb": "smoke", "smoke_puff": "smoke", "arc": "electric", "cel_puff": "toon_wht",
    "comic_star": "toon_yel", "arc_burst": "electric", "ring": "holy", "soft_glow": "fire", "ember": "fire", "spark_streak": "fire",
    "flame_lick": "fire", "ice_shard": "ice", "feather": "holy", "light_mote": "holy", "star_twinkle": "holy",
    "glyph": "arcane", "leaf": "nature", "petal": "toon_red", "pollen": "nature", "rock_chip": "smoke",
    "lava_drip": "earth", "metal_glint": "steel", "steel_spark": "steel", "spore": "venom", "acid_drip": "venom",
    "confetti": "toon_red",
}
DECAL_EL = {"scorch": "fire", "frost_crystals": "ice", "glyph_ring": "arcane", "flattened_grass": "nature",
            "glowing_cracks": "earth", "metal_gouges": "steel", "acid_stain": "venom", "bam_star": "toon_yel",
            "impact_chip": "smoke", "magic_ring_fire": "fire", "magic_ring_electric": "electric",
            "magic_ring_light": "holy", "magic_ring_acid": "venom"}
TOON_CYCLE = ["toon_red", "toon_yel", "toon_blu", "toon_grn"]


def ramp(lum, pal):
    stops = [(0.0, (0, 0, 0)), (0.3, pal[0]), (0.6, pal[1]), (0.85, pal[2]), (1.0, (1, 1, 1))]
    out = np.zeros(lum.shape + (3,), np.float32)
    for (l0, c0), (l1, c1) in zip(stops, stops[1:]):
        m = (lum >= l0) & (lum <= l1)
        t = ((lum - l0) / (l1 - l0))[..., None]
        out = np.where(m[..., None], np.array(c0) * (1 - t) + np.array(c1) * t, out)
    return out


def cell_img(atlas, r, size):
    W = atlas.shape[0]
    x0, y0, x1, y1 = [int(round(v * W)) for v in r]
    return atlas[y0:y1, x0:x1]


def resize(a, n):
    im = Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8), "RGBA")
    return np.asarray(im.resize((n, n), Image.LANCZOS), np.float32) / 255


def shade_particle(tile, el, blend, intrinsic):
    a = tile[..., 3:4]
    lum = np.where(a > 1e-3, tile[..., :3] / np.maximum(a, 1e-3), 0)
    col = np.clip(lum, 0, 1) if intrinsic else ramp(np.clip(lum[..., 0], 0, 1), PAL[el])
    return col * a, a, blend


def composite(dst, col_p, a, blend, x, y):
    h, w = a.shape[:2]
    region = dst[y:y + h, x:x + w]
    if blend == "additive":
        region += col_p
    else:
        region[:] = col_p + (1 - a) * region
    np.clip(region, 0, 1, out=region)


def label(img, text, x, y):
    ImageDraw.Draw(img).text((x + 3, y + 2), text, fill=(235, 220, 90))


def save_jpg(arr, path, q=86):
    Image.fromarray((np.clip(arr, 0, 1) * 255).astype(np.uint8)).save(path, quality=q)


def particle_sheet(atlas, doc, bg, path, n=144, cols=12):
    entries = []
    for c in doc["particles"]["cells"]:
        rects = c.get("variants") or c["frames"]
        intr = set(c.get("intrinsic_colour", []))
        for k, r in enumerate(rects):
            el = DEFAULT_EL[c["name"]]
            if c["name"] in ("confetti", "petal"):
                el = TOON_CYCLE[k % 4]
            entries.append(("%s%d" % (c["name"], k), r, el, c["blend"], k in intr))
    rows = (len(entries) + cols - 1) // cols
    out = np.ones((rows * n, cols * n, 3), np.float32) * np.array(bg, np.float32)
    for i, (nm, r, el, bl, intr) in enumerate(entries):
        x, y = (i % cols) * n, (i // cols) * n
        t = resize(cell_img(atlas, r, n), n - 8)
        col, a, b = shade_particle(t, el, bl, intr)
        composite(out, col, a, b, x + 4, y + 4)
    img = Image.fromarray((out * 255).astype(np.uint8))
    for i, e in enumerate(entries):
        label(img, e[0], (i % cols) * n, (i // cols) * n)
    img.save(path, quality=84)


def element_sheet(atlas, doc, path, n=128):
    pick = ["ember", "flame_fb", "smoke_puff", "soft_glow", "ring", "arc", "spark_streak", "light_mote", "glyph"]
    els = ["fire", "ice", "holy", "arcane", "nature", "earth", "steel", "venom", "electric"]
    cmap = {c["name"]: c for c in doc["particles"]["cells"]}
    out = np.ones((len(els) * n, len(pick) * n, 3), np.float32) * 0.06
    for j, el in enumerate(els):
        for i, nm in enumerate(pick):
            c = cmap[nm]
            r = (c.get("variants") or c["frames"])[3 if nm == "flame_fb" else 0]
            t = resize(cell_img(atlas, r, n), n - 8)
            col, a, b = shade_particle(t, el, c["blend"], False)
            composite(out, col, a, b, i * n + 4, j * n + 4)
    img = Image.fromarray((out * 255).astype(np.uint8))
    for j, el in enumerate(els):
        label(img, el, 0, j * n + n - 14)
    img.save(path, quality=84)


def ground(h, w, seed=3):
    rng = np.random.RandomState(seed)
    from scipy import ndimage
    g = ndimage.zoom(rng.rand(h // 32 + 2, w // 32 + 2), 32, order=3)[:h, :w]
    f = ndimage.zoom(rng.rand(h // 6 + 2, w // 6 + 2), 6, order=1)[:h, :w]
    tiles = ((np.arange(w)[None, :] % 128 < 3) | (np.arange(h)[:, None] % 128 < 3))
    v = 0.30 + 0.12 * g + 0.06 * f - 0.1 * tiles
    return np.stack([v * 1.0, v * 0.95, v * 0.85], -1).astype(np.float32)


def decal_sheet(datlas, doc, path, n=320, cols=4):
    entries = []
    for c in doc["decals"]["cells"]:
        for k, r in enumerate(c["variants"]):
            entries.append(("%s%d" % (c["name"], k), r, DECAL_EL[c["name"]]))
    rows = (len(entries) + cols - 1) // cols
    out = ground(rows * n, cols * n)
    for i, (nm, r, el) in enumerate(entries):
        x, y = (i % cols) * n, (i // cols) * n
        t = resize(cell_img(datlas, r, n), n - 16)
        R, G, B, A = [t[..., k:k + 1] for k in range(4)]
        tint = np.array(PAL[el][1], np.float32)
        alb = (1 - B) * R + B * R * tint * 1.6
        region = out[y + 8:y + n - 8, x + 8:x + n - 8]
        region[:] = region * (1 - A) + np.clip(alb, 0, 1) * region.mean(-1, keepdims=True) * 2.2 * A
        region += G * A * ramp(np.clip(0.55 + 0.45 * G[..., 0], 0, 1), PAL[el]) * 1.2
        np.clip(region, 0, 1, out=region)
    img = Image.fromarray((out * 255).astype(np.uint8))
    for i, e in enumerate(entries):
        label(img, e[0], (i % cols) * n, (i // cols) * n)
    img.save(path, quality=84)


def style_compare(atlas, doc, ref_dir, path):
    ref = Image.open(os.path.join(ref_dir, "weapons.jpg")).convert("RGB")
    cw = ref.width / 16
    # (original weapons.jpg cell index, our cell, variant/frame, element)
    pairs = [(98, "ember", 0, "fire"), (7, "arc_burst", 0, "electric"), (21, "arc", 3, "electric"),
             (110, "smoke_puff", 1, "holy"), (130, "puff_fb", 3, "venom"), (54, "ember", 2, "toon_red"),
             (233, "puff_fb", 1, "fire"), (236, "puff_fb", 2, "fire"), (253, "flame_fb", 3, "fire"),
             (258, "flame_lick", 1, "fire"), (206, "soft_glow", 0, "holy"), (75, "smoke_puff", 3, "ice")]
    n = 136
    cmap = {c["name"]: c for c in doc["particles"]["cells"]}
    W = len(pairs) * n
    out = np.zeros((n * 2 + 72 * 2 + 40, W, 3), np.float32) + 0.03
    for i, (idx, nm, k, el) in enumerate(pairs):
        cx, cy = int((idx % 16) * 68), int((idx // 16) * 80)  # sheet cells are 68x80 (64px image + label)
        o = ref.crop((cx + 2, cy + 2, cx + 66, cy + 62))
        big = np.asarray(o.resize((n - 8, int((n - 8) * 60 / 64)), Image.BICUBIC), np.float32) / 255
        small = np.asarray(o.resize((64, 50), Image.BICUBIC), np.float32) / 255
        out[20 + 4:20 + 4 + big.shape[0], i * n + 4:i * n + 4 + big.shape[1]] = big
        out[20 + n + 20:20 + n + 20 + 50, i * n + 36:i * n + 100] = small
        c = cmap[nm]
        r = (c.get("variants") or c["frames"])[k]
        t = resize(cell_img(atlas, r, n), n - 8)
        col, a, b = shade_particle(t, el, c["blend"], False)
        y2 = 20 + n + 20 + 72
        composite(out, col, a, b, i * n + 4, y2)
        ts = resize(cell_img(atlas, r, 64), 64)
        col, a, b = shade_particle(ts, el, c["blend"], False)
        composite(out, col, a, b, i * n + 36, y2 + n + 4)
    img = Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8))
    d = ImageDraw.Draw(img)
    d.text((4, 4), "ORIGINAL 1999 (weapons set, large + native-ish size)", fill=(255, 255, 120))
    d.text((4, 20 + n + 20 + 72 - 16), "NEW assets/fx/particles.png tinted with sampled palettes (large + 64px)", fill=(120, 255, 255))
    img.save(path, quality=86)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref-dir", default=os.path.join(os.path.dirname(ROOT), "GDL DECOMP", "build", "turbo_fx_survey"))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "agent_fxart", "previews"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    fx = os.path.join(ROOT, "assets", "fx")
    doc = json.load(open(os.path.join(fx, "atlas.json")))
    pat = np.asarray(Image.open(os.path.join(fx, "particles.png")), np.float32) / 255
    dat = np.asarray(Image.open(os.path.join(fx, "decals.png")), np.float32) / 255
    particle_sheet(pat, doc, (0.05, 0.05, 0.07), os.path.join(a.out, "particles_tinted_on_dark.jpg"))
    particle_sheet(pat, doc, (0.38, 0.38, 0.38), os.path.join(a.out, "particles_tinted_on_midgrey.jpg"))
    element_sheet(pat, doc, os.path.join(a.out, "particles_by_element_palette.jpg"))
    decal_sheet(dat, doc, os.path.join(a.out, "decals_on_stone_floor.jpg"))
    if os.path.isdir(a.ref_dir):
        style_compare(pat, doc, a.ref_dir, os.path.join(a.out, "style_compare.jpg"))
    for f in sorted(os.listdir(a.out)):
        print(f, os.path.getsize(os.path.join(a.out, f)))


if __name__ == "__main__":
    main()
