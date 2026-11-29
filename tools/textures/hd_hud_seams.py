"""Seam polish of the bottom HUD (user 2026-11-28: absolutely seamless, zoomed in).

strip_fade   the health-bar strip 2ed05ef72506d427 (y 61..77) overlaps the player panel's top two rows (panel at
             y -1..63) with its own backdrop, a hard line through the red bar ends: its non-metal texels fade out over
             the bottom 4 texel rows so the panel shows through.
left_edge    every select column / base texture starts with a dark one-texel outline and its frame darkens toward its
             visible right edge (in the arcade too); side by side that reads as a line down the frame: the first texel
             is replaced by the second, and the last 1.5 visible texels mirror the first 1.5.
Operates on the pack's finished 8x images in place; the first run keeps the originals in build/hudseam/prev and
every run starts from them (idempotent).
  python -I tools/textures/hd_hud_seams.py
"""
import json, shutil, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_skull_jaw as J
PACK, PREV = ROOT / 'hd_hud', ROOT / 'build/hudseam/prev'
STRIP = '2ed05ef72506d427'


def base(key):
    p = PREV / f'{key}.png'
    if not p.exists():
        PREV.mkdir(parents=True, exist_ok=True)
        shutil.copy2(PACK / f'{key}.png', p)
    return np.asarray(Image.open(p).convert('RGBA')).astype(np.float32)


def strip_fade():
    import hd_hud_panel_bg as B
    import hd_hud_frames as F
    im = base(STRIP); h, w = im.shape[:2]; S = w // 128
    kind, X, R, used = F.PIECES[STRIP]
    keep = B.keep_mask(STRIP, h, w)
    rows = np.arange(h, dtype=np.float32)[:, None] / S                     # texel row from the top
    ramp = np.clip((15.9 - rows) / 4.0, 0, 1)                               # 1 down to row 11.9, 0 at the bottom edge
    above = np.clip((rows - 8.2) / 0.8, 0, 1)                               # 0 above the crest rail (texel row 9..11)
    im[..., 3] *= np.maximum(keep, np.minimum(ramp, above))                 # the arcade's dark wavy backdrop over the rail goes
    Image.fromarray(im.clip(0, 255).round().astype(np.uint8), 'RGBA').save(PACK / f'{STRIP}.png', optimize=True)


def select_textures():
    c = json.loads((ROOT / 'build/hdtex_full/catalog.json').read_text(encoding='utf-8'))
    return sorted({(r['key'], r['width'], r['height']) for r in c if any(u.startswith('/select#') for u in r['uses'])
                   and (r['width'], r['height']) in ((128, 256), (128, 64), (64, 256), (64, 64))})


def left_edge():
    n = 0
    for key, tw, th in select_textures():
        if not (PACK / f'{key}.png').exists():
            continue
        im = base(key); S = im.shape[1] // tw
        # the dark outline (it straddles texels 0..1 on the 4x images): every column of the first two texels darker than
        # the clean column at 2 texels takes that column
        lum = im[..., :3].mean(-1).mean(0)
        ref = lum[2 * S]
        for c in range(2 * S - 1, -1, -1):
            if lum[c] < 0.8 * ref:
                im[:, c, :3] = im[:, c + 1, :3]
        # the visible right edge meets the next column's left edge: mirror this texture's own first 1.5 texels there
        # (every column carries the same frame art), so the pillar shading is symmetric across the join
        used = 112 if tw == 128 else 64
        k = int(1.5 * S)
        im[:, used * S - k:used * S, :3] = im[:, :k, :3][:, ::-1]
        if used * S + k <= im.shape[1]:                  # the hidden texels past the edge, read by bilinear filtering
            im[:, used * S:used * S + k] = im[:, :k]
        # the pack images carry a half-transparent column at the visible edge (alpha 128): the black behind showed
        # through as a dark line; the edge texels take the alpha of the column inside them
        inner = im[:, used * S - k - 1:used * S - k, 3:4]
        im[:, used * S - k:min(im.shape[1], used * S + k), 3:4] = np.maximum(im[:, used * S - k:min(im.shape[1], used * S + k), 3:4], inner)
        im[:, :2 * S, 3:4] = np.maximum(im[:, :2 * S, 3:4], im[:, 2 * S:2 * S + 1, 3:4])  # same at the left edge
        if tw == 64 and th == 64:                    # (the 64 x 256 column above differs by only ~3)
            # the centre column's frame is brighter (~106) than its neighbours' (~85) at both joins: taper its outer
            # two texels down to their brightness
            t = np.linspace(0.72, 1.0, 2 * S, dtype=np.float32)[None, :, None]
            im[:, :2 * S, :3] *= t
            im[:, 64 * S - 2 * S:64 * S, :3] *= t[:, ::-1]
        out = im.clip(0, 255).round().astype(np.uint8)
        if key in J.SEL_BASES:                           # the select skull painted up into these bases
            out = J.apply(key, out)
        Image.fromarray(out, 'RGBA').save(PACK / f'{key}.png', optimize=True); n += 1
    return n

if __name__ == '__main__':
    strip_fade()
    print('left edges', left_edge())
