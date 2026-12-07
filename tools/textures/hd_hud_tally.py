"""End-of-round tally / shop page (game state 0x4011, /shop and /shop_lr) redrawn with SDXL (user 2026-11-28).

The page's art was only 4x-UltraSharpV2 upscales. This tool repaints, at the pack's 4x size, from the pack images:
  skull   the silver skull at the top of every column frame (the castle columns /shop#1,2,7,8, the narrow columns
          #3..6 and the empty frame #61): one skull painted once (RealVisXL V5 + xinsir ControlNet-Union promax, Canny
          for the arcade silhouette, Tile for its colours; SEL_PROMPT style of hd_hud_skull_jaw), mirrored about the
          frame axis, laid into each column through a traced skull mask (feathered one texel).
  pile    the treasure columns (#66 weapons and helmets, #69 coins, #59 / #52 skulls and bones): img2img over the
          whole pile, then a clean alpha: the traced silhouette of the arcade core and a smooth black drop shadow with
          the arcade's extent (the 4x image had a noisy dark speckled fringe); colours under the shadow are black.
  wraith  the hooded wraith of the centre column (#4 / select#37) repainted inside the frame (frame, sky and the
          bottom rows that meet the column base stay the pack image).
Every output keeps the 4x size and the catalogue key. Candidates: build/hdhud/tally/cand/<elem>/<key>_s<seed>.png (the picks are kept);
finished images: build/hdhud/tally/<key>.png (+ index.txt); hd_hud_pack.apply() puts them in.
  python -I tools/textures/gpu_lock.py -- <venv python> -I tools/textures/hd_hud_tally.py gen --elem skull --seeds 1,2,3
  python -I tools/textures/hd_hud_tally.py pick --elem skull --seed 2
The tally / name-entry font atlas (8493962f71827472) is re-set by hd_hud_tally_font.py (no GPU).
"""
import argparse, os, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
ORIG = ROOT / 'build/hdtex_full/originals'
PACK = ROOT / 'ready/hd_hud'
CAND = ROOT / 'build/hdhud/tally/cand'        # the picked candidates are kept here (gen writes new ones here too)
OUT = ROOT / 'build/hdhud/tally'
S = 4

# ---- column frames and their top skull -------------------------------------------------------------------------------
WIDE = ['e3e99a5f3a13e834', 'cfb72d1a89fdbcfd', '4d129fdb77cdac17', 'c58d2edc92b0a371', 'b6fa52f740326e60']   # 112 used
NARROW = ['3bad81ac76070e37', '1852af5f9c6179a6', '1b9378f1ad47bdc7']                                           # 64 wide
SKULL_SRC = 'e3e99a5f3a13e834'
SKULL_AXIS = {'wide': 56.0, 'narrow': 32.0}         # frame symmetry axis (texels)
SKULL_BOX = (40, 0, 72, 28)                          # painted crop of the wide frame (texels): x0, y0, x1, y1
SKULL_RES = (1024, 896)
SKULL_PROMPT = ('a menacing demonic chrome silver skull glaring down, heavy furrowed brow ridges, deep sunken eye sockets '
                'with fierce glowing ember-red eyes with white-hot cores, sharp cheekbones, nose cavity, a row of long '
                'sharp silver fangs, polished steel and silver gothic filigree, dark purple night sky background, '
                'symmetrical, sharp focus, highly detailed')
SKULL_NEG = ('blurry, soft, lowres, jpeg artifacts, text, watermark, cartoon, flat, deformed, asymmetric, cute, friendly, '
             'round eyes, googly eyes, purple smear, colour bleeding, frame, border')

