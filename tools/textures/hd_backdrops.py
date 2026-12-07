"""Backdrop panoramas: repaint the far backdrop art of the outdoor levels (sky domes, cloud cards, skylines, vistas) as new
high-resolution matte paintings with Qwen-Image-Edit-2511, composition-locked to the arcade texture.

The backdrops were found with the draw audit (GDL_SCENE_AUDIT B lines carry the pack key): far, very large surfaces in
42 outdoor snapshots from four cameras, then picked by eye (docs/HD_WORLD_TEXTURES.md, "Backdrop panoramas").

Every backdrop wraps horizontally (left and right columns match), so the reference is the arcade art with a quarter of
its own width wrapped onto both sides; the painting's extra margins are cross-faded into the opposite edge so the
result tiles. Large-scale colour is locked to the arcade art (each level's mood, and the sky table measured from the
far art, stay as they were); cut-outs keep the arcade alpha. A pair of textures that form one panorama is painted as one.

  <venv>/python -I tools/textures/hd_backdrops.py encode [--only NAME,...]     (text + reference encoder, own process)
  <venv>/python -I tools/textures/hd_backdrops.py paint --seeds 1 [--only ...]  (GGUF transformer)
  <venv>/python -I tools/textures/hd_backdrops.py compose --pick picks.json     (CPU: seam, colour lock, 8x / 4x)
  <venv>/python -I tools/textures/hd_backdrops.py install --pick picks.json     (hd_textures/ 8x masters, ready/ 4x webp)
  <venv>/python -I tools/textures/hd_backdrops.py review                        (arcade / painting sheets)
venv: C:/Users/meath/Tools/seedvr2/.venv (diffusers 0.43, torchvision, gguf, torch cu128). GPU phases take build/hdgpu.lock (gpu_lock.py).
"""
import argparse, json, os, sys
from hashlib import sha256
from pathlib import Path
from PIL import Image, ImageFilter
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
ORIG = ROOT / 'build/hdtex_full/originals'
OUT = ROOT / 'build/backdrops'
# strips whose top dissolves into the level's own fog / sky through alpha (fraction of the height that fades) and strips
# whose large-scale left-right brightness is flattened (exponent of the correction) because they repeat many times
TOP_FADE = {'d1_swamp': 0.42}            # D2's forest wall is full height (no sky above it): no fade there
FLATTEN = {'d1_swamp': 0.9, 'd2_mistwood': 0.9, 'd2_haze': 0.9}
BG = (24, 26, 34)            # plain backdrop the cut-outs are painted on (their alpha is measured against it)
MAX_PIXELS = 2.4e6          # painting size budget: larger spills out of the 24 GB card (4.2 MP ran >20 min); resized to 8x after

STYLE = ('Repaint this image as a breathtaking, highly detailed, high-resolution matte painting for the far backdrop of a dark '
         'fantasy game. Keep exactly the same composition, horizon line, layout, shapes, colour palette, lighting direction and '
         'mood as the reference, and the same left-right continuity. Add rich natural detail, painterly realism and atmospheric '
         'depth; crisp, clean, no blur, no noise, no pixelation, no compression artefacts. No text, no frame, no border, no people, no logo. '
         'It is a flat backdrop strip that repeats around the horizon: no central focal point, no path or vanishing-point '
         'perspective, no new objects that are not in the reference; features spread evenly across the whole width. ')
