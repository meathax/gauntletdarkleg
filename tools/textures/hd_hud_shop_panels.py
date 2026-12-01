"""New HUD panel surface for the tall tally/shop columns (the end-of-mission page).

The tally/shop page (game state 0x4011) draws four 128 x 256 column textures over the bottom HUD
(`/shop#1,2,7,8`: e3e9..., cfb7..., 4d12..., c58d...) over four 128 x 64 empty-slot bases. Their interiors
were the arcade's moonlit castle paintings, upscaled and later img2img-refined: the last panels on the page
still in the old painted style, while the tabs under them already use the new HUD surface (the shared slate
material of `hd_select_finish`, tinted per player slot).

This module puts the same surface in the columns and their bases: the silver frame, skull crest, grille and
ornaments stay pixel-exact (metal mask from `hd_hud_tally.frame_metal` plus the crest key), the interior
becomes the slot's slate background, feathered into the metal so the join has no step.

Output: the slate panel, computed by apply() from the pack's own in-progress image (no build/ or hd_hud/ state).
The CLI rebuilds panels from the installed hd_hud art into build/hdhud/shop_panels (preview only).

    python -I tools/textures/hd_hud_shop_panels.py             # build all
    python -I tools/textures/hd_hud_shop_panels.py --install   # ... and copy into hd_hud/
    python -I tools/textures/hd_hud_shop_panels.py --install --test   # solid tints, to read each key's slot
"""
import argparse
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_tally as T
import hd_select_finish as SF

OUT = ROOT / 'build/hdhud/shop_panels'
PACK = ROOT / 'hd_hud'

# texture key -> player slot (0 yellow/P1 at x 0, 1 blue/P2 at x 112, 2 red/P3 at x 288, 3 green/P4 at x 400)
# Measured on a solid-tint test render (GDL_HUD_TEXTURE_DIR=hd_hud, shop page): the game draws the tall columns
# c58d, e3e9, [centre], 4d12, cfb7 left to right and the four empty-slot bases 200fa, eeeab, [centre], 3f308, af085.
COLS = {
    'c58d2edc92b0a371': 0,
    'e3e99a5f3a13e834': 1,
    '4d129fdb77cdac17': 2,
    'cfb72d1a89fdbcfd': 3,
}
BASES = {
    '200fae6bd3346c02': 0,
    'eeeab22eeb74ad31': 1,
    '3f3082a56bc2bf02': 2,
    'af0856d9c7201bb9': 3,
}
SLOT_COLOUR = [colour for _, (_, colour) in sorted(SF.TAB_PALETTE.items(), key=lambda kv: kv[1][0])]
TEST_COLOUR = [(210, 30, 30), (30, 200, 30), (40, 60, 220), (220, 210, 30)]


def crest_key(rgba):
    """The skull crest and its wings in the top 32 texels: 1 on the silver (unsaturated) art, 0 on the violet sky."""
    h, w = rgba.shape[:2]
    if h < 512 or w > 700:                      # tall columns only (the bases have no crest)
        return np.zeros((h, w), np.float32)
    scale = h // 256
    rgb = rgba[..., :3].astype(np.float32)
    mx, mn = rgb.max(2), rgb.min(2)
    sat = (mx - mn) / np.maximum(mx, 1)
    k = np.clip((0.45 - sat) / 0.25, 0, 1)      # silver/steel 1, violet night sky 0
    m = np.zeros((h, w), np.float32)
    m[:int(32 * scale)] = k[:int(32 * scale)]
    blur = ImageFilter.GaussianBlur(max(1, round(0.8 * scale)))
    m = np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(blur), np.float32) / 255.0
    return np.clip(m * 1.25, 0, 1)


def keep_mask(rgba):
    """1 where the panel's own art stays: the silver frame, skull crest and grille."""
    return np.clip(np.maximum(T.frame_metal(rgba), crest_key(rgba)), 0, 1)


def slot_background(slot, width, height, colours):
    """The tab's slate surface at the panel's size (same material, tint and light as hd_select_finish)."""
    colour = colours[slot]
    material = SF.slate()
    crop = 420 if height >= width else material.width - 1
    left = (material.width - crop) * slot // 3
    grain = np.asarray(material.crop((left, 0, left + crop, material.height))
                       .resize((width, height), Image.Resampling.LANCZOS), dtype=np.float32)
    dark, middle, bright = np.percentile(grain, (8, 50, 92))
    contrast = 38.0 / max(12.0, bright - dark)
    grain = np.clip((grain - middle) * contrast, -23, 38)
    x = np.linspace(-1, 1, width, dtype=np.float32)[None, :]
    y = np.linspace(-1, 1, height, dtype=np.float32)[:, None]
    light = np.maximum(0, 1 - x * x - y * y * 0.7)
    return np.array(colour, dtype=np.float32) * (0.62 + 0.38 * light[..., None]) + grain[..., None]


def panel(key, src, colours=None):
    """The slate panel for `key`, computed from the pack's in-progress RGBA image `src`."""
    slot = COLS.get(key, BASES.get(key))
    h, w = src.shape[:2]
    keep = keep_mask(src)
    bg = slot_background(slot, w, h, colours or SLOT_COLOUR)
    rgb = src[..., :3].astype(np.float32) * keep[..., None] + bg * (1 - keep[..., None])
    return np.dstack([np.clip(rgb, 0, 255).round(), src[..., 3]]).astype(np.uint8)


def build(key, slot, colours):
    """CLI: build from the installed hd_hud art (--test uses solid tints)."""
    src = np.asarray(Image.open(PACK / f'{key}.png').convert('RGBA'))
    OUT.mkdir(parents=True, exist_ok=True)
    Image.fromarray(panel(key, src, colours), 'RGBA').save(OUT / f'{key}.png', optimize=True)
    print('panel', key, 'slot', slot)


def apply(key, out8):
    """Pack hook: the slate panel is computed from the pack's own in-progress image (no build/ or hd_hud/ state)."""
    if key in COLS or key in BASES:
        return panel(key, np.asarray(out8))
    return out8


def install():
    keys = list(COLS) + list(BASES)
    idx = PACK / 'index.txt'
    rows = [l for l in idx.read_text().splitlines() if l.strip()]
    for k in keys:
        Image.open(OUT / f'{k}.png').save(PACK / f'{k}.png', optimize=True)
    have = {r.split()[0] for r in rows}
    for k in keys:
        if k not in have:
            rows.append(f'{k} png')
    idx.write_text('\n'.join(sorted(rows)) + '\n')
    print('installed', len(keys), 'into', PACK)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--install', action='store_true')
    ap.add_argument('--test', action='store_true')
    a = ap.parse_args()
    palette = TEST_COLOUR if a.test else SLOT_COLOUR
    for k, slot in COLS.items():
        build(k, slot, palette)
    for k, slot in BASES.items():
        build(k, slot, palette)
    if a.install:
        install()