# ---- treasure piles ------------------------------------------------------------------------------------------------
PILES = {
    'b9cb589d80e39c59': ('a towering heap of golden treasure: gold coins, golden knight helmets, gold swords and '
                         'daggers, shields, goblets and crowns, sparkling gems, rich detailed metal, warm torchlight, '
                         'dark fantasy treasure hoard, sharp focus, highly detailed'),
    '17d847d8d1c7c699': ('a huge heap of shiny gold coins with a few red rubies, every coin crisp with embossed faces and '
                         'rims, warm golden light, dark fantasy treasure hoard, sharp focus, highly detailed'),
    '32db18c67305f02e': ('a pile of pale human skulls and bones lit in cold violet light, some skulls with glowing green '
                         'eyes, dark fantasy catacomb, sharp focus, highly detailed'),
    'd6872379b450509e': ('a pile of pale human skulls and bones lit in cold violet light, dark fantasy catacomb, sharp '
                         'focus, highly detailed'),
}
PILE_NEG = ('blurry, soft, lowres, jpeg artifacts, text, watermark, cartoon, flat, melted, smeared, noise, frame, border, '
            'background scenery, sky')

# ---- wraith ----------------------------------------------------------------------------------------------------------
WRAITHS = {
    '1852af5f9c6179a6': ('a tall hooded wraith in long flowing ragged violet and purple robes standing in the dark, its '
                         'face hidden in the shadow of the hood with two glowing yellow eyes, skeletal hands clasped at '
                         'its chest, many deep vertical robe folds glowing faintly violet, dark gothic fantasy, '
                         'dramatic rim light, sharp focus, highly detailed'),
    '1b9378f1ad47bdc7': ('a tall hooded wraith in long flowing ragged dark violet robes standing in the dark, its face '
                         'hidden in the shadow of the hood with two glowing red eyes, skeletal hands clasped at its '
                         'chest, deep vertical robe folds, dark gothic fantasy, dramatic rim light, sharp focus, highly '
                         'detailed'),
}
WRAITH_NEG = ('blurry, soft, lowres, jpeg artifacts, smeared, watercolor, text, watermark, cartoon, face, skin, nose, '
              'mouth, extra arms, frame, border')
WRAITH_BOX = (7, 12, 57, 246)          # texels repainted inside the narrow frame (x0, y0, x1, y1); the rest stays


def pack_img(key):
    p = PACK / f'{key}.webp'
    if not p.exists():
        p = PACK / f'{key}.png'
    return np.asarray(Image.open(p).convert('RGBA'))


def orig(key):
    return np.asarray(Image.open(ORIG / f'{key}.png').convert('RGBA'))


def canny(im, lo=40, hi=110, blur=1.2):
    import cv2
    g = cv2.GaussianBlur(np.asarray(im.convert('L')), (0, 0), blur)
    e = cv2.Canny(g, lo, hi)
    return Image.fromarray(np.dstack([e] * 3))


def pipe():
    from hd_select_sdxl import pipe_load
    return pipe_load()


def run(p, prompt, neg, img, seed, strength, cn=0.55, tile=0.45, steps=40, cfg=6.0, blur=1.2):
    import torch
    W, H = img.size
    return p(prompt=prompt, negative_prompt=neg, image=img, control_image=[canny(img, blur=blur), img], control_mode=[3, 6],
             controlnet_conditioning_scale=[cn, tile], strength=strength, num_inference_steps=steps,
             guidance_scale=cfg, width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]


def flat(rgba, bg=(14, 10, 32)):
    a = rgba[..., 3:4].astype(np.float32) / 255.0
    return Image.fromarray((rgba[..., :3] * a + np.array(bg) * (1 - a)).round().astype(np.uint8))


# ---- skull -----------------------------------------------------------------------------------------------------------
def skull_crop():
    x0, y0, x1, y1 = SKULL_BOX
    im = pack_img(SKULL_SRC)[y0 * S:y1 * S, x0 * S:x1 * S]
    return flat(im).resize(SKULL_RES, Image.LANCZOS)


