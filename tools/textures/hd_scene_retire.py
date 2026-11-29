"""HD redraw of the between-round 3D scene sets that neither HD pack covered: /retire (69 uses, 51 textures),
/contest (36) and /contest2 (28).  docs/HD_SCENE_RETIRE.md has the why, the screens and the results.

Stages (each resumable, outputs under build/hdscene/retire/):
  fit      lettering of the 14 sweepstakes text/art pages located line by line, word by word (hd_scene_retire_text)
  plate    the pages' shared background (median clean plate) redrawn with SDXL at 4x            [GPU]
  art      figures, cabinets, Midway logo of the art pages; the two beach pictures              [GPU]
  pages    pages composed at 4x (plate + art + logo + re-set lettering) and split into their textures
  retire   the /retire world set (banners, skies, stone, smoke frames)                          [GPU]
  pack     build/agent_retire/out/{world,hud}: <key>.jpg|png at exactly 4x + index.txt
  preview  before/after sheets in build/agent_retire/previews/

GPU stages take tools/textures/gpu_lock.py for their batch only.  Run with the sample venv (diffusers 0.43, torch cu128):
  build/hdtex_samples_20261125/venv/Scripts/python.exe -I tools/textures/hd_scene_retire.py STAGE [...]
"""
import argparse, json, os, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
os.environ.setdefault('HF_HUB_OFFLINE', '1')
import hd_scene_retire_pages as P
import hd_scene_retire_text as T

WORK = ROOT / 'build/hdscene/retire'
OUT = ROOT / 'build/agent_retire/out'
PREV = ROOT / 'build/agent_retire/previews'



import contextlib
_PIPE = None


@contextlib.contextmanager
def gpu_pipe():
    """The SDXL pipeline under the machine GPU lock; nested use (stage gpu) reuses the open one."""
    global _PIPE
    if _PIPE is not None:
        yield _PIPE; return
    import hd_scene_retire_sd as SD
    from gpu_lock import gpu_lock
    with gpu_lock():
        _PIPE = SD.pipe_load()
        try:
            yield _PIPE
        finally:
            _PIPE = None
            import torch; torch.cuda.empty_cache()


def stage_gpu(a):
    """plate (if missing), art and retire in one GPU lock (the GPU is shared; re-queuing costs hours)."""
    with gpu_pipe():
        stage_plate(a); stage_retire(a)
        import time
        while len(json.loads((WORK / 'fits.json').read_text())) < len(T.PAGES):   # the CPU fit may still run
            time.sleep(20)
        stage_art(a)


# ------------------------------------------------------------------ fit
def _fit_page(arg):
    s, p = arg
    rows = P.catalog()
    pl = np.load(WORK / 'plate1x_raw.npy')
    rgb = P.page(P.page_keys(s, rows)[p])
    # art pages: the brightest yellow is the figure / logo, not the ink; the ink is the text pages' one
    ink = P.ink_colour(rgb) if p in P.TEXT_PAGES[s] else P.INK
    cov = P.coverage(rgb, pl, ink)
    res = cov.copy()
    items = T.PAGES[(s, p)]
    order = sorted(range(len(items)), key=lambda i: -len(items[i][1]))
    fits = [None] * len(items)
    for i in order:
        style, text = items[i]
        f, st = T.fit_any(res, style, text)
        ws = T.refine_words(cov, st, text, f)
        # take the line out of the residual so a repeated line is found at its other place
        c4, _ = T.render(st, text, f[1], f[2])
        t = T.reduce(c4, f[5], f[6]); y, x = f[4], f[3]; h, w = t.shape
        res[y:y + h, x:x + w] = np.clip(res[y:y + h, x:x + w] - t * 1.5, 0, 1)
        fits[i] = dict(text=text, style=st, score=round(float(f[0]), 4), px=f[1], sx=f[2], x=f[3], y=f[4], ox=f[5], oy=f[6],
                       words=[dict(w=a, st=b, x4=float(c), y4=float(d), score=round(float(e), 3)) for a, b, c, d, e in ws])
        print(s, p, f'{f[0]:.3f}', st, round(f[1], 3), text[:50], flush=True)
    return f'{s}:{p}', dict(ink=[float(v) for v in ink], items=fits)


def stage_fit(a):
    WORK.mkdir(parents=True, exist_ok=True)
    rows = P.catalog()
    pl = P.plate(rows)
    np.save(WORK / 'plate1x.npy', pl)
    np.save(WORK / 'plate1x_raw.npy', P.plate(rows, raw=True))
    Image.fromarray(pl.clip(0, 255).astype(np.uint8)).save(WORK / 'plate1x.png')
    todo = [k for k in T.PAGES if not a.only or f'{k[0][1:]}:{k[1]}' in a.only.split(',')]
    from multiprocessing import Pool
    f = WORK / 'fits.json'
    done = json.loads(f.read_text()) if f.exists() else {}
    with Pool(min(8, len(todo))) as pool:
        for k, v in pool.imap_unordered(_fit_page, todo):
            done[k] = v
            f.write_text(json.dumps(done, indent=1))


# ------------------------------------------------------------------ plate
PLATE_PROMPT = ('ancient zodiac wheel carved in dark stone, a ring of twelve weathered stone tablets engraved with '
                'astrological sign glyphs, cracked granite wall behind, deep indigo and violet gloom, faint blue mist, '
                'gothic dark fantasy matte painting, chiselled stone detail, grain, dramatic soft light, sharp focus, '
                'highly detailed')


