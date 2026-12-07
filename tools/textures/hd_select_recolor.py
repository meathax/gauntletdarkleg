"""Recolour the player-coloured clothes of the 64 HD select hero columns (8 base + 8 alter-ego classes x 4 players).

Only colour changes: per pixel the OKLab lightness detail is kept, hue is set to the player's arcade garment hue and
chroma / mean lightness move to the arcade garment's. Which pixels count as player clothes comes from the arcade
originals: the four colour variants of a class are one image recoloured, so the texels that differ between them are
exactly the player-coloured parts. That mask (dilated, at 8x) is the spatial prior; inside it, painted pixels of the
player's hue family (plus listed extra hue families per column, e.g. a cream robe that must be yellow) on the hero
foreground (BiRefNet) are recoloured. Frame, header, alpha and the unused texture margin are untouched.

  <seedvr2 venv python> -I tools/textures/hd_select_recolor.py run --src hd_hud --out build/recolor/out [--only 3,31]
  ... install --out build/recolor/out      (writes hd_hud/, build/hdhud/select_art/, build/selart/scratch/final/)
"""
import argparse, json, shutil, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).parent))
import hd_select_art as A                     # noqa: E402

S = 8
W, H = A.USED_W * S, (A.COL_H + A.BASE_H) * S
# player hue family in OKLCH degrees: (centre, half-width full weight, fade)
FAMILY = {'yel': [(95, 28, 10)], 'red': [(20, 16, 8), (350, 15, 8)], 'gre': [(148, 35, 12)], 'blu': [(255, 30, 12)]}
# per column extras: list of (hue centre, half, fade, min chroma) families that are also clothes in this painting
EXTRA = json.loads((Path(__file__).with_name('hd_select_recolor.json')).read_text()) if Path(__file__).with_name('hd_select_recolor.json').exists() else {}


def srgb_to_oklab(rgb):
    c = rgb / 255.0
    c = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    l = c @ np.array([[0.4122214708, 0.2119034982, 0.0883024619], [0.5363325363, 0.6806995451, 0.2817188376], [0.0514459929, 0.1073969566, 0.6299787005]])
    l = np.cbrt(l)
    return l @ np.array([[0.2104542553, 1.9779984951, 0.0259040371], [0.7936177850, -2.4285922050, 0.7827717662], [-0.0040720468, 0.4505937099, -0.8086757660]])


def oklab_to_srgb(lab):
    l = lab @ np.array([[1.0, 1.0, 1.0], [0.3963377774, -0.1055613458, -0.0894841775], [0.2158037573, -0.0638541728, -1.2914855480]])
    l = l ** 3
    c = l @ np.array([[4.0767416621, -1.2684380046, -0.0041960863], [-3.3077115913, 2.6097574011, -0.7034186147], [0.2309699292, -0.3413193965, 1.7076147010]])
    c = np.clip(c, 0, 1)
    c = np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)
    return np.clip(c * 255 + 0.5, 0, 255)


def lch(lab):
    return lab[..., 0], np.hypot(lab[..., 1], lab[..., 2]), np.degrees(np.arctan2(lab[..., 2], lab[..., 1])) % 360


def hue_w(h, c, centre, half, fade, cmin, L=None, lmin=0.0, lmax=1.0):
    d = np.abs((h - centre + 180) % 360 - 180)
    w = np.clip((half + fade - d) / fade, 0, 1) * np.clip((c - cmin) / 0.02, 0, 1)
    if L is not None:
        w = w * np.clip((L - lmin) / 0.04, 0, 1) * np.clip((lmax - L) / 0.04, 0, 1)
    return w


def fam_w(h, c, cl, widen=0, cmin=0.025):
    return np.max([hue_w(h, c, ce, ha + widen, fa, cmin) for ce, ha, fa in FAMILY[cl]], 0)


def arcade(sel, i):
    a = Image.open(ROOT / f'build/hdtex_full/originals/{sel[i]}.png').convert('RGB')
    b = Image.open(ROOT / f'build/hdtex_full/originals/{sel[i + 76]}.png').convert('RGB')
    im = Image.new('RGB', (A.USED_W, A.COL_H + A.BASE_H))
    im.paste(a.crop((0, 0, A.USED_W, A.COL_H)), (0, 0)); im.paste(b.crop((0, 0, A.USED_W, A.BASE_H)), (0, A.COL_H))
    return np.asarray(im, np.float32)