def gen_skull(p, seeds, strength):
    d = CAND / 'skull'; d.mkdir(parents=True, exist_ok=True)
    img = skull_crop()
    img.save(d / 'input.png')
    for s in seeds:
        run(p, SKULL_PROMPT, SKULL_NEG, img, s, strength, cn=0.6, tile=0.35).save(d / f'{SKULL_SRC}_s{s}.png')
        print('skull', s, flush=True)


def mirror(rgb, axis_px, feather_px):
    """Left half mirrored onto the right about axis_px (frame symmetry), cross-faded over feather_px."""
    a = rgb.astype(np.float32)
    W = a.shape[1]
    xs = np.arange(W)
    src = np.clip(np.round(2 * axis_px - 1 - xs).astype(int), 0, W - 1)
    m = a[:, src]
    w = np.clip((xs - axis_px) / feather_px + 0.5, 0, 1)[None, :, None]
    return a * (1 - w) + m * w


def skull_mask(res):
    """Skull silhouette in the crop (texels of SKULL_BOX): dome, cheeks, jaw and fangs, feathered one texel."""
    x0, y0, x1, y1 = SKULL_BOX
    k = res[0] / (x1 - x0)
    m = Image.new('L', res, 0); d = ImageDraw.Draw(m)
    ax = SKULL_AXIS['wide'] - x0
    P = lambda x, y: ((ax + x) * k, (y - y0) * k)
    d.ellipse([P(-7.6, -6.0), P(7.6, 12.0)], fill=255)                                 # cranium (cut by the top edge)
    d.polygon([P(-7.2, 6.0), P(7.2, 6.0), P(5.6, 15.0), P(3.4, 21.5), P(-3.4, 21.5), P(-5.6, 15.0)], fill=255)  # face, jaw
    return np.asarray(m.filter(ImageFilter.GaussianBlur(k * 0.8)), np.float32) / 255.0


def pick_skull(seed, bases=None):
    x0, y0, x1, y1 = SKULL_BOX
    r = Image.open(CAND / 'skull' / f'{SKULL_SRC}_s{seed}.png').convert('RGB')
    k = r.size[0] / (x1 - x0)
    rgb = mirror(np.asarray(r), (SKULL_AXIS['wide'] - x0) * k, 3 * k)
    m = skull_mask(r.size)
    import cv2
    core = cv2.erode((m > 0.5).astype(np.uint8), np.ones((int(3 * k) | 1, int(3 * k) | 1), np.uint8)).astype(np.float32)
    core[int((16.0 - y0) * k):] = 0                          # below the upper teeth only the bright fangs are taken
    core = cv2.GaussianBlur(core, (0, 0), k * 0.8)
    lum = rgb.mean(2)
    bright = np.clip((lum - 45) / 45, 0, 1)                # skull metal; the generated sky at the fringe is not taken
    bright = cv2.GaussianBlur(bright.astype(np.float32), (0, 0), k * 0.5)
    m = m * np.maximum(core, bright)
    w4, h4 = (x1 - x0) * S, (y1 - y0) * S
    rgb4 = np.asarray(Image.fromarray(rgb.clip(0, 255).astype(np.uint8)).resize((w4, h4), Image.LANCZOS), np.float32)
    m4 = np.asarray(Image.fromarray((m * 255).astype(np.uint8)).resize((w4, h4), Image.LANCZOS), np.float32)[..., None] / 255.0
    outs = {}
    for key in WIDE + NARROW:
        base = (bases[key] if bases and key in bases else pack_img(key)).astype(np.float32).copy()
        dx = int(round((SKULL_AXIS['wide' if key in WIDE else 'narrow'] - SKULL_AXIS['wide']) * S))
        X0 = x0 * S + dx
        reg = base[y0 * S:y1 * S, X0:X0 + w4]
        reg[..., :3] = reg[..., :3] * (1 - m4) + rgb4 * m4     # alpha stays the texture's own (its silhouette)
        outs[key] = base.clip(0, 255).round().astype(np.uint8)
    return outs


