"""The bottom HUD's centre skull made whole: a lower jaw painted across the skull crest / centre panel join.

The arcade skull crest (a7f2f3a0693961ac, 64 x 16 at HUD y 64..79) shows the skull only down to its eyes; the purple
centre panel (5fd01590a5effa36, 64 x 64 below it) starts right there. This tool stacks the two pack images at 8x,
inpaints a fanged silver lower jaw under the face (RealVisXL V5.0 + xinsir ControlNet-Union promax, inpaint mode),
and writes one RGBA overlay per texture to build/hdhud/skull_jaw/<key>.png; hd_hud_pack.py composites them over the
pieces (apply()).
  python -I tools/textures/hd_hud_skull_jaw.py --seeds 1,2,3,4          # candidates in build/hdhud/skull_jaw/cand
  python -I tools/textures/hd_hud_skull_jaw.py --pick 3                 # overlays from candidate 3
"""
import argparse, os, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
SKULL, CENTRE = 'a7f2f3a0693961ac', '5fd01590a5effa36'
OUT = ROOT / 'build/hdhud/skull_jaw'
S = 8
ROWS = 16 + 18                                   # crest rows + the centre panel rows the jaw reaches into (texels)
JAW = (32.0, 18.5, 11.5, 12.0)                    # ellipse of the painted area: centre x, y, radius x, y (texels)
PROMPT = ('ornate polished chrome silver demon skull with glowing red eyes and a fanged lower jaw full of long sharp '
          'silver teeth, gothic fantasy metal ornament, dark purple background, sharp focus, highly detailed')
NEG = 'blurry, soft, lowres, text, watermark, frame, cartoon, flat, deformed'


def stack(pack):
    sk = Image.open(Path(pack) / f'{SKULL}.png').convert('RGBA')        # 512 x 128 (8x)
    ce = Image.open(Path(pack) / f'{CENTRE}.png').convert('RGBA')       # 512 x 512 (8x)
    canvas = Image.new('RGBA', (64 * S, ROWS * S), (18, 10, 30, 255))
    canvas.alpha_composite(ce.crop((0, 0, 64 * S, (ROWS - 16) * S)), (0, 16 * S))
    canvas.alpha_composite(sk, (0, 0))
    return canvas


def jaw_mask(feather=0):
    m = Image.new('L', (64 * S, ROWS * S), 0)
    cx, cy, rx, ry = JAW
    ImageDraw.Draw(m).ellipse([(cx - rx) * S, (cy - ry) * S, (cx + rx) * S, (cy + ry) * S], fill=255)
    ImageDraw.Draw(m).rectangle([0, 0, 64 * S, 9 * S], fill=0)                  # the face and eyes above stay
    return m.filter(ImageFilter.GaussianBlur(feather)) if feather else m


