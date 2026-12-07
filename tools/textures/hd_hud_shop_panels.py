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


def bridge_side_rails(rgb, src):
    """Bridge the mid-column gap in the left/right vertical silver rails of tall shop columns.

    The original arcade column art dips dark along the middle of the vertical side rails (y ~ 150..210 texels),
    causing frame_metal() to drop the rail there and leave a gap in the silver border. Sample the clean rail
    cross-section above and below the gap and smoothly interpolate it across the straight shaft (y = 110..230 texels).
    """
    h, w = rgb.shape[:2]
    if h < 512 or w > 700:
        return rgb
    s = h // 256
    y_top0, y_top1 = 105 * s, 115 * s       # clean straight rail above the dip
    y_bot0, y_bot1 = 225 * s, 235 * s       # clean straight rail below the dip
    y0, y1 = 110 * s, 230 * s               # full bridged span
    fade = 10 * s                           # vertical blend into existing top/bottom rail

    t = np.linspace(0.0, 1.0, y1 - y0, dtype=np.float32)[:, None, None]
    v_blend = np.ones((y1 - y0, 1, 1), dtype=np.float32)
    ramp = np.linspace(0.0, 1.0, fade, dtype=np.float32)[:, None, None]
    ramp = ramp * ramp * (3.0 - 2.0 * ramp)
    v_blend[:fade] = ramp
    v_blend[-fade:] = ramp[::-1]

    out = rgb.copy()
    src_f = src[..., :3].astype(np.float32)
    # Left rail: x = 0..13*s/4 (active bar is 0..3.25 texels -> 0..13 px at 4x, feather over 12..14)
    # Right rail: x = 108.75..112 texels -> 435..448 px at 4x (feather over 434..436)
    lw = int(round(3.5 * s))
    rx0, rx1 = 112 * s - lw, 112 * s
    hx_l = np.ones((1, lw, 1), dtype=np.float32)
    hx_l[:, -2:, :] = np.array([0.65, 0.25], dtype=np.float32)[None, :, None]
    hx_r = hx_l[:, ::-1, :]

    for x0, x1, hx in ((0, lw, hx_l), (rx0, rx1, hx_r)):
        top_prof = np.median(src_f[y_top0:y_top1, x0:x1], axis=0, keepdims=True)
        bot_prof = np.median(src_f[y_bot0:y_bot1, x0:x1], axis=0, keepdims=True)
        rail = top_prof * (1.0 - t) + bot_prof * t
        m = v_blend * hx
        out[y0:y1, x0:x1] = out[y0:y1, x0:x1] * (1.0 - m) + rail * m
    return out


def castle_interior(rgba, slate, slot):
    """Replace exposed slate under the finished rails and crest, inside the 112-texel column."""
    height, width = rgba.shape[:2]
    used = width * 112 // 128
    with Image.open(ROOT / 'assets/hud_custom/shop/moonlit_castle.webp') as image:
        # Give the moon clearance from the crest and the wing sweeping down the right rail.
        x = np.linspace(0, 1, used)
        y = np.linspace(0, 1, height)
        u = np.interp(x, (0, 0.63, 0.83, 1), (0, 0.7925, 0.9675, 1))
        v = np.interp(y, (0, 0.13, 0.25, 1), (0, 0.03, 0.15, 1))
        import cv2
        map_x, map_y = np.meshgrid(u * (image.width - 1), v * (image.height - 1))
        painting = cv2.remap(np.asarray(image.convert('RGB')), map_x.astype('float32'),
                             map_y.astype('float32'), cv2.INTER_AREA).astype(np.float32)
    # Retain the four slot colours in the shadows without tinting the moon or window.
    tint = np.asarray(SLOT_COLOUR[slot], dtype=np.float32)
    painting += (tint - tint.mean()) * 0.65
    original = rgba[:, :used, :3].astype(np.float32)
    difference = np.abs(original - np.clip(slate[:, :used], 0, 255).round()).max(axis=2)
    exposed = np.clip(1 - difference / 14, 0, 1)[..., None]
    result = rgba.copy()
    result[:, :used, :3] = np.clip(original + exposed * (painting - original), 0, 255).round()
    return result


def panel(key, src, colours=None):
    """The slate panel for `key`, computed from the pack's in-progress RGBA image `src`."""
    slot = COLS.get(key, BASES.get(key))
    h, w = src.shape[:2]
    keep = keep_mask(src)
    bg = slot_background(slot, w, h, colours or SLOT_COLOUR)
    rgb = src[..., :3].astype(np.float32) * keep[..., None] + bg * (1 - keep[..., None])
    if key in COLS:
        rgb = bridge_side_rails(rgb, src)
    result = np.dstack([np.clip(rgb, 0, 255).round(), src[..., 3]]).astype(np.uint8)
    if key in COLS and (colours is None or colours == SLOT_COLOUR):
        return castle_interior(result, bg, slot)
    return result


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