# ---- piles -----------------------------------------------------------------------------------------------------------
PILE_SCALE = 6                         # generation px per texel (128 x 256 -> 768 x 1536)


def pile_input(key):
    im = pack_img(key)
    o = orig(key)
    # bleed the core colour outward under the shadow so the model sees no black rim
    import cv2
    core = (o[..., 3] >= 200).astype(np.uint8)
    core4 = cv2.resize(core, (im.shape[1], im.shape[0]), interpolation=cv2.INTER_NEAREST)
    rgb = im[..., :3].astype(np.float32)
    c = core4.astype(np.float32)
    fill = rgb * c[..., None]
    for sig in (2, 4, 8, 16, 32):                       # normalised blur: nearby body colour spreads outward
        num = cv2.GaussianBlur(rgb * c[..., None], (0, 0), sig); den = cv2.GaussianBlur(c, (0, 0), sig)[..., None]
        hole = (fill.sum(2) == 0) & (den[..., 0] > 1e-3)
        fill[hole] = (num / np.maximum(den, 1e-6))[hole]
    near = cv2.GaussianBlur(c, (0, 0), 4 * S) > 0.02          # body colour only just outside the body, dark beyond
    fill = np.where(near[..., None], fill, np.array([18, 12, 6], np.float32))
    rgb = np.where(c[..., None] > 0, rgb, fill)
    h, w = o.shape[:2]
    return Image.fromarray(rgb.astype(np.uint8)).resize((w * PILE_SCALE, h * PILE_SCALE), Image.LANCZOS)


PILE_SET = {'b9cb589d80e39c59': (0.72, 0.4, 0.35), '17d847d8d1c7c699': (0.8, 0.3, 0.3),
            '32db18c67305f02e': (0.7, 0.4, 0.35), 'd6872379b450509e': (0.7, 0.4, 0.35)}   # strength, canny, tile


def gen_pile(p, keys, seeds, strength=None):
    d = CAND / 'pile'; d.mkdir(parents=True, exist_ok=True)
    for key in keys:
        img = pile_input(key)
        st, cn, tl = PILE_SET[key]
        for s in seeds:
            run(p, PILES[key], PILE_NEG, img, s, strength or st, cn=cn, tile=tl, blur=1.6).save(d / f'{key}_s{s}.png')
            print('pile', key, s, flush=True)


def pile_alpha(key, shape4):
    """Clean alpha at 4x: traced core silhouette + smooth black shadow of the arcade's extent. Returns (alpha, core)."""
    import cv2
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    o = orig(key).astype(np.float32)
    a = o[..., 3] / 255.0
    H, W = shape4
    up = cv2.resize(a, (W * 2, H * 2), interpolation=cv2.INTER_CUBIC)
    up = cv2.GaussianBlur(up, (0, 0), 1.6)
    core8 = (up >= 0.80).astype(np.float32)                       # the opaque body (the arcade shadow ramps below)
    core8 = cv2.morphologyEx(core8, cv2.MORPH_OPEN, np.ones((5, 5), np.uint8))   # drop isolated specks
    core = cv2.resize(cv2.GaussianBlur(core8, (0, 0), 0.9), (W, H), interpolation=cv2.INTER_AREA).clip(0, 1)
    ext = cv2.resize((a > 0).astype(np.float32), (W, H), interpolation=cv2.INTER_LINEAR)
    ext = cv2.GaussianBlur(ext, (0, 0), 3.0)
    shadow = cv2.GaussianBlur(core, (0, 0), 2.2 * S) * 1.6
    peak = float(np.percentile(a[(a > 0) & (a < 0.95)], 75)) if ((a > 0) & (a < 0.95)).any() else 0.0
    shadow = (shadow.clip(0, 1) * min(1.0, peak * 1.25) * (ext > 0.25)).clip(0, 1)
    alpha = np.maximum(core, shadow)
    return alpha, core


COLOUR_LOCK = {'32db18c67305f02e': 2.0, 'd6872379b450509e': 2.0}     # texels