def recolour(hd, arc_lab, mask_a, fg, frame, cl, extra, dil, fam=None, cmin=0.025, whole=False):
    import cv2
    L0, C0, h0 = lch(arc_lab)
    m = mask_a & (fam_w(h0, C0, cl, 10, 0.05) > 0.5)   # differing texels of the player's hue = clothes
    top = m & (C0 >= np.percentile(C0[m], 60))
    tl, tc = np.median(L0[top]), np.median(C0[top])
    th = np.degrees(np.arctan2(np.mean(np.sin(np.radians(h0[top]))), np.mean(np.cos(np.radians(h0[top]))))) % 360
    prior = cv2.resize(m.astype(np.uint8), (W, H), interpolation=cv2.INTER_NEAREST)
    prior = cv2.dilate(prior, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * dil * S + 1,) * 2)).astype(np.float32)
    prior = cv2.GaussianBlur(prior, (0, 0), S)
    if whole:                                           # pose moved too far from the arcade: whole figure
        prior = np.ones_like(prior)
    keep = cv2.resize(frame.astype(np.uint8), (W, H), interpolation=cv2.INTER_NEAREST)
    keep = cv2.dilate(keep, np.ones((5, 5), np.uint8)).astype(np.float32)
    lab = srgb_to_oklab(hd.astype(np.float64))
    L, C, h = lch(lab)
    wh = np.max([hue_w(h, C, *f, cmin) for f in fam], 0) if fam else fam_w(h, C, cl, 0, cmin)
    for e in extra:                                     # [centre, half, fade, cmin, lmin, lmax]
        wh = np.maximum(wh, hue_w(h, C, *e[:4], L, *e[4:]))
    w = wh * prior * (fg / 255.0) * (1 - keep)
    w = cv2.GaussianBlur(w.astype(np.float32), (0, 0), 1.2)
    sel = w > 0.5
    if sel.sum() < 50:
        return hd, w, (tl, tc, th)
    hl, hc = np.median(L[sel]), np.median(C[sel])
    Ln = np.clip(L + 0.75 * (tl - hl), 0, 1)                  # mean lightness toward arcade, detail kept
    Cn = tc * np.clip((C / max(hc, 1e-3)) ** 0.35, 0.55, 1.3)      # arcade chroma, painted texture kept softly
    Cn = np.minimum(Cn, tc * np.clip(1.4 * Ln / max(tl, 1e-3), 0.2, 1.3))  # deep shadows stay dark, not neon
    new = np.stack([Ln, Cn * np.cos(np.radians(th)), Cn * np.sin(np.radians(th))], -1)
    out = oklab_to_srgb(new)
    res = hd * (1 - w[..., None]) + out * w[..., None]
    return res, w, (tl, tc, th)


def cmd_run(a):
    import hd_select_codechars as CC
    sel, _ = A.catalog()
    heroes = A.heroes()
    only = {int(x) for x in a.only.split(',')} if a.only else None
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True); (out / 'fg').mkdir(exist_ok=True)
    for k in sorted(A.CLASSES):
        cols = [x for x in heroes if x[2] == k]
        arcs = {i: arcade(sel, i) for i, *_ in cols}
        diff = np.stack(list(arcs.values())).std(0).max(-1) > 10
        for i, cl, _, _ in cols:
            if only and i not in only:
                continue
            up = Image.open(Path(a.src) / f'{sel[i]}.png').convert('RGBA'); lo = Image.open(Path(a.src) / f'{sel[i + 76]}.png').convert('RGBA')
            hd = np.concatenate([np.asarray(up, np.float32)[:A.COL_H * S, :W, :3], np.asarray(lo, np.float32)[:A.BASE_H * S, :W, :3]], 0)
            fgp = out / 'fg' / f'{i}.png'
            if not fgp.exists():
                CC.figure_mask(Image.fromarray(hd.astype(np.uint8))).save(fgp)
            fg = np.asarray(Image.open(fgp), np.float32)
            frame = np.load(ROOT / f'build/selart/frame_{cl}.npy') > 0.5
            ex = EXTRA.get(str(i), {})
            if ex.get('skip'):                         # painting's own colours kept (see hd_select_recolor.json)
                print(i, cl, 'skipped:', ex['skip']); continue
            res, w, t = recolour(hd, srgb_to_oklab(arcs[i].astype(np.float64)), diff, fg, frame, cl, ex.get('extra', []),
                                 ex.get('dilate', 4), ex.get('fam'), ex.get('cmin', 0.025), ex.get('whole', False))
            res = np.round(res).astype(np.uint8)
            U = np.asarray(up).copy(); B = np.asarray(lo).copy()
            U[:A.COL_H * S, :W, :3] = res[:A.COL_H * S]; B[:A.BASE_H * S, :W, :3] = res[A.COL_H * S:]
            Image.fromarray(U, 'RGBA').save(out / f'{sel[i]}.png'); Image.fromarray(B, 'RGBA').save(out / f'{sel[i + 76]}.png')
            Image.fromarray(res).save(out / f'joined-{i}.png')
            print(i, cl, 'target L %.2f C %.3f h %.0f' % t, 'recoloured %.1f%%' % (100 * (w > 0.5).mean()), flush=True)


def cmd_install(a):
    sel, _ = A.catalog()
    n = 0
    for i, *_ in A.heroes():
        for key in (sel[i], sel[i + 76]):
            f = Path(a.out) / f'{key}.png'
            if not f.exists():
                continue
            for d in ('hd_hud', 'build/hdhud/select_art', 'build/selart/scratch/final'):
                shutil.copyfile(f, ROOT / d / f'{key}.png')
            n += 1
    print('installed', n)


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('cmd', choices=['run', 'install'])
    p.add_argument('--src', default='hd_hud'); p.add_argument('--out', default='build/recolor/out'); p.add_argument('--only')
    a = p.parse_args()
    {'run': cmd_run, 'install': cmd_install}[a.cmd](a)