# (the last sentence was added after the first batch: B5, I3 and D2 had gained a focal point; re-rolls use it)
# name -> (keys left to right, description)
BACKDROPS = {
    'k3_dusk':     (['07820d767f5cb2fe'], 'A dusk sky above a distant sea of clouds: layered dark teal and green-grey cloud banks above, a softly glowing peach and orange sunset band near the horizon, a thin line of dark green distant hills along the bottom edge.'),
    'k3_night':    (['d3893d958dad7f49'], 'A deep night sky: dark indigo and violet wisps of cloud drifting over near-black space, a few faint stars. Seen from directly above: the clouds fill the entire frame edge to edge; no horizon, no ground, no land, no sea, no sky gradient.'),
    'k3_storm':    (['c87c3544ce5498df'], 'Dramatic storm clouds at sunset seen from high above: billowing dark grey-teal cumulus with glowing orange sunlit edges and deep shadowed valleys. Seen from directly above: the clouds fill the entire frame edge to edge; no horizon, no ground, no land, no sea, no sky gradient. Clouds evenly spread across the frame; no central tower or column, no figure, no face.'),
    'k3_violet':   (['3a21b9026275f4ad'], 'Dense lavender and violet night clouds with soft silver moonlit highlights over a deep navy-black sky. Seen from directly above: the clouds fill the entire frame edge to edge; no horizon, no ground, no land, no sea, no sky gradient. No moon, no sun, no stars, no bright disc.'),
    'k4_violet':   (['5928f10ea6f77faf'], 'Dense lavender and violet night clouds with soft silver moonlit highlights over a deep navy-black sky. Seen from directly above: the clouds fill the entire frame edge to edge; no horizon, no ground, no land, no sea, no sky gradient. No moon, no sun, no stars, no bright disc.'),
    'k1_sunset':   (['7db3cd0ea896ef1e'], 'A sunset sky: dark green-grey cloud bands above a glowing orange and gold horizon, a faint dark mountain silhouette on the horizon line, deep shadow below.'),
    'b5_fire':     (['3eaf3ba250c66e28'], 'A hellish volcanic sky: violet and magenta smoke and jagged dark rock above, a towering wall of blazing orange and yellow fire and molten lava light rising from below. Only flames, embers and smoke: an abstract wall of fire filling the whole width like the reference; no waterfall, no mountains, no peaks, no rocks, no lightning, no landscape.'),
    'i3_ice':      (['0c3bbfe42968661e'], 'A frozen cavern wall of dark blue-grey glacier ice and frosted rock, cracked ice sheets, icicles and cold teal mist near the bottom. A continuous vertical wall; no ledge, no platform, no table, no floor.'),
    'j_stars':     (['697383960321de9a'], 'Deep black outer space with sparse, sharp, tiny twinkling blue-white and faint violet stars; mostly empty black. Only stars on black; no nebula, no planets, no horizon.'),
    'g3_skyline':  (['5650061449fa776b'], 'A haunted graveyard skyline at dusk: pitch-black silhouettes of dead twisted trees, crooked fences and tombstones against a sky fading from deep purple at the top to glowing orange and red at the horizon.'),
    'h2_skyline':  (['5fdd433026e5144f'], 'A war-torn battlefield skyline at a blood-red sunset: black silhouettes of wooden watchtowers, broken palisades, siege ruins and dead palms against a crimson, scarlet and violet sky.'),
    'c2_desert':   (['6c7ace87e020537b'], 'A vast desert of golden sand dunes with wind ripples and sparse dry scrub, a few distant rocky mesas, under a violet-blue twilight sky with a warm orange glow at the horizon.'),
    'b1_vista':    (['e531a99a49d08817', '3d6571405adff87b'], 'A sweeping aerial vista from a high mountain top: deep river valleys and forested ridges far below, winding silver rivers and lakes, distant blue mountain ranges, a bright blue sky with large white cumulus clouds.'),
    'd2_mistwood': (['ff7f050d9daf5aac'], 'A misty ancient forest: tall dark conifer trunks receding into blue-grey fog, shafts of pale light, mossy forest floor. A frontal wall of evenly spaced trunks; no path, no clearing, no light shaft in the middle.'),
    'd1_swamp':    (['0b4f8f4930f9300c'], 'A haunted swamp forest in emerald mist: twisted bare black trees and hanging branches, glowing green fog, dark wet ground.'),
    'd2_haze':     (['f169b370f2d1503a'], 'A forest dissolving into thick teal-green haze: faint vertical tree trunks and foliage fading into luminous fog, brighter mint glow at the top.'),
    # cut-outs: painted, not installed (see compose)
    'k1_treeline': (['38506c1899270822'], 'A dense dark treeline of mossy foliage and leaves with dark rocks at its base, seen from a distance. Smoothly painted leaves and moss in fine natural detail, never pixelated or blocky.'),
    'k4_cloudbank':(['95e4b5a75aa6c3c8'], 'A long drifting bank of dark purple and violet storm cloud with soft lighter tops. A single isolated cloud bank on a plain dark background; no horizon, no ground.'),
    'd2_bushes_a': (['3c363da9a48cbb6e'], 'Lush green flowering shrubs and bushes with small pink blossoms.'),
    'd2_bushes_b': (['1f5c0a9db57d688a'], 'Lush green flowering shrubs and bushes with small pink blossoms.'),
}