def pick_pile(key, seed):
    r = Image.open(CAND / 'pile' / f'{key}_s{seed}.png').convert('RGB')
    o = orig(key)
    H, W = o.shape[0] * S, o.shape[1] * S
    rgb = np.asarray(r.resize((W, H), Image.LANCZOS), np.float32)
    if key in COLOUR_LOCK:                 # the bone piles drifted to saturated violet: low band from the pack image
        import cv2
        ref = np.asarray(pile_input(key).resize((W, H), Image.LANCZOS), np.float32)
        sg = COLOUR_LOCK[key] * S
        rgb = rgb - cv2.GaussianBlur(rgb, (0, 0), sg) + cv2.GaussianBlur(ref, (0, 0), sg)
    alpha, core = pile_alpha(key, (H, W))
    rgb = rgb * core[..., None]                                     # black under the shadow, art in the body
    return np.dstack([rgb, alpha * 255]).clip(0, 255).round().astype(np.uint8)


# ---- wraith ----------------------------------------------------------------------------------------------------------
WRAITH_SCALE = 10                      # px per texel: 50 x 234 texels in two overlapping 50 x 128 tiles (504 x 1280)
WRAITH_TILE = 128


def wraith_tiles():
    x0, y0, x1, y1 = WRAITH_BOX
    return [(y0, y0 + WRAITH_TILE), (y1 - WRAITH_TILE, y1)]


