"""Sweepstakes pages (/contest "I BEAT GARM", /contest2 "99th LEVEL") as 512 x 384 sheets: loading, clean plate,
text coverage and line detection.  Used by hd_scene_retire.py (docs/HD_SCENE_RETIRE.md).

A page is four textures in use order #4p+0 top-left 256 x 256, #4p+1 top-right, #4p+2 / #4p+3 the 256 x 128 strips
under them (AttractContestStart / LevelAdvPromoteUpdate blit them as sweepstakes_pg<p><n>).  The text pages share one
background (residual ~4 levels of dither between pages), so a per-pixel median over the text pages with their lettering
masked gives a clean plate; the lettering is one yellow-green ink, anti-aliased, so its coverage is the projection of
(pixel - plate) on (ink - plate).
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
CAT = ROOT / 'build/hdtex_full'
SETS = ('/contest', '/contest2')
TEXT_PAGES = {'/contest': [0, 1, 2, 3, 4], '/contest2': [0, 1, 2, 3, 4]}   # plain background + lettering
ART_PAGES = {'/contest': [5, 6], '/contest2': [5, 6]}                       # background + figure / cabinet / logo
PICTURE_PAGES = {'/contest': [7, 8], '/contest2': []}                       # full painted pictures (beach postcards)


def catalog():
    return json.loads((CAT / 'catalog.json').read_text())


def page_keys(s, rows=None):
    rows = rows or catalog()
    idx = sorted((int(u.split('#')[1]), r['key']) for r in rows if s in r['dirs'] for u in r['uses'] if u.startswith(s + '#'))
    keys = [k for _, k in idx]
    return [keys[p * 4:p * 4 + 4] for p in range(len(keys) // 4)]


def original(key):
    return np.asarray(Image.open(CAT / 'originals' / f'{key}.png').convert('RGBA'))


def assemble(tiles):
    """tiles: 4 arrays (TL 256x256, TR, BL 256x128, BR) at scale s -> sheet."""
    s = tiles[0].shape[0] // 256
    h, w = 384 * s, 512 * s
    sh = np.zeros((h, w) + tiles[0].shape[2:], tiles[0].dtype)
    sh[:256 * s, :256 * s] = tiles[0]; sh[:256 * s, 256 * s:] = tiles[1]
    sh[256 * s:, :256 * s] = tiles[2]; sh[256 * s:, 256 * s:] = tiles[3]
    return sh


def split(sheet):
    s = sheet.shape[0] // 384
    return [sheet[:256 * s, :256 * s], sheet[:256 * s, 256 * s:], sheet[256 * s:, :256 * s], sheet[256 * s:, 256 * s:]]


def page(keys):
    return assemble([original(k) for k in keys])[..., :3].astype(np.float32)


def ink_guess(rgb):
    return (rgb[..., 0] > 100) & (rgb[..., 1] > 100) & (rgb[..., 2] < rgb[..., 1] * 0.8)


def plate(rows=None, raw=False):
    """Median background of the text pages of both sets (float RGB 384 x 512)."""
    import cv2
    st = []
    for s in SETS:
        pk = page_keys(s, rows)
        for p in TEXT_PAGES[s]:
            if p == 4:
                continue        # page 5 carries the Midway logo: left out so its red does not reach the median
            rgb = page(pk[p])
            m = cv2.dilate(ink_guess(rgb).astype(np.uint8), np.ones((5, 5), np.uint8)) > 0
            rgb[m] = np.nan
            st.append(rgb)
    st = np.stack(st)
    pl = np.nanmedian(st, 0)
    pl = np.nan_to_num(pl, nan=float(np.nanmedian(pl)))
    n = (~np.isnan(st[..., 0])).sum(0)
    if raw:     # for masks / coverage: only the texels with a single contributing page inpainted
        return cv2.inpaint(pl.clip(0, 255).astype(np.uint8), (n <= 1).astype(np.uint8), 3, cv2.INPAINT_TELEA).astype(np.float32)
    # texels lettered on all pages but one: the median there is a page's anti-aliased letter edge (dark dashes)
    # and inpainting smears whole rows.  The background is a zodiac ring of twelve similar tablets (centre 256, 188,
    # measured by rotational correlation), so those texels are taken from the plate turned by +-30 / +-60 degrees where
    # the turned source is well covered; what is left is inpainted.
    weak = cv2.dilate((n <= 1).astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
    good = ~weak
    out = pl.copy(); todo = weak.copy()
    for ang in (30, -30, 60, -60, 90, -90):
        M = cv2.getRotationMatrix2D(RING_CENTRE, ang, 1.0)
        src = cv2.warpAffine(pl, M, (pl.shape[1], pl.shape[0]), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT)
        ok = cv2.warpAffine(good.astype(np.uint8), M, (pl.shape[1], pl.shape[0]), flags=cv2.INTER_NEAREST) > 0
        take = todo & ok
        out[take] = src[take]; todo &= ~take
    out = cv2.inpaint(out.clip(0, 255).astype(np.uint8), todo.astype(np.uint8), 3, cv2.INPAINT_TELEA).astype(np.float32)
    f = cv2.GaussianBlur(weak.astype(np.float32), (0, 0), 1.0)[..., None]
    return pl * (1 - f) + out * f


RING_CENTRE = (256.0, 188.0)
INK = np.array([194., 248., 11.], np.float32)   # median ink_colour() of the ten text pages


def ink_colour(rgb):
    m = ink_guess(rgb)
    core = rgb[m]
    core = core[core.sum(1) > np.percentile(core.sum(1), 70)]
    return np.median(core, 0)


def coverage(rgb, pl, ink):
    d = ink[None, None] - pl
    a = ((rgb - pl) * d).sum(-1) / np.maximum((d * d).sum(-1), 1.0)
    a = np.clip(a, 0, 1)
    # residual off the ink line (other colours: figures, logos) is not lettering
    res = np.linalg.norm(rgb - (pl + a[..., None] * d), axis=-1)
    a[res > 40] = 0
    a[a < 0.12] = 0
    return a


def lines(cov, min_gap=1):
    """Text lines: (y0, y1, x0, x1) row bands of the coverage, split horizontally at gaps > 14 px."""
    import cv2
    m = (cov > 0.35).astype(np.uint8)
    n, lab, st, _ = cv2.connectedComponentsWithStats(m, 8)
    rows = (m.sum(1) > 0).astype(np.int8)
    bands, y = [], 0
    while y < len(rows):
        if rows[y]:
            y0 = y
            while y < len(rows) and rows[y]:
                y += 1
            bands.append([y0, y])
        y += 1
    # join bands separated by 1 px (descender/ascender splits) when one is thin
    out = []
    for b in bands:
        if out and b[0] - out[-1][1] <= min_gap and (b[1] - b[0] < 4 or out[-1][1] - out[-1][0] < 4):
            out[-1][1] = b[1]
        else:
            out.append(b)
    res = []
    for y0, y1 in out:
        cols = np.nonzero(m[y0:y1].sum(0))[0]
        if len(cols) == 0:
            continue
        segs, s0, prev = [], cols[0], cols[0]
        for c in cols[1:]:
            if c - prev > 14:
                segs.append((s0, prev + 1)); s0 = c
            prev = c
        segs.append((s0, prev + 1))
        for x0, x1 in segs:
            res.append((int(y0), int(y1), int(x0), int(x1)))
    return res