def arcade(key):
    return Image.open(ORIG / f'{key}.png').convert('RGBA')


def joined(name):
    ims = [arcade(k) for k in BACKDROPS[name][0]]
    w = sum(i.width for i in ims); h = ims[0].height
    out = Image.new('RGBA', (w, h))
    x = 0
    for i in ims: out.paste(i, (x, 0)); x += i.width
    return out


def reference(name):
    """Arcade art (cut-outs over a dark neutral backdrop) with a quarter of its width wrapped onto each side."""
    a = joined(name)
    bg = Image.new('RGBA', a.size, BG + (255,)); bg.alpha_composite(a)
    rgb = bg.convert('RGB')
    m = a.width // 4
    ref = Image.new('RGB', (a.width + 2 * m, a.height))
    ref.paste(rgb.crop((a.width - m, 0, a.width, a.height)), (0, 0))
    ref.paste(rgb, (m, 0))
    ref.paste(rgb.crop((0, 0, m, a.height)), (m + a.width, 0))
    return ref, m


def paint_size(name):
    ref, _ = reference(name)
    s = (MAX_PIXELS / (ref.width * ref.height)) ** 0.5
    s = min(s, 8.0)                                         # never more than the 8x the result is stored at
    w = int(ref.width * s) // 32 * 32; h = int(ref.height * s) // 32 * 32
    return w, h


def prompt(name):
    return STYLE + BACKDROPS[name][1]


def names(a):
    return a.only or list(BACKDROPS)


def cmd_encode(a):
    import torch
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    from hd_select_scratch import text_pipe, _c
    d = OUT / 'emb'; d.mkdir(parents=True, exist_ok=True)
    p = text_pipe(edit=True)
    for n in names(a):
        ref, _ = reference(n)
        w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, ref.width / ref.height)
        cond = [p.image_processor.resize(ref, h, w)]
        with torch.inference_mode():
            pe, pm = p.encode_prompt(image=cond, prompt=prompt(n), device='cuda')
            ne, nm = p.encode_prompt(image=cond, prompt=' ', device='cuda')
        torch.save(dict(pe=pe.cpu(), pm=_c(pm), ne=ne.cpu(), nm=_c(nm), prompt=prompt(n), reference=sha256(ref.tobytes()).hexdigest()), d / f'{n}.pt')
        print('encoded', n, flush=True)