def wraith_input(key, t0, t1):
    x0, y0, x1, y1 = WRAITH_BOX
    im = pack_img(key)[t0 * S:t1 * S, x0 * S:x1 * S]
    W = -(-(x1 - x0) * WRAITH_SCALE // 8) * 8
    return flat(im).resize((W, (t1 - t0) * WRAITH_SCALE), Image.LANCZOS)


def gen_wraith(p, keys, seeds, strength):
    d = CAND / 'wraith'; d.mkdir(parents=True, exist_ok=True)
    for key in keys:
        for i, (t0, t1) in enumerate(wraith_tiles()):
            img = wraith_input(key, t0, t1)
            for s in seeds:
                run(p, WRAITHS[key], WRAITH_NEG, img, s, strength, cn=0.45, tile=0.35, blur=2.2).save(d / f'{key}_t{i}_s{s}.png')
                print('wraith', key, i, s, flush=True)


def wraith_paint(key, seed):
    """The two tiles of one seed joined (linear cross-fade over their overlap), at 4x over WRAITH_BOX."""
    x0, y0, x1, y1 = WRAITH_BOX
    w4, h4 = (x1 - x0) * S, (y1 - y0) * S
    acc = np.zeros((h4, w4, 3), np.float32); wsum = np.zeros((h4, 1, 1), np.float32)
    tiles = wraith_tiles()
    ov = (tiles[0][1] - tiles[1][0]) * S
    for i, (t0, t1) in enumerate(tiles):
        r = Image.open(CAND / 'wraith' / f'{key}_t{i}_s{seed}.png').convert('RGB').resize((w4, (t1 - t0) * S), Image.LANCZOS)
        n = (t1 - t0) * S
        wt = np.ones(n, np.float32)
        if i == 0: wt[n - ov:] = np.linspace(1, 0, ov)
        else: wt[:ov] = np.linspace(0, 1, ov)
        Y = (t0 - y0) * S
        acc[Y:Y + n] += np.asarray(r, np.float32) * wt[:, None, None]; wsum[Y:Y + n] += wt[:, None, None]
    return acc / np.maximum(wsum, 1e-6)


def wraith_mask(key, w4, h4):
    """Repaint weight inside WRAITH_BOX: 1 in the figure, fading to 0 over 3 texels at the box edges, and to 0 at the
    bottom 10 texels (the column continues in its base texture below)."""
    m = np.ones((h4, w4), np.float32)
    ramp = lambda n, f: np.clip(np.arange(n) / (f * S), 0, 1)
    m *= ramp(w4, 3)[None, :] * ramp(w4, 3)[::-1][None, :]
    m *= ramp(h4, 3)[:, None] * ramp(h4, 10)[::-1][:, None]
    return m


def frame_metal(rgba):
    """0..1 mask of the silver frame (unsaturated, bright) in a 4x region, grown one texel and feathered."""
    import cv2
    rgb = rgba[..., :3].astype(np.float32)
    mx, mn = rgb.max(2), rgb.min(2)
    sat = (mx - mn) / np.maximum(mx, 1)
    metal = ((sat < 0.22) & (mx > 95)).astype(np.uint8)
    metal = cv2.morphologyEx(metal, cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
    n, lab, st, _ = cv2.connectedComponentsWithStats(metal, connectivity=8)
    keep = np.zeros_like(metal)
    for i in range(1, n):
        if st[i, 4] >= 400:                      # the frame arms; not the wraith's pale highlight specks
            keep[lab == i] = 1
    keep = cv2.dilate(keep, np.ones((2 * S + 1, 2 * S + 1), np.uint8))
    return cv2.GaussianBlur(keep.astype(np.float32), (0, 0), S * 0.6).clip(0, 1)


WRAITH_LOCK = 2.5                      # texels: low band of the colours from the pack image (0 = off)


def pick_wraith(key, seed, base=None):
    x0, y0, x1, y1 = WRAITH_BOX
    w4, h4 = (x1 - x0) * S, (y1 - y0) * S
    rgb = wraith_paint(key, seed)
    cur = (pack_img(key) if base is None else base).astype(np.float32).copy()
    if WRAITH_LOCK:                        # keep the arcade's light: the glowing robe folds and the central beam
        import cv2
        ref = cur[y0 * S:y1 * S, x0 * S:x1 * S, :3]
        sg = WRAITH_LOCK * S
        rgb = rgb - cv2.GaussianBlur(rgb, (0, 0), sg) + cv2.GaussianBlur(ref, (0, 0), sg)
    reg = cur[y0 * S:y1 * S, x0 * S:x1 * S]
    m = wraith_mask(key, w4, h4) * (1 - frame_metal(reg))
    m = m[..., None]
    reg[..., :3] = reg[..., :3] * (1 - m) + rgb * m
    return cur.clip(0, 255).round().astype(np.uint8)


# ---- castle backdrops of the columns ---------------------------------------------------------------------------------
CASTLE = ('a dark medieval stone castle with round towers and battlements silhouetted against a deep blue violet night '
          'sky with soft drifting clouds, cold moonlight, weathered stone blocks, dark fantasy matte painting, sharp '
          'focus, highly detailed')
CASTLE_SKY = ('a deep blue violet night sky with soft drifting clouds, cold moonlight, dark fantasy matte painting, '
              'smooth, sharp focus, highly detailed')
BACKDROPS = {'e3e99a5f3a13e834': CASTLE, 'cfb72d1a89fdbcfd': CASTLE, '4d129fdb77cdac17': CASTLE,
             'c58d2edc92b0a371': CASTLE, '3bad81ac76070e37': CASTLE}
BACK_NEG = ('blurry, soft, lowres, jpeg artifacts, pixelated, dithering, noise, text, watermark, people, figure, frame, '
            'border, metal, silver, skull, cartoon')
BACK_SCALE = 6                         # wide columns: 112 x 256 texels -> 672 x 1536


BACK_LOCK = 3.0                        # texels: the sky / castle low band stays the pack image's (columns meet at pillars)


def lock(rgb, ref, texels):
    """Detail from rgb, low band (gaussian, `texels` source texels) from ref."""
    import cv2
    if not texels:
        return rgb
    sg = texels * S
    ref = ref.astype(np.float32)
    return rgb - cv2.GaussianBlur(rgb, (0, 0), sg) + cv2.GaussianBlur(ref, (0, 0), sg)


def gen_backdrop(p, keys, seeds, strength=0.5, tile=0.55):
    d = CAND / 'backdrop'; d.mkdir(parents=True, exist_ok=True)
    for key in keys:
        if key in NARROW:                              # 64-wide: two tiles of the narrow box, as the wraith
            for i, (t0, t1) in enumerate(wraith_tiles()):
                img = wraith_input(key, t0, t1)
                for s in seeds:
                    run(p, BACKDROPS[key], BACK_NEG, img, s, strength, cn=0.35, tile=tile, blur=2.0).save(d / f'{key}_t{i}_s{s}.png')
            continue
        im = pack_img(key)[:, :112 * S]
        img = flat(im).resize((112 * BACK_SCALE, 256 * BACK_SCALE), Image.LANCZOS)
        for s in seeds:
            run(p, BACKDROPS[key], BACK_NEG, img, s, strength, cn=0.35, tile=tile, blur=2.0).save(d / f'{key}_s{s}.png')
            print('backdrop', key, s, flush=True)


def pick_backdrop(key, seed, base=None):
    """Repainted sky and castle inside the frame: metal (frame_metal), the outer 2 texels and the bottom 10 texels
    (the picture continues in the column base below) stay the pack image."""
    cur = (pack_img(key) if base is None else base).astype(np.float32).copy()
    if key in NARROW:
        x0, y0, x1, y1 = WRAITH_BOX
        w4, h4 = (x1 - x0) * S, (y1 - y0) * S
        acc = np.zeros((h4, w4, 3), np.float32); wsum = np.zeros((h4, 1, 1), np.float32)
        tiles = wraith_tiles(); ov = (tiles[0][1] - tiles[1][0]) * S
        for i, (t0, t1) in enumerate(tiles):
            r = Image.open(CAND / 'backdrop' / f'{key}_t{i}_s{seed}.png').convert('RGB').resize((w4, (t1 - t0) * S), Image.LANCZOS)
            n = (t1 - t0) * S; wt = np.ones(n, np.float32)
            if i == 0: wt[n - ov:] = np.linspace(1, 0, ov)
            else: wt[:ov] = np.linspace(0, 1, ov)
            Y = (t0 - y0) * S
            acc[Y:Y + n] += np.asarray(r, np.float32) * wt[:, None, None]; wsum[Y:Y + n] += wt[:, None, None]
        rgb = acc / np.maximum(wsum, 1e-6)
        reg = cur[y0 * S:y1 * S, x0 * S:x1 * S]
        rgb = lock(rgb, reg[..., :3], BACK_LOCK)
        m = (wraith_mask(key, w4, h4) * (1 - frame_metal(reg)))[..., None]
        reg[..., :3] = reg[..., :3] * (1 - m) + rgb * m
        return cur.clip(0, 255).round().astype(np.uint8)
    w4, h4 = 112 * S, 256 * S
    rgb = np.asarray(Image.open(CAND / 'backdrop' / f'{key}_s{seed}.png').convert('RGB').resize((w4, h4), Image.LANCZOS), np.float32)
    reg = cur[:, :w4]
    rgb = lock(rgb, reg[..., :3], BACK_LOCK)
    ramp = lambda n, f: np.clip(np.arange(n) / (f * S), 0, 1)
    m = ramp(w4, 2)[None, :] * ramp(w4, 2)[::-1][None, :] * ramp(h4, 10)[::-1][:, None]
    m = (m * (1 - frame_metal(reg)) * (reg[..., 3] / 255.0))[..., None]
    reg[..., :3] = reg[..., :3] * (1 - m) + rgb * m
    return cur.clip(0, 255).round().astype(np.uint8)


# ---- cut-outs with stray specks (the list cursor) -------------------------------------------------------------------
SPECKLED = ['2a37b02b636c7d31']          # /shop#50 item-list cursor: six detached 2..8-texel specks beside its concave ends


def despeckle(key, min_texels=12):
    """Detached alpha specks of the arcade art dropped (4-connected components under min_texels), then the pack's
    traced silhouette is redone from the cleaned alpha (hd_hud_trace.crisp_alpha); colours from the pack image."""
    import cv2, hd_hud_trace
    o = orig(key).copy()
    a = (o[..., 3] > 127).astype(np.uint8)
    n, lab, st, _ = cv2.connectedComponentsWithStats(a, connectivity=4)
    for i in range(1, n):
        if st[i, 4] < min_texels:
            o[lab == i, 3] = 0
    return hd_hud_trace.crisp_alpha(o, pack_img(key))


# ---- assembly ----------------------------------------------------------------------------------------------------------
PICKS = {'skull': 3}                     # element -> seed (or key -> seed dicts below), filled in after review
PILE_PICKS = {'b9cb589d80e39c59': 13, '17d847d8d1c7c699': 12, '32db18c67305f02e': 12, 'd6872379b450509e': 12}
WRAITH_PICKS = {'1852af5f9c6179a6': 11, '1b9378f1ad47bdc7': 11}
BACK_PICKS = {k: 21 for k in BACKDROPS}


def assemble(out_dirs):
    """Every finished texture of this tool into each folder of out_dirs (<key>.png + index.txt lines)."""
    import hd_hud_tally_font as F
    done = {}
    for key, seed in BACK_PICKS.items():
        done[key] = pick_backdrop(key, seed)
    for key, seed in WRAITH_PICKS.items():
        done[key] = pick_wraith(key, seed, done.get(key))
    if 'skull' in PICKS:
        done.update(pick_skull(PICKS['skull'], done))
    for key, seed in PILE_PICKS.items():
        done[key] = pick_pile(key, seed)
    for key in SPECKLED:
        done[key] = despeckle(key)
    F.CELLS = F.fnt_cells()
    done[F.KEY] = F.build(orig(F.KEY), pack_img(F.KEY))
    for d in out_dirs:
        d = Path(d); d.mkdir(parents=True, exist_ok=True)
        for key, im in done.items():
            o = orig(key)
            assert im.shape[:2] == (o.shape[0] * S, o.shape[1] * S), key
            Image.fromarray(im, 'RGBA').save(d / f'{key}.png', optimize=True)
        (d / 'index.txt').write_bytes(''.join(f'{k} png' + chr(10) for k in sorted(done)).encode())
    return done


# ---- pack hook ---------------------------------------------------------------------------------------------------------
def apply(key, out, src=None):
    """Use committed tally artwork before looking for legacy redraws."""
    artwork = ROOT / 'assets/hud_custom/tally_overrides' / f'{key}.webp'
    p = artwork if key in PILES and artwork.is_file() else OUT / f'{key}.png'
    if p.exists():
        im = np.asarray(Image.open(p).convert('RGBA'))
        if src is None or im.shape[:2] == (src.shape[0] * S, src.shape[1] * S):
            return im
    return out


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['gen', 'assemble'])
    ap.add_argument('--elem', choices=['skull', 'pile', 'wraith', 'backdrop'])
    ap.add_argument('--keys', nargs='*')
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    ap.add_argument('--seed', type=int)
    ap.add_argument('--strength', type=float)
    a = ap.parse_args()
    if a.cmd == 'assemble':
        assemble([OUT, ROOT / 'build/agent_tally/out'])
    elif a.cmd == 'gen':
        p = pipe()
        if a.elem == 'skull':
            gen_skull(p, a.seeds, a.strength or 0.75)
        elif a.elem == 'pile':
            gen_pile(p, a.keys or list(PILES), a.seeds, a.strength or 0.55)
        elif a.elem == 'wraith':
            gen_wraith(p, a.keys or list(WRAITHS), a.seeds, a.strength or 0.78)
        else:
            gen_backdrop(p, a.keys or list(BACKDROPS), a.seeds, a.strength or 0.5)
