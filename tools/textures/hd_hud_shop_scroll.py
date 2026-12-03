"""High-resolution repainted parchment scroll and selection cursor for the end-of-round shop panel.

The end-of-round shop page (/shop, game state 0x4011) draws a vertical rolled parchment scroll inside
each active player's column along with a dark steel selection cursor frame around the highlighted item:
  2fb6d8bc4ceb62d4  (128 x 256 -> 4x 512 x 1024)  main scroll body and top rolled curl
  674416de918a6e82  (128 x  64 -> 4x 512 x  256)  bottom rolled curl (stitched to y=256 of 2fb6, +1 texel X)
  ea8d817ddf686701  (128 x 128 -> 4x 512 x  512)  top-curl overlay cap (clips scrolling items under the top roll)
  2a37b02b636c7d31  (128 x  64 -> 8x 1024 x 512)  gothic steel item selection cursor frame

Source art lives in assets/hud_custom/shop/ (shop_scroll.webp, shop_cursor.webp), so apply() is fully
reproducible from committed source without build/ or hd_hud/ dependencies.

    python -I tools/textures/hd_hud_shop_scroll.py             # build previews into build/hdhud/shop_scroll
    python -I tools/textures/hd_hud_shop_scroll.py --install   # ... and install into hd_hud/
"""
import argparse
from functools import lru_cache
from pathlib import Path

import cv2
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'assets/hud_custom/shop'
ORIG = ROOT / 'build/hdtex_full/originals'
OUT = ROOT / 'build/hdhud/shop_scroll'
PACK = ROOT / 'hd_hud'

SCROLL_BODY = '2fb6d8bc4ceb62d4'   # 128 x 256, active (3, 66)..(103, 256)
SCROLL_BOT  = '674416de918a6e82'   # 128 x  64, active (12, 0)..(110,  35), shifted +1 texel X relative to SCROLL_BODY
SCROLL_TOP  = 'ea8d817ddf686701'   # 128 x 128, active (3, 66)..(103,  85), top-curl overlay of SCROLL_BODY
CURSOR      = '2a37b02b636c7d31'   # 128 x  64, active (2,  0)..(109,  37)

KEYS = (SCROLL_BODY, SCROLL_BOT, SCROLL_TOP, CURSOR)

# Full stitched scroll placement in 1x texels of SCROLL_BODY coordinates:
# X: 3..109 (106 texels wide), Y: 66..291 (190 in SCROLL_BODY + 35 in SCROLL_BOT = 225 texels tall).
SCROLL_X0, SCROLL_Y0 = 3, 66
SCROLL_W, SCROLL_H = 106, 225
BOT_DX = 1                          # SCROLL_BOT is +1 texel right of SCROLL_BODY

# Selection cursor placement in 1x texels of CURSOR coordinates:
CURSOR_X0, CURSOR_Y0 = 2, 0
CURSOR_W, CURSOR_H = 107, 37


@lru_cache(maxsize=2)
def _load_rgba(name):
    with Image.open(ART / name) as im:
        return im.convert('RGBA')


@lru_cache(maxsize=1)
def _fitted_scroll_4x():
    """Full stitched scroll resized to 4x (SCROLL_W*4 x SCROLL_H*4) as RGBA numpy uint8."""
    im = _load_rgba('shop_scroll.webp')
    return np.asarray(im.resize((SCROLL_W * 4, SCROLL_H * 4), Image.Resampling.LANCZOS), np.uint8)


def _scroll_body_4x():
    """512 x 1024 RGBA for 2fb6d8bc4ceb62d4."""
    full = _fitted_scroll_4x()
    out = np.zeros((256 * 4, 128 * 4, 4), np.uint8)
    y0, x0 = SCROLL_Y0 * 4, SCROLL_X0 * 4
    body_h = (256 - SCROLL_Y0) * 4
    out[y0:y0 + body_h, x0:x0 + SCROLL_W * 4] = full[:body_h, :]
    return out