def generate(seeds):
    import torch
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from hd_select_sdxl import pipe_load
    from diffusers import StableDiffusionXLControlNetUnionInpaintPipeline
    base = pipe_load()
    pipe = StableDiffusionXLControlNetUnionInpaintPipeline(**base.components).to('cuda')
    img = stack(ROOT / 'hd_hud').convert('RGB')
    W, H = 1024, ROWS * S * 2
    big = img.resize((W, H), Image.LANCZOS); m = jaw_mask().resize((W, H), Image.NEAREST)
    ctrl = np.asarray(big).copy(); ctrl[np.asarray(m) > 127] = 0
    (OUT / 'cand').mkdir(parents=True, exist_ok=True)
    for seed in seeds:
        r = pipe(prompt=PROMPT, negative_prompt=NEG, image=big, mask_image=m, control_image=[Image.fromarray(ctrl)],
                 control_mode=[7], controlnet_conditioning_scale=[0.9], strength=0.99, num_inference_steps=40,
                 guidance_scale=6.0, width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r.save(OUT / 'cand' / f'{seed}.png'); print('jaw', seed, flush=True)


def pick(seed):
    """Candidate -> per-texture RGBA overlays (painted area only, feathered)."""
    r = Image.open(OUT / 'cand' / f'{seed}.png').convert('RGB').resize((64 * S, ROWS * S), Image.LANCZOS)
    a = np.asarray(jaw_mask(feather=S * 0.8), np.float32) / 255.0
    rgba = np.dstack([np.asarray(r), (a * 255).round().astype(np.uint8)])
    Image.fromarray(np.ascontiguousarray(rgba[:16 * S]), 'RGBA').save(OUT / f'{SKULL}.png')
    lower = np.zeros((64 * S, 64 * S, 4), np.uint8); lower[:(ROWS - 16) * S] = rgba[16 * S:]
    Image.fromarray(lower, 'RGBA').save(OUT / f'{CENTRE}.png')


def apply(key, out8):
    """Pack hook: the jaw overlay of this texture over its 8x piece (uint8 RGBA in, out)."""
    p = OUT / f'{key}.png'
    if key not in (SKULL, CENTRE, BAND) + SEL_BASES or not p.exists():
        return out8
    crest = OUT / f'{SKULL}_crest.png'
    if key == SKULL and crest.exists():               # the in-game crest is replaced outright
        im = Image.open(crest).convert('RGBA')
        return np.asarray(im if im.size == (out8.shape[1], out8.shape[0]) else im.resize((out8.shape[1], out8.shape[0]), Image.LANCZOS))
    base = Image.fromarray(out8, 'RGBA'); ov = Image.open(p).convert('RGBA')
    if key == BAND:                                  # the select band is replaced outright
        return np.asarray(ov.resize(base.size, Image.LANCZOS)) if ov.size != base.size else np.asarray(ov)
    if ov.size != base.size:
        if key not in SEL_BASES:
            return out8
        ov = ov.resize(base.size, Image.LANCZOS)      # the centre bases are 4x in the pack, the overlay 8x
    base.alpha_composite(ov)
    return np.asarray(base)




# ---- select / shop screens: the centre column base (64 x 64 at y 62..126, its skull's eyes at y ~74) is cut by the old
# grille band cc4d54b481eb0e47 (64 x 16 at y 62..78) and the panel's jaw starts below it (panel at y -2..62). The band
# is repainted over the full width: the skull's lower face and jaw joining the panel's jaw, the grille either side.
BAND, SEL_BASE = 'cc4d54b481eb0e47', '0f417aa3a0f686bd'
SEL_TOP, SEL_BOTTOM = 100, 40                     # canvas covers HUD y 100..40
SEL_PROMPT = ('upper half of a menacing demonic chrome silver skull glaring down: heavy furrowed brow ridges, deep sunken '
              'eye sockets with fierce glowing ember-red eyes with white-hot cores, sharp cheekbones, nose cavity and one row '
              'of upper fangs along the bottom edge, its lower jaw continues below, dark gothic silver filigree grille, '
              'symmetrical, sharp focus, highly detailed')
SEL_NEG = NEG + ', open mouth, lower jaw, two mouths, second row of teeth, chin, cute, friendly, round eyes, googly eyes'


def select_stack(pack):
    H = (SEL_TOP - SEL_BOTTOM) * S
    c = Image.new('RGBA', (64 * S, H), (18, 10, 30, 255))
    def put(key, y_top, rows):
        im = Image.open(Path(pack) / f'{key}.png').convert('RGBA').resize((64 * S, rows * S), Image.LANCZOS)
        c.alpha_composite(im, (0, (SEL_TOP - y_top) * S)) if y_top <= SEL_TOP else c.alpha_composite(
            im.crop((0, (y_top - SEL_TOP) * S, 64 * S, rows * S)), (0, 0))
    put(SEL_BASE, 126, 64); put(BAND, 78, 16); put(CENTRE, 62, 64)
    return c


def select_mask(feather=0):
    m = Image.new('L', (64 * S, (SEL_TOP - SEL_BOTTOM) * S), 0)
    ImageDraw.Draw(m).rectangle([0, (SEL_TOP - 78) * S, 64 * S, (SEL_TOP - 62) * S], fill=255)
    return m.filter(ImageFilter.GaussianBlur(feather)) if feather else m


def generate_select(seeds):
    import torch
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from hd_select_sdxl import pipe_load
    from diffusers import StableDiffusionXLControlNetUnionInpaintPipeline
    pipe = StableDiffusionXLControlNetUnionInpaintPipeline(**pipe_load().components).to('cuda')
    img = select_stack(ROOT / 'hd_hud').convert('RGB')
    W, H = 64 * S * 2, (SEL_TOP - SEL_BOTTOM) * S * 2
    big = img.resize((W, H), Image.LANCZOS); m = select_mask().resize((W, H), Image.NEAREST)
    ctrl = np.asarray(big).copy(); ctrl[np.asarray(m) > 127] = 0
    (OUT / 'cand_sel').mkdir(parents=True, exist_ok=True)
    for seed in seeds:
        r = pipe(prompt=SEL_PROMPT, negative_prompt=SEL_NEG, image=big, mask_image=m, control_image=[Image.fromarray(ctrl)],
                 control_mode=[7], controlnet_conditioning_scale=[0.9], strength=0.99, num_inference_steps=40,
                 guidance_scale=6.0, width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r.save(OUT / 'cand_sel' / f'{seed}.png'); print('band', seed, flush=True)


def pick_select(seed):
    """Candidate -> the band texture itself at 8x (opaque; top 3 texel rows feathered into the column art above)."""
    r = Image.open(OUT / 'cand_sel' / f'{seed}.png').convert('RGB').resize((64 * S, (SEL_TOP - SEL_BOTTOM) * S), Image.LANCZOS)
    band = np.asarray(r)[(SEL_TOP - 78) * S:(SEL_TOP - 62) * S]
    a = np.full(band.shape[:2], 255.0, np.float32)
    ramp = np.clip(np.arange(16 * S) / (3.0 * S), 0, 1)[:, None]
    a = (a * ramp).round().astype(np.uint8)
    Image.fromarray(np.dstack([band, a]), 'RGBA').save(OUT / f'{BAND}.png')



# ---- select skull, tall pass (user 2026-11-28: the skull looked squashed): the face is no longer squeezed into the
# 16-row band; dome and eyes are painted higher, into the column bases above it (y 78..100), the band carries cheeks,
# nose and upper fangs, the shared panel jaw stays. One overlay goes into every base variant that shows this skull.
SEL_BASES = ('0f417aa3a0f686bd', '2b3b12afb5683e2b', '3ef4c725556a8ac4')
TALL_TOP = 100                                    # HUD y of the painted area's top
TALL_PROMPT = ('a tall menacing demonic chrome silver skull glaring down, elongated skull with a high domed cranium, '
               'heavy furrowed brow ridges, deep sunken eye sockets with fierce glowing ember-red eyes, narrow cheekbones, '
               'nose cavity and a row of long upper fangs along the bottom edge, its lower jaw continues below, set in a '
               'dark gothic silver filigree grille, symmetrical, sharp focus, highly detailed')


def tall_mask(feather=0):
    m = Image.new('L', (64 * S, (SEL_TOP - SEL_BOTTOM) * S), 0)
    d = ImageDraw.Draw(m)
    d.rectangle([0, (SEL_TOP - 78) * S, 64 * S, (SEL_TOP - 62) * S], fill=255)            # the band, full width
    d.ellipse([16 * S, (SEL_TOP - TALL_TOP) * S, 48 * S, (SEL_TOP - 62) * S], fill=255)   # the skull, up into the base
    return m.filter(ImageFilter.GaussianBlur(feather)) if feather else m


def generate_tall(seeds):
    import torch
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from hd_select_sdxl import pipe_load
    from diffusers import StableDiffusionXLControlNetUnionInpaintPipeline
    pipe = StableDiffusionXLControlNetUnionInpaintPipeline(**pipe_load().components).to('cuda')
    img = select_stack(OUT / 'prev_pack').convert('RGB')
    W, H = 64 * S * 2, (SEL_TOP - SEL_BOTTOM) * S * 2
    big = img.resize((W, H), Image.LANCZOS); m = tall_mask().resize((W, H), Image.NEAREST)
    ctrl = np.asarray(big).copy(); ctrl[np.asarray(m) > 127] = 0
    (OUT / 'cand_tall').mkdir(parents=True, exist_ok=True)
    for seed in seeds:
        r = pipe(prompt=TALL_PROMPT, negative_prompt=SEL_NEG, image=big, mask_image=m, control_image=[Image.fromarray(ctrl)],
                 control_mode=[7], controlnet_conditioning_scale=[0.9], strength=0.99, num_inference_steps=40,
                 guidance_scale=6.0, width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r.save(OUT / 'cand_tall' / f'{seed}.png'); print('tall', seed, flush=True)


def pick_tall(seed):
    """Candidate -> the band texture (as pick_select) and an overlay for the column bases (the skull area above y 78)."""
    r = np.asarray(Image.open(OUT / 'cand_tall' / f'{seed}.png').convert('RGB').resize((64 * S, (SEL_TOP - SEL_BOTTOM) * S), Image.LANCZOS))
    band = r[(SEL_TOP - 78) * S:(SEL_TOP - 62) * S]
    ramp = np.clip(np.arange(16 * S) / (3.0 * S), 0, 1)[:, None]
    skull_a = np.asarray(tall_mask(feather=S * 0.8), np.float32)[(SEL_TOP - 78) * S:(SEL_TOP - 62) * S] / 255.0
    a = np.maximum(ramp, skull_a)                    # the skull itself stays opaque up to the band's top edge
    Image.fromarray(np.dstack([band, (a * 255).round().astype(np.uint8)]), 'RGBA').save(OUT / f'{BAND}.png')
    # base overlay: rows y 126..62 of the base; the painted skull above the band, feathered
    m = np.asarray(tall_mask(feather=S * 0.8), np.float32) / 255.0
    ov = np.zeros((64 * S, 64 * S, 4), np.uint8)
    top = (126 - SEL_TOP) * S                        # base row of canvas row 0
    rows = (SEL_TOP - 78) * S                        # canvas rows above the band
    ov[top:top + rows, :, :3] = r[:rows]
    ov[top:top + rows, :, 3] = (m[:rows] * 255).round().astype(np.uint8)
    for k in SEL_BASES:
        Image.fromarray(ov, 'RGBA').save(OUT / f'{k}.png')



# ---- in-game skull, matching pass (user 2026-11-28: both HUDs perfect): the crest a7f2 (y 63..79, the world behind it)
# gets the same menacing skull face over the shared panel jaw; its outline comes from the painting (lit chrome on a
# dark backdrop), the master frame strokes go back on top pixel-exact.
GAME_TOP, GAME_BOTTOM = 92, 40
GAME_PROMPT = ('upper part of a menacing demonic chrome silver skull glaring down: high domed cranium, heavy furrowed brow '
               'ridges, deep sunken eye sockets with fierce glowing ember-red eyes, narrow cheekbones, nose cavity and a row '
               'of long upper fangs along the bottom edge, its lower jaw continues below, plain black background above, '
               'symmetrical, sharp focus, highly detailed')


def game_stack(pack):
    H = (GAME_TOP - GAME_BOTTOM) * S
    c = Image.new('RGBA', (64 * S, H), (8, 6, 12, 255))
    ce = Image.open(Path(pack) / f'{CENTRE}.png').convert('RGBA').resize((64 * S, 64 * S), Image.LANCZOS)
    c.alpha_composite(ce.crop((0, 0, 64 * S, (63 - GAME_BOTTOM) * S)), (0, (GAME_TOP - 63) * S))
    sk = Image.open(Path(pack) / f'{SKULL}.png').convert('RGBA').resize((64 * S, 16 * S), Image.LANCZOS)
    c.alpha_composite(sk, (0, (GAME_TOP - 79) * S))
    return c


def game_mask(feather=0):
    m = Image.new('L', (64 * S, (GAME_TOP - GAME_BOTTOM) * S), 0)
    ImageDraw.Draw(m).ellipse([17 * S, (GAME_TOP - 81) * S, 47 * S, (GAME_TOP - 61) * S], fill=255)
    ImageDraw.Draw(m).rectangle([0, 0, 64 * S, (GAME_TOP - 79) * S], fill=0)           # nothing above the crest rect
    ImageDraw.Draw(m).rectangle([0, (GAME_TOP - 63) * S, 64 * S, (GAME_TOP - GAME_BOTTOM) * S], fill=0)   # panel stays
    return m.filter(ImageFilter.GaussianBlur(feather)) if feather else m


def generate_game(seeds):
    import torch
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from hd_select_sdxl import pipe_load
    from diffusers import StableDiffusionXLControlNetUnionInpaintPipeline
    pipe = StableDiffusionXLControlNetUnionInpaintPipeline(**pipe_load().components).to('cuda')
    img = game_stack(ROOT / 'hd_hud').convert('RGB')
    W, H = 64 * S * 2, (GAME_TOP - GAME_BOTTOM) * S * 2
    big = img.resize((W, H), Image.LANCZOS); m = game_mask().resize((W, H), Image.NEAREST)
    ctrl = np.asarray(big).copy(); ctrl[np.asarray(m) > 127] = 0
    (OUT / 'cand_game').mkdir(parents=True, exist_ok=True)
    for seed in seeds:
        r = pipe(prompt=GAME_PROMPT, negative_prompt=SEL_NEG, image=big, mask_image=m, control_image=[Image.fromarray(ctrl)],
                 control_mode=[7], controlnet_conditioning_scale=[0.9], strength=0.99, num_inference_steps=40,
                 guidance_scale=6.0, width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r.save(OUT / 'cand_game' / f'{seed}.png'); print('game', seed, flush=True)


def pick_game(seed):
    """Candidate -> the crest texture a7f2 (8x RGBA, replaced outright; apply() handles it like the band)."""
    import cv2
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import hd_hud_metal as M, hd_hud_frames as F
    r = np.asarray(Image.open(OUT / 'cand_game' / f'{seed}.png').convert('RGB').resize((64 * S, (GAME_TOP - GAME_BOTTOM) * S), Image.LANCZOS), np.float32)
    y0 = (GAME_TOP - 79) * S
    paint = r[y0:y0 + 16 * S]
    m = np.asarray(game_mask(feather=S * 0.6), np.float32)[y0:y0 + 16 * S] / 255.0
    lit = (paint.max(-1) > 40).astype(np.uint8)
    lit = cv2.morphologyEx(lit, cv2.MORPH_CLOSE, np.ones((5, 5), np.uint8))
    sil = np.clip(cv2.GaussianBlur(lit.astype(np.float32), (0, 0), 1.0), 0, 1) * m
    cur = np.asarray(Image.open(ROOT / 'build/hdhud/skull_jaw/prev_crest.png').convert('RGBA'), np.float32)
    rgb = cur[..., :3] * (1 - sil[..., None]) + paint * sil[..., None]
    a = np.maximum(cur[..., 3] / 255.0 * (1 - m), sil)
    # the master frame strokes back on top (pillars, finials, plate edges, rail)
    kind, X, R, used = F.PIECES[SKULL]
    mm, metal, _, margin = M.shade('')
    h, w = cur.shape[:2]
    cm = mm[margin + R * S:margin + R * S + h, margin + X * S:margin + X * S + w]
    cmet = metal[margin + R * S:margin + R * S + h, margin + X * S:margin + X * S + w]
    cm = cm * (1 - np.clip(sil * 1.5, 0, 1))              # the skull is in front of the plate rail
    rgb = rgb * (1 - cm[..., None]) + cmet * cm[..., None]
    a = np.maximum(a, cm)
    Image.fromarray(np.dstack([rgb, a * 255]).clip(0, 255).round().astype(np.uint8), 'RGBA').save(OUT / f'{SKULL}_crest.png')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--pick', type=int)
    ap.add_argument('--select', action='store_true', help='the select-screen band instead of the in-game jaw')
    ap.add_argument('--tall', action='store_true', help='the select skull painted up into the column bases')
    ap.add_argument('--game', action='store_true', help='the in-game crest skull')
    a = ap.parse_args()
    if a.seeds:
        (generate_game if a.game else generate_tall if a.tall else generate_select if a.select else generate)(a.seeds)
    if a.pick is not None:
        (pick_game if a.game else pick_tall if a.tall else pick_select if a.select else pick)(a.pick)
