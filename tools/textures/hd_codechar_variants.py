"""Code-character select panels for all four players from one approved painting (2026-12-01).

The user's rule: every code character uses the same painting in all four player frames. Only the silver frame and the
PLAYER N header change; the painting (figure, sky, castle, ground) is kept. Frame pixels come from player N's empty
column (6 P2, 15 P4, 48 P3, 75 P1) where most of that colour's hero columns agree; the header is reset in New Rocker
(hd_select_art.real_header). CPU only.
  python -I tools/textures/hd_codechar_variants.py [--only gei,sum]
Input: build/selart_new/code_characters_manifest.json entries with a p1_output_path whose status is p1_approved.
Output: build/selart_new/final/<id>_p<N>.png (896 x 2560), the art contract hd_select_codechars.py pack reads.
"""
import argparse, json, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

sys.path.insert(0, str(Path(__file__).parent))
import hd_select_art as A                     # noqa: E402

ROOT = A.ROOT
SEL = ROOT / 'build/selart_new'
EMPTY_COL = {1: 75, 2: 6, 3: 48, 4: 15}
COLOUR = {1: 'yel', 2: 'blu', 3: 'red', 4: 'gre'}
S8 = 8


def texels(sel, j):
    return np.concatenate([np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{sel[k]}.png').convert('RGB'),
                                      np.float32)[:, :A.USED_W] for k in (j, j + 76)], 0)


def frame_of(sel, heroes, player):
    """(soft frame mask at 8x, player-N panel at 8x, empty-column texels, median hero layout) for one player."""
    W, H = A.USED_W * S8, (A.COL_H + A.BASE_H) * S8
    same = np.stack([texels(sel, h) for h, c, *_ in heroes if c == COLOUR[player]]); med = np.median(same, 0)
    shared = (np.abs(same - med).max(-1) < 10).mean(0) >= 0.75
    bgt = texels(sel, EMPTY_COL[player])
    fm = (shared & (np.abs(bgt - med).max(-1) < 10)).astype(np.float32)
    fm = np.asarray(Image.fromarray((fm * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(3)).resize((W, H), Image.BILINEAR)
                    .filter(ImageFilter.GaussianBlur(S8 * 0.6)), np.float32)[..., None] / 255.0
    panel, _ = A.joined(ROOT / 'hd_hud', sel, EMPTY_COL[player])
    pan = np.asarray(panel.convert('RGB').resize((W, H), Image.LANCZOS), np.float32)
    # Only the silver metal (and its dark outline) is frame: the empty column's dark sky/ground behind the bottom
    # filigree also matches the heroes' layout, and pasting it put dark blotches over the feet (2026-12-02).
    mx, mn = pan.max(-1), pan.min(-1)
    silver = ((mx > 125) & ((mx - mn) < 0.25 * mx + 10)).astype(np.uint8) * 255
    silver = np.asarray(Image.fromarray(silver).filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(1.5)),
                        np.float32)[..., None] / 255.0
    rows = np.arange(H, dtype=np.float32)[:, None, None]
    body = (rows > A.COL_H * S8 * 0.25) & (rows < H - 1)              # header area keeps the full frame mask
    fm = np.where(body, fm * silver, fm)
    # The frame always sits on top (user, 2026-12-02): weapons painted over the side bars or the upper corner arms go
    # behind them. The side bars (x <= 24 and >= 870 of 896) are frame in every row; the corner arms are its silver.
    cols = np.arange(W, dtype=np.float32)[None, :, None]
    side = np.clip(np.maximum(26 - cols, cols - (W - 28)) / 3.0, 0, 1)
    # The arms reach ~150 px in; the P3 moon (x 746..800) is lavender, the arms neutral grey: keep only neutral silver
    # there (a column cut at 96 px cut the arm and still caught moon specks, 2026-12-02).
    neutral = ((mx > 110) & ((mx - mn) < 0.10 * mx + 6)).astype(np.uint8) * 255
    neutral = np.asarray(Image.fromarray(neutral).filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(1.5)),
                         np.float32)[..., None] / 255.0
    corner = (((cols < 150) | (cols >= W - 150)) & (rows < 700)).astype(np.float32) * neutral
    fm = np.maximum(fm, np.maximum(side, corner))
    return fm, pan, bgt, med


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--only', type=lambda s: set(s.split(',')), default=None)
    a = ap.parse_args()
    man = json.loads((SEL / 'code_characters_manifest.json').read_text(encoding='utf-8'))
    todo = [(e['id'], Path(e['p1_output_path'])) for e in man
            if e.get('status') == 'p1_approved' and e.get('p1_output_path') and (not a.only or e['id'] in a.only)]
    sel, _ = A.catalog(); heroes = A.heroes()
    frames = {n: frame_of(sel, heroes, n) for n in (1, 2, 3, 4)}
    out = SEL / 'final'; out.mkdir(parents=True, exist_ok=True)
    W, H = A.USED_W * S8, (A.COL_H + A.BASE_H) * S8
    for d, src in todo:
        art = np.asarray(Image.open(src).convert('RGB').resize((W, H), Image.LANCZOS), np.float32)
        for n in (1, 2, 3, 4):                                       # P1 too: one clean bottom filigree for every frame
            fm, panel, bgt, med = frames[n]
            res = (art * (1 - fm) + panel * fm).clip(0, 255).astype(np.uint8)
            res = A.real_header(res, bgt[:A.COL_H], n, S8, layout=med[:A.COL_H])
            Image.fromarray(res).save(out / f'{d}_p{n}.png', optimize=True)
        print('variants', d, flush=True)


if __name__ == '__main__':
    main()
