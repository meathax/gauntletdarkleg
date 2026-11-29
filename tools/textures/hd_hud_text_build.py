"""Rebuild only the HUD lettering textures of the HD HUD pack (hd_hud_text.real_text) in place, without the upscale model.

Same inputs and steps as hd_hud_pack.py for these keys: the catalogue original, the 8x coverage for the small HUD font,
real_text(), clear_marker(). Writes <pack>/<key>.png (8x).
  python -I tools/textures/hd_hud_text_build.py [--pack hd_hud] [--catalog build/hdtex_full]
"""
import argparse, sys
from pathlib import Path
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_text as T
import hd_hud_pack as P
import hd_hud_cards as C

ROOT = Path(__file__).resolve().parents[2]


def keys():
    return (set(T.NAMES) | set(T.LABELS) | set(T.DIGITS) | set(T.ATLAS) | set(T.STATS) | set(T.HEALTH_TABS)
            | {T.LETTER_SHEET, T.STAT_DIGITS})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--pack', type=Path, default=ROOT / 'hd_hud')
    ap.add_argument('--catalog', type=Path, default=ROOT / 'build/hdtex_full')
    a = ap.parse_args()
    n = 0
    for k in sorted(keys()):
        f = a.catalog / 'originals' / f'{k}.png'
        if not f.exists():
            continue
        src = np.asarray(Image.open(f).convert('RGBA'))
        cov8 = None
        if k in T.ATLAS:
            c8 = np.asarray(Image.fromarray(src[..., 3].astype(np.float32), 'F').resize((src.shape[1] * 8, src.shape[0] * 8), Image.BICUBIC))
            cov8 = P.smoothstep(0.32, 0.47, c8 / 255.0)
        out = T.real_text(k, src, cov8)
        if out is None:
            print('skipped', k); continue
        out = P.clear_marker(src, out)
        Image.fromarray(out, 'RGBA').save(a.pack / f'{k}.png', optimize=True); n += 1
    # shop item cards: icon from the pack's 4x model image (kept under build/hudfont/prev once replaced)
    for k in sorted(C.CARDS):
        f = a.catalog / 'originals' / f'{k}.png'
        if not f.exists():
            continue
        prev = ROOT / 'build/hudfont/prev' / f'{k}.png'
        hd4 = np.asarray(Image.open(prev if prev.exists() else a.pack / f'{k}.png').convert('RGBA'))
        if hd4.shape[1] != np.asarray(Image.open(f)).shape[1] * 4:
            print('no 4x image for card', k); continue
        out = C.card(k, np.asarray(Image.open(f).convert('RGBA')), hd4)
        Image.fromarray(out, 'RGBA').save(a.pack / f'{k}.png', optimize=True); n += 1
    print('rebuilt', n)


if __name__ == '__main__':
    main()