def _scroll_bot_4x():
    """512 x 256 RGBA for 674416de918a6e82 (seamless continuation of 2fb6d8bc4ceb62d4)."""
    full = _fitted_scroll_4x()
    out = np.zeros((64 * 4, 128 * 4, 4), np.uint8)
    body_h = (256 - SCROLL_Y0) * 4
    bot_h = SCROLL_H * 4 - body_h
    x0 = (SCROLL_X0 + BOT_DX) * 4
    out[:bot_h, x0:x0 + SCROLL_W * 4] = full[body_h:, :]
    return out


def _scroll_top_4x(src=None):
    """512 x 512 RGBA for ea8d817ddf686701: exact top rolled curl of 2fb6d8bc4ceb62d4."""
    body = _scroll_body_4x()[:128 * 4, :128 * 4].copy()
    if src is None:
        src = np.asarray(Image.open(ORIG / f'{SCROLL_TOP}.png').convert('RGBA'))
    # Use the original top-curl mask only to define the bottom cutoff where the curl overhangs the body.
    # For each column, keep everything from y=0 down to the last opaque pixel of the original top curl.
    a1 = (src[..., 3] > 64)
    cutoff = np.zeros(128, np.float32)
    for x in range(128):
        ys = np.nonzero(a1[:, x])[0]
        if len(ys):
            cutoff[x] = float(ys.max() + 1)
    # Fill gaps outside active X with nearest valid cutoff so side edges stay governed by body's own crisp alpha
    valid = np.nonzero(cutoff > 0)[0]
    if len(valid):
        cutoff[:valid[0]] = cutoff[valid[0]]
        cutoff[valid[-1] + 1:] = cutoff[valid[-1]]
    # Upscale cutoff curve to 4x and smooth slightly for a crisp anti-aliased bottom curl lip
    cut4 = cv2.resize(cutoff[None, :], (128 * 4, 1), interpolation=cv2.INTER_LINEAR)[0] * 4.0
    cut4 = cv2.GaussianBlur(cut4[None, :], (0, 0), 1.2)[0]
    yy = np.arange(128 * 4, dtype=np.float32)[:, None]
    lip_mask = np.clip((cut4[None, :] - yy) / 2.0 + 0.5, 0.0, 1.0)
    body[..., 3] = np.clip(body[..., 3].astype(np.float32) * lip_mask, 0, 255).round().astype(np.uint8)
    body[body[..., 3] == 0, :3] = 0
    return body


def _cursor_8x():
    """1024 x 512 RGBA (8x) for 2a37b02b636c7d31."""
    im = _load_rgba('shop_cursor.webp')
    fitted = np.asarray(im.resize((CURSOR_W * 8, CURSOR_H * 8), Image.Resampling.LANCZOS), np.uint8)
    out = np.zeros((64 * 8, 128 * 8, 4), np.uint8)
    x0, y0 = CURSOR_X0 * 8, CURSOR_Y0 * 8
    out[y0:y0 + CURSOR_H * 8, x0:x0 + CURSOR_W * 8] = fitted
    return out


def render(key, src=None):
    if key == SCROLL_BODY:
        return _scroll_body_4x()
    if key == SCROLL_BOT:
        return _scroll_bot_4x()
    if key == SCROLL_TOP:
        return _scroll_top_4x(src)
    if key == CURSOR:
        return _cursor_8x()
    raise KeyError(key)


def apply(key, out, src=None):
    """Pack hook: returns the repainted shop scroll or cursor texture for matching keys."""
    if key in KEYS:
        return render(key, src)
    return out


def install():
    idx = PACK / 'index.txt'
    rows = [l for l in idx.read_text().splitlines() if l.strip()]
    for k in KEYS:
        Image.open(OUT / f'{k}.png').save(PACK / f'{k}.png', optimize=True)
    have = {r.split()[0] for r in rows}
    for k in KEYS:
        if k not in have:
            rows.append(f'{k} png')
    idx.write_text('\n'.join(sorted(rows)) + '\n')
    print('installed', len(KEYS), 'into', PACK)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--install', action='store_true')
    a = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    for k in KEYS:
        im = render(k)
        Image.fromarray(im, 'RGBA').save(OUT / f'{k}.png', optimize=True)
        print('shop_scroll', k, f'{im.shape[1]}x{im.shape[0]}')
    if a.install:
        install()