def cmd_paint(a):
    import torch
    from hd_select_scratch import gen_pipe, _embeds
    p = gen_pipe(edit=True)
    (OUT / 'raw').mkdir(parents=True, exist_ok=True)
    for n in names(a):
        ref, _ = reference(n)
        e = torch.load(OUT / 'emb' / f'{n}.pt')
        if e['prompt'] != prompt(n) or e['reference'] != sha256(ref.tobytes()).hexdigest():
            raise ValueError(f'stale embedding for {n}: run encode again')
        w, h = paint_size(n)
        for seed in a.seeds:
            t = OUT / 'raw' / f'{n}_s{seed}.png'
            if t.exists(): continue
            im = p(image=[ref], **_embeds(e), width=w, height=h, true_cfg_scale=a.cfg, num_inference_steps=a.steps,
                   generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            im.save(t.with_suffix('.tmp'), format='PNG'); t.with_suffix('.tmp').replace(t)
            print('painted', n, seed, w, h, flush=True)


def _blur(x, r):
    im = [Image.fromarray(np.clip(x[..., c] * 255.0, 0, 255).astype(np.uint8)) for c in range(3)]
    small = [i.resize((max(1, i.width // 8), max(1, i.height // 8)), Image.BILINEAR).filter(ImageFilter.GaussianBlur(max(r / 8, 0.5))) for i in im]
    return np.stack([np.asarray(s.resize(im[0].size, Image.BICUBIC), dtype=np.float32) / 255.0 for s in small], -1)


def _wrap_resize(x, size, method=Image.LANCZOS):
    """Resize an HxWx3 float image whose left and right edges join: pad with wrapped columns, resize, crop."""
    h, w = x.shape[:2]; pad = max(4, w // 8)
    xp = np.concatenate([x[:, -pad:], x, x[:, :pad]], 1)
    sx = size[0] / w
    im = Image.fromarray(np.clip(xp * 255.0 + 0.5, 0, 255).astype(np.uint8)).resize((int(round((w + 2 * pad) * sx)), size[1]), method)
    o = int(round(pad * sx))
    return np.asarray(im, dtype=np.float32)[:, o:o + size[0]] / 255.0


def _wrap_blur(x, r):
    pad = min(x.shape[1], int(3 * r) + 8)
    return _blur(np.concatenate([x[:, -pad:], x, x[:, :pad]], 1), r)[:, pad:pad + x.shape[1]]


def _close_wrap(x):
    """Gradient-domain wrap closure: the step between the last and the first column, split in half and faded out over 1/16
    of the width on each side, so the texture repeats with no seam at all."""
    w = x.shape[1]; k = max(8, w // 16)
    d = (x[:, -1] - x[:, 0])[:, None, :]                   # per row
    t = (1.0 - np.arange(k, dtype=np.float32) / k)[None, :, None]
    x = x.copy()
    x[:, :k] += 0.5 * d * t
    x[:, w - k:] -= 0.5 * d * t[:, ::-1]
    return np.clip(x, 0.0, 1.0)


def compose(name, raw):
    """Painting -> seamless, colour-locked 8x image of the joined backdrop (RGBA)."""
    art = joined(name)
    ref, m = reference(name)
    P = np.asarray(raw.convert('RGB'), dtype=np.float32) / 255.0
    sx = raw.width / ref.width
    mp, wp = int(round(m * sx)), int(round(art.width * sx))
    C = P[:, mp:mp + wp].copy()
    # the left edge must continue the right edge: the painting's right margin (P[mp + wp + x]) and its own start (P[mp + x])
    # show the same stretch of the reference. Hand over from the margin to the start in a narrow band placed where the two
    # agree best (a wide fade ghosts objects that the two copies placed differently)
    b = max(8, min(int(mp * 0.9), int(wp * 0.06)))
    mr = min(mp, P.shape[1] - (mp + wp))                   # right margin actually painted (rounding)
    b = min(b, mr - 1)
    diff = np.abs(P[:, mp + wp:mp + wp + mr] - P[:, mp:mp + mr]).mean(axis=(0, 2))
    win = np.convolve(diff, np.ones(b) / b, mode='valid')[:mr - b]
    x0 = int(np.argmin(win)) if len(win) else 0
    t = np.linspace(0.0, 1.0, b, dtype=np.float32)
    s = (t * t * (3 - 2 * t))[None, :, None]
    C[:, :x0] = P[:, mp + wp:mp + wp + x0]
    C[:, x0:x0 + b] = P[:, mp + wp + x0:mp + wp + x0 + b] * (1 - s) + P[:, mp + x0:mp + x0 + b] * s
    T = (art.width * 8, art.height * 8)
    C = _wrap_resize(C, T)
    painted = C.copy()
    # colour lock: large-scale colour of the arcade art, detail of the painting (both blurred with wrap-around padding, so
    # the lock cannot open a step at the wrap edge)
    flat = Image.new('RGBA', art.size, BG + (255,)); flat.alpha_composite(art)      # cut-outs: over the backdrop they were painted on
    up = _wrap_resize(np.asarray(flat.convert('RGB'), dtype=np.float32) / 255.0, T, Image.BICUBIC)
    r = T[0] / 20.0
    C = np.clip(C + 0.85 * (_wrap_blur(up, r) - _wrap_blur(C, r)), 0.0, 1.0)
    # dark lock: where the arcade art is near black (the K1 ring's foot, night skies) the painting keeps that darkness. Cards
    # the game lays over a backdrop (K1's treeline fade card) end against those dark bands; a brighter painting there
    # would show their ends as seams
    upb = _wrap_blur(up, T[0] / 80.0)
    lum = (upb * np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)).sum(-1)
    dark = np.clip((0.10 - lum) / 0.06, 0.0, 1.0)[..., None]
    C = C * (1.0 - dark) + upb * dark
    # edge lock: the top and bottom rows meet the sky and the horizon fill (docs/NEXTGEN_OPTIONS_horizon.md), which are
    # measured from and blended against this far art: over the outer 4 % of the height the painting fades to the arcade
    # art's smooth colour, so the card edges join the horizon exactly as the original did
    k = max(4, T[1] // 25)
    ramp = (np.arange(k, dtype=np.float32) / k)[:, None, None]
    ramp = ramp * ramp * (3 - 2 * ramp)
    smooth = _wrap_blur(up, T[0] / 160.0)
    C[:k] = smooth[:k] * (1 - ramp) + C[:k] * ramp
    C[-k:] = smooth[-k:] * (1 - ramp[::-1]) + C[-k:] * ramp[::-1]
    C = _close_wrap(C)
    alpha = np.asarray(art.getchannel('A').resize(T, Image.LANCZOS), dtype=np.float32) / 255.0
    if (np.asarray(art.getchannel('A')) < 250).any():
        # cut-out: the arcade silhouette stays the alpha. Not used for the installed set: the paintings did not keep the
        # arcade silhouettes (cloud bank, treeline, bushes), so those keep their pack images (docs/HD_WORLD_TEXTURES.md)
        alpha = np.clip((alpha - 0.5) * 1.6 + 0.5, 0.0, 1.0)
    else:
        alpha[:] = 1.0
    if name in FLATTEN:
        # strips repeated many times around the level: a bright or dark column inside one tile becomes a stripe on every
        # repeat, so the large-scale left-right brightness variation is divided out (vertical structure and detail stay)
        lum = (C * np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)).sum(-1)
        col = _wrap_blur(np.repeat(lum.mean(0, keepdims=True)[..., None], 3, -1).repeat(8, 0), T[0] / 10.0)[0, :, 0]
        C = np.clip(C * (lum.mean() / np.maximum(col, 1e-3))[None, :, None] ** FLATTEN[name], 0.0, 1.0)
    if name in TOP_FADE:
        # strips whose top meets the level's own fog or sky: the top dissolves through alpha (the cards blend ONE /
        # INV_SRC_ALPHA, so whatever is behind shows), and dark trunks and branches keep their alpha longer than the mist
        # between them, so the canopy breaks up into the sky instead of ending in a line
        f = TOP_FADE[name]
        y = (np.arange(T[1], dtype=np.float32) / T[1])[:, None]
        ramp = np.clip(y / f, 0.0, 1.0); ramp = ramp * ramp * (3 - 2 * ramp)
        lum = (C * np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)).sum(-1)
        ref = np.percentile(lum, 70)
        dark = np.clip((ref - lum) / max(ref * 0.6, 1e-3), 0.0, 1.0)
        dark = np.asarray(Image.fromarray((dark * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(T[0] / 1200 + 0.5)), dtype=np.float32) / 255.0
        alpha = np.minimum(alpha, np.clip(ramp * ramp + dark * np.sqrt(ramp) * 1.6, 0.0, 1.0))
    return Image.fromarray(np.concatenate([np.clip(C * 255.0 + 0.5, 0, 255), alpha[..., None] * 255.0], -1).astype(np.uint8), 'RGBA')


def picks(a):
    return json.load(open(a.pick)) if a.pick else {n: a.seeds[0] for n in BACKDROPS}


def cmd_compose(a):
    (OUT / 'final').mkdir(parents=True, exist_ok=True)
    for n, seed in picks(a).items():
        if a.only and n not in a.only: continue
        src = OUT / 'raw' / f'{n}_s{seed}.png'
        if not src.exists(): print('missing', src); continue
        im = compose(n, Image.open(src))
        x = 0
        for k in BACKDROPS[n][0]:
            w = arcade(k).width * 8
            im.crop((x, 0, x + w, im.height)).save(OUT / 'final' / f'{k}.png'); x += w
        print('composed', n, seed, flush=True)


def cmd_install(a):
    """8x masters into hd_textures/ (the pack source packaging converts), exact 4x WebP into ready/hd_textures (works with
    the READY program before it is rebuilt with 8x world support)."""
    import subprocess
    for n, _ in picks(a).items():
        if a.only and n not in a.only: continue
        for k in BACKDROPS[n][0]:
            im = Image.open(OUT / 'final' / f'{k}.png')
            cut = im.getchannel('A').getextrema()[0] < 250
            for pack, fac in ((ROOT / 'hd_textures', 8), (ROOT / 'ready/hd_textures', 4)):
                if not pack.exists(): continue
                img = im if fac == 8 else im.resize((im.width // 2, im.height // 2), Image.LANCZOS)
                keep = OUT / 'replaced' / pack.relative_to(ROOT).as_posix().replace('/', '_')
                keep.mkdir(parents=True, exist_ok=True)
                for ext in ('jpg', 'png', 'webp'):                 # the previous pack image is kept (reversible), never deleted
                    old = pack / f'{k}.{ext}'
                    if old.exists():
                        if not (keep / old.name).exists(): old.replace(keep / old.name)
                        else: old.unlink()
                if pack.name == 'hd_textures' and pack.parent == ROOT:
                    ext = 'png' if cut else 'jpg'
                    (img if cut else img.convert('RGB')).save(pack / f'{k}.{ext}', **({} if cut else {'quality': 95, 'subsampling': 0}))
                else:
                    ext = 'webp'
                    img.save(pack / f'{k}.webp', quality=92, method=6, exact=True, lossless=False, alpha_quality=100)
                idx = pack / 'index.txt'
                lines = [l for l in idx.read_text().splitlines() if l and not l.startswith(k + ' ')]
                lines.append(f'{k} {ext}')
                idx.write_bytes(('\n'.join(sorted(lines)) + '\n').encode())   # LF, as the packs are stored (write_text gives CRLF on Windows)
            print('installed', n, k, flush=True)


def cmd_review(a):
    from PIL import ImageDraw
    rows = []
    for n, seed in picks(a).items():
        if a.only and n not in a.only: continue
        f = OUT / 'final'
        ks = BACKDROPS[n][0]
        if not all((f / f'{k}.png').exists() for k in ks): continue
        art = joined(n).convert('RGB')
        new = Image.new('RGBA', (art.width * 8, art.height * 8)); x = 0
        for k in ks:
            i = Image.open(f / f'{k}.png'); new.paste(i, (x, 0)); x += i.width
        H = 360; W = int(art.width * H / art.height)
        row = Image.new('RGB', (W * 2 + 8, H + 18), (30, 30, 30))
        row.paste(art.resize((W, H), Image.NEAREST), (0, 18))
        bg = Image.new('RGBA', new.size, (110, 100, 140, 255)); bg.alpha_composite(new)   # cut-outs over a light sky: halos show
        row.paste(bg.convert('RGB').resize((W, H), Image.LANCZOS), (W + 8, 18))
        ImageDraw.Draw(row).text((4, 3), f'{n} s{seed}  arcade | painted', fill=(255, 255, 0))
        rows.append(row)
    for i in range(0, len(rows), 4):
        grp = rows[i:i + 4]
        sh = Image.new('RGB', (max(r.width for r in grp), sum(r.height for r in grp)), (30, 30, 30)); y = 0
        for r in grp: sh.paste(r, (0, y)); y += r.height
        sh.save(OUT / f'review_{i // 4}.jpg', quality=88)
        print('review', OUT / f'review_{i // 4}.jpg')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'paint', 'compose', 'install', 'review'])
    ap.add_argument('--only', type=lambda s: s.split(','))
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=4.0)
    ap.add_argument('--pick')
    a = ap.parse_args()
    if a.phase in ('encode', 'paint'):
        from gpu_lock import gpu_lock
        with gpu_lock():
            globals()['cmd_' + a.phase](a)
    else:
        globals()['cmd_' + a.phase](a)


if __name__ == '__main__':
    main()