def sdxl_4x(pipe, src1, prompt, strength=0.5, hires=0.25, seed=1, tile=0.5, cny=0.45, lock_sigma=10.0):
    """1x float RGB -> 4x float RGB: UltraSharpV2 base, SDXL at a working size of ~1.8 MP, hires pass at 4x
    (when it fits), colour lock to the base.  Returns (rgb4, base4)."""
    import hd_scene_retire_sd as SD
    h, w = src1.shape[:2]
    base4 = SD.upscale_model(src1)
    k = (1.8e6 / (w * h)) ** 0.5
    ws = (int(w * k) // 8 * 8, int(h * k) // 8 * 8)
    r = SD.img2img(pipe, base4, prompt, strength, tile=tile, cny=cny, seed=seed, size=ws)
    up = np.asarray(Image.fromarray(r.clip(0, 255).astype(np.uint8)).resize((w * 4, h * 4), Image.LANCZOS), np.float32)
    if hires and w * 4 * h * 4 <= 3.2e6:
        import torch
        try:
            up = SD.img2img(pipe, up, prompt, hires, tile=0.6, cny=0.35, seed=seed, steps=30)
        except torch.cuda.OutOfMemoryError:
            torch.cuda.empty_cache(); print('hires pass skipped (out of GPU memory)', flush=True)
    return SD.colour_lock(up, base4, lock_sigma), base4


def stage_plate(a):
    import hd_scene_retire_sd as SD
    from gpu_lock import gpu_lock
    pl = np.load(WORK / 'plate1x.npy')
    out = WORK / 'plate'; out.mkdir(parents=True, exist_ok=True)
    with gpu_pipe() as pipe:
        for seed in [int(x) for x in (a.seeds or '1').split(',')]:
            for st in [float(x) for x in (a.strengths or '0.5').split(',')]:
                f = out / f'plate_st{st}_s{seed}.png'
                if f.exists():
                    continue
                r4, base4 = sdxl_4x(pipe, pl, PLATE_PROMPT, strength=st, seed=seed)
                ok, m = SD.gate(r4, pl, min_ncc=0.85)
                Image.fromarray(r4.clip(0, 255).astype(np.uint8)).save(f)
                print('plate', st, seed, ok, m, flush=True)
                Image.fromarray(base4.clip(0, 255).astype(np.uint8)).save(out / 'plate_base4.png')


# ------------------------------------------------------------------ lettering layer
HD_INK = np.array([206., 255., 34.], np.float32)   # the pages' yellow-green, a touch brighter at 4x (no 565 loss)


def text_cov4(page_fit):
    """4x coverage (1536 x 2048) of every fitted word of a page."""
    cov = np.zeros((1536, 2048), np.float32)
    for it in page_fit['items']:
        for w in it['words']:
            c4, _ = T.render(w['st'], w['w'], it['px'], it['sx'])
            x, y = int(round(w['x4'])), int(round(w['y4']))
            h, ww = c4.shape
            xa, ya = max(0, x), max(0, y); xb, yb = min(2048, x + ww), min(1536, y + h)
            if xb > xa and yb > ya:
                cov[ya:yb, xa:xb] = np.maximum(cov[ya:yb, xa:xb], c4[ya - y:yb - y, xa - x:xb - x])
    return cov


def rules(cov1, text4):
    """Underlines: what is left of the arcade ink once the fitted words are taken out, as thin horizontal bars.
    Returns the 4x coverage of the bars and the leftover components that are not bars (logged: nothing may be lost)."""
    import cv2
    t1 = np.asarray(Image.fromarray(text4).resize((512, 384), Image.BOX), np.float32)
    left = np.clip(cov1 - cv2.dilate(t1, np.ones((3, 3), np.uint8)) * 1.5, 0, 1)
    m = (left > 0.45).astype(np.uint8)
    n, lab, st, _ = cv2.connectedComponentsWithStats(m, 8)
    bars = np.zeros((1536, 2048), np.float32); other = []
    for i in range(1, n):
        x, y, w, h, area = st[i]
        if w >= 12 and h <= 3 and area >= w * 0.8:
            prof = left[max(0, y - 1):y + h + 1, x:x + w].mean(1)          # vertical coverage profile
            y0 = max(0, y - 1); top = y0 + 0.0
            thick = float(prof.sum()); centre = float((prof * (np.arange(len(prof)) + 0.5)).sum() / max(prof.sum(), 1e-6))
            ya, yb = (top + centre - thick / 2) * 4, (top + centre + thick / 2) * 4
            xa, xb = x * 4, (x + w) * 4
            for yy in range(int(np.floor(ya)), int(np.ceil(yb))):
                cv_ = min(yy + 1, yb) - max(yy, ya)
                if cv_ > 0:
                    bars[yy, xa:xb] = np.maximum(bars[yy, xa:xb], cv_)
        elif area >= 6:
            other.append(dict(x=int(x), y=int(y), w=int(w), h=int(h), area=int(area)))
    return bars, other


def lettering(cov4, shadow=0.55):
    """RGBA lettering layer: ink fill over a soft dark shadow (legible on the busy stone, no hard outline)."""
    import cv2
    sh = cv2.GaussianBlur(cov4, (0, 0), 2.2)
    sh = np.roll(np.roll(sh, 2, 0), 2, 1) * shadow
    a = np.clip(cov4 + sh * (1 - cov4), 0, 1)
    rgb = np.where(a[..., None] > 0, HD_INK[None, None] * (cov4 / np.maximum(a, 1e-6))[..., None], 0)
    return np.dstack([rgb, a * 255]).astype(np.float32)


def over(dst, src_rgba):
    a = src_rgba[..., 3:] / 255.0
    return dst * (1 - a) + src_rgba[..., :3] * a


def stage_textcheck(a):
    """Lettering layer over a Lanczos 4x of each arcade page: alignment check images (build/hdscene/retire/textcheck)."""
    rows = P.catalog(); pl = np.load(WORK / 'plate1x_raw.npy')   # masks and coverage: the plain median
    fits = json.loads((WORK / 'fits.json').read_text())
    out = WORK / 'textcheck'; out.mkdir(parents=True, exist_ok=True)
    report = {}
    for k, pf in sorted(fits.items()):
        s, p = k.split(':'); p = int(p)
        rgb = P.page(P.page_keys(s, rows)[p])
        cov1 = P.coverage(rgb, pl, P.ink_colour(rgb) if p in P.TEXT_PAGES[s] else P.INK)
        t4 = text_cov4(pf)
        bars, other = rules(cov1, t4)
        report[k] = dict(bars=int((bars > 0).any(1).sum()), leftover=other,
                         low=[(it['text'], it['score']) for it in pf['items'] if it['score'] < 0.8])
        big = np.asarray(Image.fromarray(rgb.astype(np.uint8)).resize((2048, 1536), Image.LANCZOS), np.float32)
        # red = new lettering, the arcade one shows through in its own colour
        cv = np.maximum(t4, bars)
        chk = big * (1 - cv[..., None] * 0.7) + np.array([255, 0, 0], np.float32) * cv[..., None] * 0.7
        Image.fromarray(chk.clip(0, 255).astype(np.uint8)).save(out / f'{s[1:]}_{p}.png')
    (out / 'report.json').write_text(json.dumps(report, indent=1))
    for k, v in report.items():
        print(k, 'bars rows', v['bars'], 'leftover', len(v['leftover']), v['leftover'][:6], 'low', v['low'])


# ------------------------------------------------------------------ art of the pages
ART_PROMPT = {
    'girl': ('photorealistic portrait of a confident woman with tall swept-up lavender hair and a high white pointed '
             'collar, bronze skin, green eye shadow, wearing a white t-shirt with a green skull print and blue jeans, '
             'studio rim light, sharp focus, highly detailed skin and fabric'),
    'cabinet': ('photorealistic product photo of a tall upright arcade cabinet with purple and green fantasy side art, '
                'a lit marquee, a glowing monitor showing a game, a control panel with joysticks and buttons, glossy '
                'plastic and metal, dramatic light, sharp focus, highly detailed'),
}
ART_STRENGTH = {'girl': 0.4, 'cabinet': 0.35}
PIC_PROMPT = {
    7: ('photorealistic tropical beach postcard, sunny blue sky with clouds, palm trees, white sand, fantasy heroes '
        'relaxing in swimwear, a muscular blond man in red floral shorts, a woman in a bikini lying on a striped towel '
        'with sunglasses, an elf girl with a beach ball, a dreadlocked man with a drink, cinematic, sharp focus, '
        'highly detailed skin, hair and fabric'),
    8: ('photorealistic pool party at a luxury villa, turquoise swimming pool with a volleyball net, hills and the sea '
        'behind, fantasy heroes in swimwear, a woman in a yellow bikini with tall lavender hair and sunglasses, a '
        'jester, a viking on a purple float ring, an egyptian warrior, cinematic, sharp focus, highly detailed'),
}


def text_mask1(pf):
    """1x coverage of the fitted lettering (from its 4x layer)."""
    return np.asarray(Image.fromarray(text_cov4(pf)).resize((512, 384), Image.BOX), np.float32)


def fill_holes(m):
    import cv2
    h, w = m.shape
    ff = np.zeros((h + 2, w + 2), np.uint8); ff[1:-1, 1:-1] = m.astype(np.uint8)
    cv2.floodFill(ff, None, (0, 0), 2)
    return (ff[1:-1, 1:-1] != 2)


def overlay_mask(rgb, pl, t1):
    """Pixels of a page that are not the shared background and not its lettering: figures, cabinets, logos."""
    import cv2
    d = np.abs(rgb - pl).max(-1) > 30
    tm = cv2.dilate((t1 > 0.05).astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
    m = (d & ~tm).astype(np.uint8)
    m = cv2.morphologyEx(m, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
    m = cv2.morphologyEx(m, cv2.MORPH_CLOSE, np.ones((5, 5), np.uint8))
    m = fill_holes(m).astype(np.uint8)
    n, lab, st, _ = cv2.connectedComponentsWithStats(m, 8)
    return np.isin(lab, [i for i in range(1, n) if st[i, 4] >= 40])


def components(mask):
    import cv2
    n, lab = cv2.connectedComponents(mask.astype(np.uint8), connectivity=8)
    return [(i, None, lab == i) for i in range(1, n)]


def notext(rgb, pl, t1, ovl):
    """The page with its lettering painted out: plate under the background, inpainting over figures."""
    import cv2
    tm = cv2.dilate((t1 > 0.03).astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
    o = rgb.copy()
    o[tm & ~ovl] = pl[tm & ~ovl]
    hole = (tm & ovl).astype(np.uint8)
    if hole.any():
        o = cv2.inpaint(o.clip(0, 255).astype(np.uint8), hole, 3, cv2.INPAINT_TELEA).astype(np.float32)
    return o


def mask4(m1, sigma=1.2):
    """A 1x mask enlarged to a smooth, crisp 4x alpha (no stair steps, ~1 texel edge)."""
    import cv2
    a = cv2.GaussianBlur(m1.astype(np.float32), (0, 0), 0.7)
    a = cv2.resize(a, (m1.shape[1] * 4, m1.shape[0] * 4), interpolation=cv2.INTER_CUBIC)
    a = np.clip((a - 0.5) * 2.5 + 0.5, 0, 1)
    return cv2.GaussianBlur(a, (0, 0), sigma)


def art_layers(s, p, rows, pl, pf):
    """(kind, bbox(y0,y1,x0,x1) at 1x, 1x mask) of the overlay pieces of a page."""
    rgb = P.page(P.page_keys(s, rows)[p])
    t1 = text_mask1(pf)
    ovl = overlay_mask(rgb, pl, t1)
    out = []
    logo = np.zeros_like(ovl)
    for i, sl, m in components(ovl):
        ys, xs = np.nonzero(m)
        cy, cx = ys.mean(), xs.mean()
        if p == 4:
            out.append(('midway', m))
        elif cy < 80 and cx > 130 and ys.max() < 110:
            logo |= m
        else:
            out.append(('girl' if s == '/contest' else 'cabinet', m))
    if logo.any():
        out.append(('logo', logo))
    # merge pieces of one kind
    merged = {}
    for k, m in out:
        merged[k] = merged.get(k, np.zeros_like(m)) | m
    return rgb, t1, ovl, merged


def art_bbox(m):
    ys, xs = np.nonzero(m)
    return (int(max(0, ys.min() - 12)), int(min(384, ys.max() + 13)), int(max(0, xs.min() - 12)), int(min(512, xs.max() + 13)))


def stage_art(a):
    """SDXL redraw of the figures / cabinets (one crop each, shared seed per kind) and the two beach pictures."""
    import hd_scene_retire_sd as SD
    from gpu_lock import gpu_lock
    rows = P.catalog(); pl = np.load(WORK / 'plate1x_raw.npy')   # masks and coverage: the plain median
    fits = json.loads((WORK / 'fits.json').read_text())
    out = WORK / 'art'; out.mkdir(parents=True, exist_ok=True)
    jobs = []
    for k, pf in sorted(fits.items()):
        s, p = k.split(':'); p = int(p)
        if p not in P.ART_PAGES[s]:
            continue
        rgb, t1, ovl, parts = art_layers(s, p, rows, pl, pf)
        clean = notext(rgb, pl, t1, ovl)
        for kind, m in parts.items():
            if kind not in ART_PROMPT:
                continue
            y0, y1, x0, x1 = art_bbox(m)
            jobs.append((f'{s[1:]}_{p}_{kind}', kind, clean[y0:y1, x0:x1], (y0, y1, x0, x1)))
    pk = P.page_keys('/contest', rows)
    pics = []
    for p in P.PICTURE_PAGES['/contest']:
        rgb = P.page(pk[p])
        pics.append((p, rgb))
    meta = {}
    with gpu_pipe() as pipe:
        for name, kind, crop, bb in jobs:
            f = out / f'{name}.png'
            meta[name] = dict(kind=kind, bbox=bb)
            if f.exists() and not a.force:
                continue
            r4, base4 = sdxl_4x(pipe, crop, ART_PROMPT[kind], strength=ART_STRENGTH[kind], seed=11, tile=0.55, cny=0.6, lock_sigma=6.0)
            ok, m = SD.gate(r4, crop, min_ncc=0.88)
            if not ok:
                print('art gate failed -> model upscale', name, m, flush=True); r4 = base4
            Image.fromarray(r4.clip(0, 255).astype(np.uint8)).save(f)
            print('art', name, ok, m, flush=True)
        for p, rgb in pics:
            f = out / f'picture_{p}.png'
            if f.exists() and not a.force:
                continue
            src = picture_clean(p, rgb)
            r4, base4 = sdxl_4x(pipe, src, PIC_PROMPT[p], strength=0.42, seed=5, tile=0.55, cny=0.6, lock_sigma=6.0)
            ok, m = SD.gate(r4, src, min_ncc=0.88)
            if not ok:
                print('picture gate failed -> model upscale', p, m, flush=True); r4 = base4
            Image.fromarray(r4.clip(0, 255).astype(np.uint8)).save(f)
            Image.fromarray(base4.clip(0, 255).astype(np.uint8)).save(out / f'picture_{p}_base4.png')
            print('picture', p, ok, m, flush=True)
    (out / 'meta.json').write_text(json.dumps(meta, indent=1))


# ---- beach pictures: titles, signatures, postmark and stamp
PIC_TITLE = {7: dict(text='Welcome to', text2='paradise!', font='KaushanScript-Regular.ttf'),
             8: dict(text='Welcome to the Party!', font='ComicNeue-Bold.ttf')}


def white_title_mask(rgb, box):
    """Bright near-white lettering inside box (y0, y1, x0, x1)."""
    y0, y1, x0, x1 = box
    m = np.zeros(rgb.shape[:2], bool)
    sub = rgb[y0:y1, x0:x1]
    m[y0:y1, x0:x1] = (sub.min(-1) > 175) & (np.ptp(sub, -1) < 70)
    return m


def dark_strokes(rgb, box, thr=38):
    """Coverage of thin dark strokes (signatures, postmark lines) in box against a median-filtered background."""
    import cv2
    y0, y1, x0, x1 = box
    l = rgb[..., :3] @ np.array([.299, .587, .114], np.float32)
    bg = cv2.medianBlur(l.clip(0, 255).astype(np.uint8), 7).astype(np.float32)
    c = np.clip((bg - l - 8) / thr, 0, 1)
    out = np.zeros_like(c); out[y0:y1, x0:x1] = c[y0:y1, x0:x1]
    return out


PIC_BOXES = {
    # y0, y1, x0, x1 at 1x
    7: dict(title=[(8, 50, 25, 188), (8, 50, 242, 400)], strokes=(25, 142, 292, 490), stamp=(5, 95, 415, 495)),
    8: dict(title=[(325, 370, 205, 495)]),
}


def picture_clean(p, rgb):
    import cv2
    b = PIC_BOXES[p]
    m = np.zeros(rgb.shape[:2], bool)
    for box in b['title']:
        m |= white_title_mask(rgb, box)
    hole = cv2.dilate(m.astype(np.uint8), np.ones((3, 3), np.uint8))
    if 'strokes' in b:
        st = dark_strokes(rgb, b['strokes'])
        st[b['stamp'][0]:b['stamp'][1], b['stamp'][2]:b['stamp'][3]] = 0
        hole |= cv2.dilate((st > 0.25).astype(np.uint8), np.ones((3, 3), np.uint8))
    return cv2.inpaint(rgb.clip(0, 255).astype(np.uint8), hole, 4, cv2.INPAINT_TELEA).astype(np.float32)


# ------------------------------------------------------------------ /retire world set
BANNER_WEAPON = {   # the side panels of each class banner ("<character>_BANNER" on the rotunda pillars)
    'db1a0fc2d44e6df0': 'two crossed arrows with green fletching and leaves', '092a757d6b0544df': 'a long steel sword',
    '2f8ad039d36af495': 'a red-handled steel war hammer', '7160b74e19d292dc': 'a green spiked jester bomb with orange flames',
    '8c3c790e06e44f44': 'a spiked steel morning star mace', '488d6ca8b4568253': 'a glowing green crystal magic staff',
    '3297ca0001b93ab0': 'a double-bladed steel battle axe', '67a14d48d015ef51': 'a golden falcon-headed sceptre',
}
BANNER_PROMPT = ('three hanging medieval cloth banners side by side with scalloped tops, aged cream linen, {w} painted on '
                 'the left and right banners, a grey heraldic beast emblem on the middle banner, a red woven ornamental '
                 'border at the bottom, painted fabric, folds, fine weave, photorealistic, sharp focus, highly detailed')
STONE = {   # 1x key: (prompt subject, tiles)
    '27b8cb9b0cac9115': 'cracked grey stone slabs with green moss in the joints',
    '910a7c0a126ce011': 'cracked grey stone slabs with green moss in the joints',
    'e34404054d054b07': 'a carved spiral stone relief above a cracked sandstone ledge',
    'dca16da0a73e7af4': 'rough rubble of rounded stones',
    'ba97c15df6bc9a3d': 'a carved dark granite relief of a muscular titan',
    '8bda1c0aaf5166cc': 'a carved sandstone frieze with small balusters',
    'f61b1a5c190643c9': 'cracked pale sandstone',
    '3ea24023c26436fa': 'four pale cracked marble floor tiles with dark grout',
    '6a9198ed66057136': 'a carved diamond-shaped sandstone ornament',
}
SKY = [(('0091364c286c4060', 'aa9c9318e37118c6'), True,
        'epic panoramic fantasy landscape at dawn, a wide river flowing between green forested mountains, bright '
        'sunrise glow, blue sky with soft clouds, matte painting, photorealistic, highly detailed'),
       (('f5c3d7abc203b546', '5cf27363b16afc54'), False,
        'panoramic hellish volcanic sea at dusk, black lava rocks with burning fires, towering plumes of black smoke and '
        'flame, glowing red-orange sky reflected in molten water, dark fantasy matte painting, highly detailed')]


def retire_rows():
    return [r for r in P.catalog() if '/retire' in r['dirs']]


def rgba1(key):
    return P.original(key).astype(np.float32)


def seamless_3x3(m4, h4, w4, margin):
    """Centre block of a 3 x 3 mosaic render made to tile: its left / top margins are cross-faded into the
    right / bottom copies' (which continue its right / bottom edges)."""
    blk = lambda r, c: m4[r * h4:(r + 1) * h4, c * w4:(c + 1) * w4].copy()
    C, R, B, BR = blk(1, 1), blk(1, 2), blk(2, 1), blk(2, 2)
    ramp = np.linspace(0, 1, margin, dtype=np.float32)
    def hfix(X, Y):            # X's left margin -> Y's left margin (Y is X's right neighbour copy)
        X[:, :margin] = Y[:, :margin] * (1 - ramp)[None, :, None] + X[:, :margin] * ramp[None, :, None]
        return X
    C = hfix(C, R); B = hfix(B, BR)
    C[:margin] = B[:margin] * (1 - ramp)[:, None, None] + C[:margin] * ramp[:, None, None]
    return C


def alpha4(a1):
    """Cut-out alpha (two-level) enlarged to a crisp, anti-aliased 4x edge."""
    return mask4(a1 > 127, sigma=0.9) * 255


def fx4(rgba):
    """Soft smoke frames: premultiplied Lanczos 4x, lightly smoothed (no detail to invent; no SDXL)."""
    import cv2
    a = rgba[..., 3:] / 255.0
    pm = np.dstack([rgba[..., :3] * a, a * 255])
    h, w = rgba.shape[:2]
    up = cv2.resize(pm, (w * 4, h * 4), interpolation=cv2.INTER_LANCZOS4)
    up = cv2.GaussianBlur(up, (0, 0), 1.0)
    A = np.clip(up[..., 3], 0, 255)
    rgb = np.where(A[..., None] > 0.5, up[..., :3] / np.maximum(A[..., None] / 255.0, 1e-3), 0)
    return np.dstack([np.clip(rgb, 0, 255), A])


def stage_retire(a):
    import cv2
    import hd_scene_retire_sd as SD
    from gpu_lock import gpu_lock
    out = WORK / 'world'; out.mkdir(parents=True, exist_ok=True)
    rows = retire_rows()
    log = {}
    lf = out / 'results.json'
    if lf.exists():
        log = json.loads(lf.read_text())

    def save(key, rgba4, method, metrics=None):
        Image.fromarray(rgba4.clip(0, 255).astype(np.uint8), 'RGBA').save(out / f'{key}.png')
        log[key] = dict(method=method, **(metrics or {}))
        lf.write_text(json.dumps(log, indent=1))
        print(key, method, metrics or '', flush=True)

    def todo(k):
        return a.force or not (out / f'{k}.png').exists()

    only = set(a.only.split(',')) if a.only else None
    # 59 of the 69 keys are shared with /lvladv and redrawn by hd_scene_lvladv.py (one source per key in the pack);
    # --shared redraws them here too (fallback only)
    lvl = {r['key'] for r in rows if '/lvladv' in r['dirs']}
    want = lambda k: (only is None or k in only) and (a.shared or k not in lvl)
    with gpu_pipe() as pipe:
        # banners: cut-outs, one seed for all so the shared middle panel matches
        for k, wpn in BANNER_WEAPON.items():
            if not (want(k) and todo(k)):
                continue
            s1 = rgba1(k); rgb = s1[..., :3].copy()
            m = s1[..., 3] > 127
            rgb[~m] = cv2.inpaint(rgb.astype(np.uint8), (~m).astype(np.uint8), 3, cv2.INPAINT_TELEA)[~m]
            r4, base4 = sdxl_4x(pipe, rgb, BANNER_PROMPT.format(w=wpn), strength=0.42, seed=21, tile=0.55, cny=0.6, lock_sigma=6.0)
            ok, mt = SD.gate(r4, rgb, min_ncc=0.9)
            save(k, np.dstack([r4 if ok else base4, alpha4(s1[..., 3])]), 'sdxl' if ok else 'model', mt)
        # skies: panoramas redrawn as one picture and split (the river sky wraps around the rotunda)
        for keys, wraps, prompt in SKY:
            if not any(want(k) and todo(k) for k in keys):
                continue
            A, B = (rgba1(k)[..., :3] for k in keys)
            mosaic = np.concatenate([A, B, A, B] if wraps else [A, B], 1)
            r4, base4 = sdxl_4x(pipe, mosaic, prompt, strength=a.sky_strength, seed=31, tile=0.5, cny=0.4, lock_sigma=8.0)
            ok, mt = SD.gate(r4, mosaic, min_ncc=0.9)
            r4 = r4 if ok else base4
            W = A.shape[1] * 4
            Ao, Bo = r4[:, :W].copy(), r4[:, W:2 * W].copy()
            if wraps:      # B -> A seam: A's left margin cross-faded into the copy of A that follows B
                n = 96; ramp = np.linspace(0, 1, n, dtype=np.float32)[None, :, None]
                Ao[:, :n] = r4[:, 2 * W:2 * W + n] * (1 - ramp) + Ao[:, :n] * ramp
            op = np.full(Ao.shape[:2] + (1,), 255, np.float32)
            save(keys[0], np.dstack([Ao, op]), 'sdxl_panorama' if ok else 'model_panorama', mt)
            save(keys[1], np.dstack([Bo, op]), 'sdxl_panorama' if ok else 'model_panorama', mt)
        # stone: tiling ones redrawn as a 3 x 3 mosaic and made seamless; the others alone
        import hd_world_batch as WB
        for k, subj in STONE.items():
            if not (want(k) and todo(k)):
                continue
            s1 = rgba1(k)[..., :3]; h, w = s1.shape[:2]
            tiles = WB.is_tiling(s1 / 255.0)
            prompt = f'seamless texture of {subj}, photorealistic, weathered, sharp focus, highly detailed'
            src = np.tile(s1, (3, 3, 1)) if tiles else s1
            r4, base4 = sdxl_4x(pipe, src, prompt, strength=0.42, seed=41, tile=0.6, cny=0.5, lock_sigma=6.0)
            ok, mt = SD.gate(r4, src, min_ncc=0.9)
            r4 = r4 if ok else base4
            if tiles:
                r4 = seamless_3x3(r4, h * 4, w * 4, max(8, min(h, w)))
                mt['seam'] = round(WB.seam_ratio(r4 / 255.0), 3)
            save(k, np.dstack([r4, np.full((h * 4, w * 4), 255, np.float32)]), ('sdxl' if ok else 'model') + ('_tiled' if tiles else ''), mt)
        # item textures shared with the levels (/items/level*): object recipe, light SDXL at 8x working size
        for r in rows:
            k = r['key']
            if k in BANNER_WEAPON or k in STONE or any(k in ks for ks, _, _ in SKY) or not (want(k) and todo(k)):
                continue
            s1 = rgba1(k)
            if r['width'] == 32 and r['height'] == 16 and s1[..., 3].min() < 250:
                save(k, fx4(s1), 'fx_smooth'); continue
            rgb = s1[..., :3]; h, w = rgb.shape[:2]
            base4 = SD.colour_lock(SD.upscale_model(rgb, '4xTextureDAT2_otf.safetensors'),
                                   cv2.resize(rgb, (w * 4, h * 4), interpolation=cv2.INTER_LANCZOS4), 3.0)
            res, meth, mt = base4, 'dat2', {}
            if max(h, w) > 32:
                big = cv2.resize(base4, (w * 16, h * 16), interpolation=cv2.INTER_LANCZOS4)
                r = SD.img2img(pipe, big, 'photorealistic fantasy creature skin and fabric texture, sharp, highly detailed',
                               0.3, tile=0.7, cny=0.5, seed=51, size=(w * 16, h * 16))
                r = cv2.resize(r, (w * 4, h * 4), interpolation=cv2.INTER_AREA)
                r = SD.colour_lock(r, base4, 3.0)
                ok, mt = SD.gate(r, rgb, min_ncc=0.93, max_drift=8)
                if ok:
                    res, meth = r, 'sdxl_light'
            save(k, np.dstack([res, np.full((h * 4, w * 4), 255, np.float32)]), meth, mt)


# ------------------------------------------------------------------ page composition
PLATE_PICK = WORK / 'plate' / 'plate_pick.png'           # copied from the chosen plate_st*_s*.png
LOGO_SRC = ROOT / 'assets/hud_custom/fb09ba54597046e1_source.png'   # the game's HD title logo (menu / attract)


def logo_layer(m1):
    """The HD title logo fitted (aspect kept, centred) over the old logo's box; RGBA 4x page layer."""
    ys, xs = np.nonzero(m1)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    im = Image.open(LOGO_SRC).convert('RGBA')
    bb = im.getbbox(); im = im.crop(bb)
    H = (y1 - y0) * 4 * 1.3; W = (x1 - x0) * 4 * 1.0
    f = min(H / im.height, W / im.width)
    im = im.resize((max(1, int(im.width * f)), max(1, int(im.height * f))), Image.LANCZOS)
    lay = Image.new('RGBA', (2048, 1536), (0, 0, 0, 0))
    cx, cy = (x0 + x1) * 2, (y0 + y1) * 2
    lay.alpha_composite(im, (int(cx - im.width / 2), max(0, int(cy - im.height / 2))))
    return np.asarray(lay, np.float32)


def midway_layer(rgb, m1):
    """Midway logo redrawn: the red mark as a smooth traced shape, MIDWAY re-set in Liberation Sans Bold (oblique)."""
    import cv2
    ys, xs = np.nonzero(m1)
    y0, y1, x0, x1 = ys.min() - 2, ys.max() + 3, xs.min() - 2, xs.max() + 3
    sub = rgb[y0:y1, x0:x1]
    red = np.clip((sub[..., 0] - np.maximum(sub[..., 1], sub[..., 2]) - 25) / 90, 0, 1)
    white = np.clip((sub.min(-1) - 120) / 90, 0, 1)
    lay = np.zeros((1536, 2048, 4), np.float32)
    # red mark
    r4 = cv2.resize(cv2.GaussianBlur(red, (0, 0), 0.6), ((x1 - x0) * 4, (y1 - y0) * 4), interpolation=cv2.INTER_CUBIC)
    r4 = cv2.GaussianBlur(np.clip((r4 - 0.45) * 3 + 0.5, 0, 1), (0, 0), 0.8)
    col = np.median(sub[red > 0.8], 0) if (red > 0.8).any() else np.array([200, 30, 50], np.float32)
    g = np.linspace(1.12, 0.85, r4.shape[0], dtype=np.float32)[:, None, None]
    lay[y0 * 4:y1 * 4, x0 * 4:x1 * 4, :3] = np.clip(col[None, None] * g, 0, 255)
    lay[y0 * 4:y1 * 4, x0 * 4:x1 * 4, 3] = r4 * 255
    # MIDWAY in a real font, sheared to the original slant, fitted to the white coverage
    best = (-1,)
    import cv2 as _c
    for px in [v / 4 for v in range(20, 60)]:
        for sh in (0.12, 0.18, 0.24, 0.3):
            c4, _ = T.render('s', 'MIDWAY', px, 1.0)
            hh, ww = c4.shape
            M = np.float32([[1, -sh, sh * hh], [0, 1, 0]])
            c4s = _c.warpAffine(c4, M, (int(ww + sh * hh) + 2, hh))
            t = T.reduce(c4s, 0, 0)
            if t.shape[0] >= white.shape[0] or t.shape[1] >= white.shape[1]:
                continue
            r = _c.matchTemplate(white.astype(np.float32), t, _c.TM_CCORR_NORMED)
            _, v, _, l = _c.minMaxLoc(r)
            if v > best[0]:
                best = (v, c4s, l)
    v, c4s, l = best
    X, Y = (x0 + l[0]) * 4, (y0 + l[1]) * 4
    h, w = c4s.shape
    a_ = lay[Y:Y + h, X:X + w, 3:] / 255.0
    cw = c4s[..., None]
    lay[Y:Y + h, X:X + w, :3] = lay[Y:Y + h, X:X + w, :3] * a_ * (1 - cw) / np.maximum(a_ * (1 - cw) + cw, 1e-6) + 255 * cw / np.maximum(a_ * (1 - cw) + cw, 1e-6)
    lay[Y:Y + h, X:X + w, 3] = np.maximum(lay[Y:Y + h, X:X + w, 3], c4s * 255)
    print('midway text fit', round(v, 3))
    return lay


def art_layer(name, bb, m1):
    f = WORK / 'art' / f'{name}.png'
    img = np.asarray(Image.open(f).convert('RGB'), np.float32)
    y0, y1, x0, x1 = bb
    lay = np.zeros((1536, 2048, 4), np.float32)
    lay[y0 * 4:y1 * 4, x0 * 4:x1 * 4, :3] = img
    lay[..., 3] = mask4(m1) * 255
    return lay


def picture_page(p, rgb):
    """Beach picture: SDXL image + stamp (model upscale) + crisp signatures / postmark + re-set title."""
    import cv2
    img = np.asarray(Image.open(WORK / 'art' / f'picture_{p}.png').convert('RGB'), np.float32)
    base = np.asarray(Image.open(WORK / 'art' / f'picture_{p}_base4.png').convert('RGB'), np.float32)
    b = PIC_BOXES[p]
    if 'stamp' in b:
        y0, y1, x0, x1 = b['stamp']
        m = np.zeros((384, 512), np.float32); m[y0 + 2:y1 - 2, x0 + 2:x1 - 2] = 1
        a = cv2.GaussianBlur(cv2.resize(m, (2048, 1536), interpolation=cv2.INTER_LINEAR), (0, 0), 3)[..., None]
        img = img * (1 - a) + base * a
    if 'strokes' in b:
        st = dark_strokes(rgb, b['strokes'])
        y0, y1, x0, x1 = b['stamp']; st[y0:y1, x0:x1] = 0
        tm = np.zeros((384, 512), np.uint8)
        for box in b['title']:                             # the old title's dark rim is not a stroke
            tm |= white_title_mask(rgb, box).astype(np.uint8)
        st[cv2.dilate(tm, np.ones((7, 7), np.uint8)) > 0] = 0
        st[st < 0.25] = 0
        s4 = cv2.resize(cv2.GaussianBlur(st, (0, 0), 0.5), (2048, 1536), interpolation=cv2.INTER_CUBIC)
        s4 = cv2.GaussianBlur(np.clip((s4 - 0.3) * 2.2, 0, 1), (0, 0), 0.7)[..., None]
        img = img * (1 - s4) + np.array([22, 20, 28], np.float32) * s4
    # title
    cov = np.zeros((384, 512), np.float32)
    for (y0, y1, x0, x1) in b['title']:
        sub = rgb[y0:y1, x0:x1]
        cov[y0:y1, x0:x1] = np.clip((sub.min(-1) - 150) / 70, 0, 1) * (np.ptp(sub, -1) < 80)
    t = PIC_TITLE[p]
    style = 'k' if 'Kaushan' in t['font'] else 'c'
    t4 = np.zeros((1536, 2048), np.float32)
    texts = [t['text']] + ([t['text2']] if 'text2' in t else [])
    for text, box in zip(texts, b['title']):
        y0, y1, x0, x1 = box     # each title part is fitted inside its own box
        f = T.fit(cov, style, text, sizes=[v / 4 for v in range(48, 180)], region=(max(0, y0 - 4), min(384, y1 + 4), max(0, x0 - 4), min(512, x1 + 4)))
        ws = T.refine_words(cov, style, text, f)
        for w, st_, X, Y, _ in ws:
            c4, _ = T.render(st_, w, f[1], f[2])
            X, Y = int(round(X)), int(round(Y)); h, ww = c4.shape
            t4[Y:Y + h, X:X + ww] = np.maximum(t4[Y:Y + h, X:X + ww], c4[:1536 - Y, :2048 - X])
        print('title', p, text, round(f[0], 3), f[1])
    sh = np.roll(np.roll(cv2.GaussianBlur(t4, (0, 0), 3.0), 4, 0), 4, 1) * 0.75
    img = img * (1 - sh[..., None]) + np.array([10, 10, 30], np.float32) * sh[..., None]
    img = img * (1 - t4[..., None]) + 250 * t4[..., None]
    return img


def harmonise(fits):
    """The two sets share strip textures with identical lettering: a /contest2 line with the same text at (nearly) the
    same place as on the same /contest page takes that fit, so the shared textures come out the same bytes."""
    n = 0
    for k, pf in fits.items():
        if not k.startswith('/contest2:'):
            continue
        ref = fits.get('/contest:' + k.split(':')[1])
        if not ref:
            continue
        for i, it in enumerate(pf['items']):
            for r in ref['items']:
                if r['text'] == it['text'] and abs(r['x'] - it['x']) <= 3 and abs(r['y'] - it['y']) <= 3:
                    pf['items'][i] = r; n += 1; break
    print('harmonised lines', n)
    return fits


def stage_pages(a):
    rows = P.catalog(); pl = np.load(WORK / 'plate1x_raw.npy')   # masks and coverage: the plain median
    fits = harmonise(json.loads((WORK / 'fits.json').read_text()))
    plate4 = np.asarray(Image.open(PLATE_PICK).convert('RGB'), np.float32)
    out = WORK / 'tiles'; out.mkdir(parents=True, exist_ok=True)
    sheets = WORK / 'sheets'; sheets.mkdir(parents=True, exist_ok=True)
    written = {}
    for s in P.SETS:
        pk = P.page_keys(s, rows)
        for p in range(len(pk)):
            if p in P.PICTURE_PAGES[s]:
                img = picture_page(p, P.page(pk[p]))
            else:
                pf = fits[f'{s}:{p}']
                rgb, t1, ovl, parts = art_layers(s, p, rows, pl, pf)
                img = plate4.copy()
                for kind, m in parts.items():
                    if p not in P.ART_PAGES[s] and kind != 'midway':
                        print('ignored stray overlay on a text page', s, p, kind, int(m.sum()))
                        continue
                    if kind == 'midway':
                        img = over(img, midway_layer(rgb, m))
                    elif kind == 'logo':
                        img = over(img, logo_layer(m))
                    else:
                        name = f'{s[1:]}_{p}_{kind}'
                        img = over(img, art_layer(name, art_bbox(m), m))
                t4 = text_cov4(pf)
                cov1 = P.coverage(rgb, pl, P.ink_colour(rgb) if p in P.TEXT_PAGES[s] else P.INK)
                bars, _ = rules(cov1, t4) if p in P.TEXT_PAGES[s] else (np.zeros_like(t4), [])
                img = over(img, lettering(np.maximum(t4, bars)))
            img = img.clip(0, 255).astype(np.uint8)
            Image.fromarray(img).save(sheets / f'{s[1:]}_{p}.jpg', quality=92)
            for key, tile in zip(pk[p], P.split(img)):
                if key in written:
                    d = np.abs(written[key].astype(int) - tile.astype(int)).max()
                    print('shared texture', key, 'max difference to its first page', d)
                    continue
                written[key] = tile
                Image.fromarray(tile).save(out / f'{key}.png')
            print('page', s, p, flush=True)


# ------------------------------------------------------------------ pack + preview
def stage_pack(a):
    """Pack-ready copies: retire set -> out/world (jpg opaque, png cut-out); sweepstakes pages -> out/hud (png, the
    HUD layer draws them as blits) and out/world as jpg (the world renderer prepares them too, trace-verified)."""
    rows = {r['key']: r for r in P.catalog()}
    world, hud = OUT / 'world', OUT / 'hud'
    for d in (world, hud):
        d.mkdir(parents=True, exist_ok=True)
    idx_w, idx_h = {}, {}

    def check(k, im):
        r = rows[k]
        assert im.size == (r['width'] * 4, r['height'] * 4), (k, im.size)

    for f in sorted((WORK / 'world').glob('*.png')):
        k = f.stem; im = Image.open(f).convert('RGBA'); check(k, im)
        if np.asarray(im)[..., 3].min() == 255:
            im.convert('RGB').save(world / f'{k}.jpg', quality=92, subsampling=0); idx_w[k] = 'jpg'
        else:
            im.save(world / f'{k}.png', optimize=True); idx_w[k] = 'png'
    for f in sorted((WORK / 'tiles').glob('*.png')):
        k = f.stem; im = Image.open(f).convert('RGB'); check(k, im)
        im.save(hud / f'{k}.png', optimize=True); idx_h[k] = 'png'
        if a.world_pages:
            im.save(world / f'{k}.jpg', quality=92, subsampling=0); idx_w[k] = 'jpg'
    for d, idx in ((world, idx_w), (hud, idx_h)):
        (d / 'index.txt').write_bytes(''.join(f'{k} {v}\n' for k, v in sorted(idx.items())).encode('ascii'))
    print('world', len(idx_w), 'hud', len(idx_h))


def stage_preview(a):
    """Before / after sheets (<= 1600 px wide) in build/agent_retire/previews/."""
    PREV.mkdir(parents=True, exist_ok=True)
    rows = P.catalog()
    for s in P.SETS:
        pk = P.page_keys(s, rows)
        for p in range(len(pk)):
            f = WORK / 'sheets' / f'{s[1:]}_{p}.jpg'
            if not f.exists():
                continue
            before = Image.fromarray(P.page(pk[p]).astype(np.uint8)).resize((800, 600), Image.NEAREST)
            after = Image.open(f).resize((800, 600), Image.LANCZOS)
            im = Image.new('RGB', (1600, 600)); im.paste(before, (0, 0)); im.paste(after, (800, 0))
            im.save(PREV / f'{s[1:]}_{p}_before_after.jpg', quality=88)
            # 1:1 detail crop of the 4x page beside the arcade texels enlarged to the same size
            big = Image.open(f); cx, cy = 600, 500
            d_after = big.crop((cx, cy, cx + 800, cy + 600))
            d_before = Image.fromarray(P.page(pk[p]).astype(np.uint8)).crop((cx // 4, cy // 4, cx // 4 + 200, cy // 4 + 150)).resize((800, 600), Image.NEAREST)
            im = Image.new('RGB', (1600, 600)); im.paste(d_before, (0, 0)); im.paste(d_after, (800, 0))
            im.save(PREV / f'{s[1:]}_{p}_detail_1to1.jpg', quality=88)
    # retire set: originals (nearest 4x) beside the results, 8 per sheet
    keys = sorted(f.stem for f in (WORK / 'world').glob('*.png'))
    big_keys = [k for k in keys if max(Image.open(WORK / 'world' / f'{k}.png').size) >= 512]
    small = [k for k in keys if k not in big_keys]
    for n, group in enumerate([big_keys[i:i + 4] for i in range(0, len(big_keys), 4)] + [small[i:i + 24] for i in range(0, len(small), 24)]):
        cell = 400 if len(group) <= 4 else 200
        cols = 2 if len(group) <= 4 else 6
        rows_ = (len(group) + cols - 1) // cols
        im = Image.new('RGB', (cols * 2 * cell, rows_ * cell), (40, 0, 40))
        for i, k in enumerate(group):
            o = Image.fromarray(P.original(k)); r = Image.open(WORK / 'world' / f'{k}.png')
            f_ = cell / max(o.size)
            sz = (max(1, int(o.width * f_)), max(1, int(o.height * f_)))
            bg = lambda x: Image.alpha_composite(Image.new('RGBA', x.size, (90, 0, 90, 255)), x.convert('RGBA')).convert('RGB')
            im.paste(bg(o).resize(sz, Image.NEAREST), ((i % cols) * 2 * cell, (i // cols) * cell))
            im.paste(bg(r).resize(sz, Image.LANCZOS), ((i % cols) * 2 * cell + cell, (i // cols) * cell))
        im.save(PREV / f'retire_{n}_before_after.jpg', quality=88)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('stage')
    ap.add_argument('--only', default='')
    ap.add_argument('--seeds', default='')
    ap.add_argument('--strengths', default='')
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--shared', action='store_true', help='retire: also the keys shared with /lvladv')
    ap.add_argument('--sky-strength', type=float, default=0.6)
    ap.add_argument('--world-pages', action='store_true', help='pack: also put the sweepstakes pages in out/world')
    a = ap.parse_args()
    globals()['stage_' + a.stage](a)


if __name__ == '__main__':
    main()
