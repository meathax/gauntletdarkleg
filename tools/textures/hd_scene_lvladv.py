"""Level-advance treasure room (game state 0x4012, model set /lvladv, shared with /retire) redrawn at 4x.

The room is drawn through the WORLD texture cache (every /lvladv key is traced as `HD texture miss` with
GDL_TEXTURE_TRACE=1), so the output is a world-pack drop-in: build/agent_lvladv/out/world/<key>.jpg|png + index.txt.
hd_catalog.py classes the whole set 'excluded' (group 'other'), so hd_world_package.py would never pick it up on its
own; see docs/HD_SCENE_LVLADV.md for the merge.

Recipes (61 textures, all in catalog.json with '/lvladv' in dirs):
  backdrop  the two sky panoramas, each ASSEMBLED as one 512 x 256 picture before the redraw and split again, so the
            join between its two 256 x 256 tiles stays continuous (lava f5c3|5cf2 open at both ends; blue sky
            7010|52f6 wraps round, refined with horizontal wrap padding).
  stone     columns, floor/platform slabs, frieze, capitals, gargoyle atlas, rock: RealVisXL V5 + ControlNet-Union
            promax (Tile + Canny) img2img over a 4xTextureDAT2 base at 6-16x working size (circular convolution
            padding for tiling textures), colour-locked to the original, reduced to 4x.
  item      the 18 /items/level{A5,B6,C5,D5} textures the set also uses: same, lighter; <=32 px ones DAT2 only.
  smoke     the 30 32 x 16 smoke-puff animation frames: no SDXL (fx recipe of hd_world_batch: 40% DAT2 over a
            smooth 4x, colour-locked, smooth alpha) so the frames stay alike.
Usage (venv with torch/diffusers/spandrel, e.g. build/hdtex_samples_20261125/venv):
  python -I tools/textures/hd_scene_lvladv.py gen --seeds 1,2,3 [--only KEY ...]   # GPU (takes gpu_lock)
  python -I tools/textures/hd_scene_lvladv.py pick                                # out/world from PICKS
  python -I tools/textures/hd_scene_lvladv.py sheet KEY ...                       # candidate sheets
"""
import argparse, json, math, os, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
os.environ.setdefault('HF_HUB_OFFLINE', '1')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_world_samples as H                                   # colour_lock, preclean, run_sr, resize, wrap_blur

CAT = ROOT / 'build/hdtex_full'
WORK = ROOT / 'build/hdtex_samples_20261125'                  # models/4xTextureDAT2_otf.safetensors
SCN = ROOT / 'build/hdscene/lvladv'
OUT = ROOT / 'build/agent_lvladv/out/world'

STYLE = ', dark gothic fantasy, ancient temple, rich hand-painted detail, crisp, sharp focus, highly detailed'
NEG = ('blurry, soft, lowres, jpeg artifacts, noise, text, letters, watermark, logo, frame, border, cartoon, flat, '
       'oversaturated, people, perspective')
STONE = 'weathered carved stone'
PROMPTS = {
    '3ea24023c26436fa': 'four polished cream marble floor slabs with fine veins, hairline cracks and chipped edges, dark grout',
    '27b8cb9b0cac9115': 'grey granite temple floor slabs with deep branching cracks and dark mossy grout lines',
    '910a7c0a126ce011': 'weathered tan limestone wall blocks with deep branching cracks and dark mossy joints',
    'f61b1a5c190643c9': 'weathered tan limestone column masonry, deep branching cracks, one horizontal mortar joint',
    'e34404054d054b07': 'carved limestone ionic column capital, spiral volute ornament above a cracked carved stone band',
    'ba97c15df6bc9a3d': 'dark slate stone pillar with a carved relief of a standing horned demon warrior, cracked stone below',
    '8bda1c0aaf5166cc': 'carved limestone frieze with a row of deep fluted grooves, cracked weathered stone bands',
    'dca16da0a73e7af4': 'carved stone gargoyle body parts on black: weathered brown stone wings, torso, clawed feet and a '
                        'grinning demon face',
    '6a9198ed66057136': 'weathered brown carved stone fragment with chiselled facets on black',
}
BACKDROPS = {
    'lava': (('f5c3d7abc203b546', '5cf27363b16afc54'), False,
             'cinematic photograph of a volcanic hellscape at dusk: erupting volcanic vents with towering billowing '
             'black ash clouds lit red from below and roaring flames, rugged black basalt lava-rock shores with fine '
             'rocky detail, a glowing molten lava lake mirroring the fire, blood-orange burning sky with streaked clouds'),
    'sky': (('7010034cf8e8f515', '52f6b6ef6e8f0943'), True,
            'cinematic landscape photograph: rugged green mountain range with forests and rocky cliffs, luminous blue '
            'sky with sunlit clouds and a bright sun glow, a wide river with sparkling rippling water in the foreground'),
}
ITEM = ('organic fantasy creature texture: mossy green scaled hide, hanging moss strands, glowing slime, tiger-striped '
        'fur and carved wooden mask details')
NO_TILE = {'dca16da0a73e7af4', '19754969844c1e2f'}             # atlases on black: no wrap padding
STRENGTH = {'stone': 0.50, 'item': 0.40, 'backdrop': 0.62}
TILE_CS = {'stone': 0.60, 'item': 0.75, 'backdrop': 0.45}
CANNY_CS = 0.25


def rows():
    c = json.loads((CAT / 'catalog.json').read_text(encoding='utf-8'))
    return [r for r in c if any('lvladv' in d for d in r['dirs'])]


def load(key):
    return np.asarray(Image.open(CAT / 'originals' / f'{key}.png').convert('RGBA'), np.float32) / 255


def kind(r):
    k = r['key']
    if any(k in v[0] for v in BACKDROPS.values()):
        return 'backdrop'
    if r['translucent']:
        return 'smoke'
    if k in PROMPTS:
        return 'stone'
    return 'item'


def tiling(key, rgb):
    from hd_world_batch import is_tiling
    return key not in NO_TILE and is_tiling(rgb)


def to8(a):
    return Image.fromarray(np.clip(a * 255 + .5, 0, 255).astype(np.uint8))


class Eng:
    def __init__(self, sdxl=True):
        import torch, spandrel
        self.torch = torch
        self.dat = spandrel.ModelLoader().load_from_file(str(WORK / 'models/4xTextureDAT2_otf.safetensors')).eval().to('cuda')
        self.pipe = None
        if sdxl:
            from hd_select_sdxl import pipe_load
            self.pipe = pipe_load(); self.pipe.set_progress_bar_config(disable=True)
        self.pad = None

    def set_padding(self, circular):
        mode = 'circular' if circular else 'zeros'
        if self.pad == mode or self.pipe is None:
            return
        for mod in (self.pipe.unet, self.pipe.vae, self.pipe.controlnet):
            for m in mod.modules():
                if isinstance(m, self.torch.nn.Conv2d):
                    m.padding_mode = mode
        self.pad = mode

    def sr(self, a, tile):
        return H.run_sr(self.dat, H.preclean(a, tile), tile, 'cuda')

    def diffuse(self, base, prompt, tile, strength, cs, seed, canny_cs=CANNY_CS, style=STYLE):
        from hd_select_sdxl import canny
        self.set_padding(tile)
        im = to8(base)
        r = self.pipe(prompt=prompt + style, negative_prompt=NEG, image=im, control_image=[im, canny(im)],
                      control_mode=[6, 3], controlnet_conditioning_scale=[cs, canny_cs], strength=strength,
                      num_inference_steps=40, guidance_scale=5.5, width=im.width, height=im.height,
                      generator=self.torch.Generator('cuda').manual_seed(seed)).images[0]
        return np.asarray(r, np.float32) / 255


def work_scale(w, h):
    s = max(4, math.ceil(384 / min(w, h)), math.ceil(1024 / max(w, h)))
    while max(w, h) * s > 2048 and s > 4:
        s -= 1
    return s


def refine(eng, src, prompt, tile, k, seed, scale=None):
    """src float RGB (h, w, 3) -> 4x float RGB, SDXL-refined and colour-locked."""
    h, w = src.shape[:2]
    s = scale or work_scale(w, h)
    dat = H.colour_lock(eng.sr(src, tile), src, tile)
    base = H.resize(dat, (w * s // 8 * 8 if w * s % 8 else w * s, h * s))
    d = eng.diffuse(base, prompt, tile, STRENGTH[k], TILE_CS[k], seed)
    d = H.colour_lock(d, src, tile, sigma_src=1.2)
    return H.resize(d, (w * 4, h * 4), Image.LANCZOS)


def backdrop(eng, name, seed):
    keys, wrap, prompt = BACKDROPS[name]
    src = np.concatenate([load(k)[..., :3] for k in keys], axis=1)           # 512 x 256 panorama
    h, w = src.shape[:2]
    pad = 64 if wrap else 0
    if pad:                                                                  # horizontal wrap context, cropped after
        src_p = np.concatenate([src[:, -pad:], src, src[:, :pad]], axis=1)
    else:
        src_p = src
    s = 4
    base = H.resize(src_p, (src_p.shape[1] * s, h * s), Image.BICUBIC)    # smooth base: DAT2 turned the painted
    # rock into swirls that SDXL then amplified (trial 1); a soft base lets it paint real rock and smoke
    eng.pipe.vae.enable_tiling()                                             # 2048-2560 px wide decode
    d = eng.diffuse(base, prompt, False, STRENGTH['backdrop'], TILE_CS['backdrop'], seed, canny_cs=0.0,
                    style=', dark fantasy, photorealistic, highly detailed, sharp focus, 8k')
    eng.pipe.vae.disable_tiling()
    d = H.colour_lock(d, src_p, False, sigma_src=1.0)
    d = d[:, pad * 4:pad * 4 + w * 4]
    return {k: d[:, i * 1024:(i + 1) * 1024] for i, k in enumerate(keys)}


def smoke(eng, a):
    rgb = a[..., :3]; al = a[..., 3]
    from hd_world_batch import extend_rgb
    src = extend_rgb(a)
    h, w = al.shape
    lan = H.resize(src, (w * 4, h * 4))
    dat = H.run_sr(eng.dat, H.preclean(src, False), False, 'cuda')
    out = H.colour_lock(0.4 * dat + 0.6 * lan, src, False)
    a4 = H.resize(np.repeat(al[..., None], 3, 2), (w * 4, h * 4), Image.BICUBIC)[..., 0]
    a4 = H.wrap_blur(a4[..., None], 1.0, False)[..., 0]
    return out, np.clip(a4, 0, 1)


def save_cand(key, seed, rgb, a4=None):
    d = SCN / 'cand'; d.mkdir(parents=True, exist_ok=True)
    im = to8(rgb)
    if a4 is not None:
        im = Image.fromarray(np.dstack([np.asarray(im), (np.clip(a4, 0, 1) * 255 + .5).astype(np.uint8)]), 'RGBA')
    im.save(d / f'{key}_s{seed}.png')


def gen(seeds, only):
    from gpu_lock import gpu_lock
    R = rows()
    with gpu_lock():
        eng = Eng(sdxl=True)
        for name, (keys, _, _) in BACKDROPS.items():
            if only and not set(keys) & set(only):
                continue
            for seed in seeds:
                for k, v in backdrop(eng, name, seed).items():
                    save_cand(k, seed, v)
                print('backdrop', name, seed, flush=True)
        for r in R:
            k = r['key']; kd = kind(r)
            if kd == 'backdrop' or (only and k not in only):
                continue
            a = load(k)
            if kd == 'smoke':
                out, a4 = smoke(eng, a); save_cand(k, 0, out, a4); continue
            src = a[..., :3]; t = tiling(k, src)
            if kd == 'item' and max(r['width'], r['height']) <= 32:
                save_cand(k, 0, H.colour_lock(eng.sr(src, t), src, t)); continue
            prompt = PROMPTS.get(k, ITEM)
            for seed in (seeds if kd == 'stone' else seeds[:1]):
                save_cand(k, seed, refine(eng, src, prompt, t, kd, seed))
                print(kd, k, seed, 'tile' if t else '', flush=True)


PICKS = {}            # key -> seed (review); default: the first seed generated (smoke / tiny items: 0)


def pick():
    OUT.mkdir(parents=True, exist_ok=True)
    lines = []
    for r in rows():
        k = r['key']
        cands = sorted((SCN / 'cand').glob(f'{k}_s*.png'), key=lambda p: int(p.stem.split('_s')[1]))
        seed = PICKS.get(k)
        f = next((p for p in cands if seed is not None and p.stem.endswith(f'_s{seed}')), cands[0] if cands else None)
        if f is None:
            print('MISSING', k); continue
        im = Image.open(f)
        if kind(r) == 'backdrop':                       # SDXL at 4x leaves the painting a touch soft
            from PIL import ImageFilter
            im = im.convert('RGB').filter(ImageFilter.UnsharpMask(radius=2, percent=45, threshold=2))
        assert im.size == (r['width'] * 4, r['height'] * 4), (k, im.size)
        if im.mode == 'RGBA':
            im.save(OUT / f'{k}.png', optimize=True); lines.append(f'{k} png')
        else:
            im.convert('RGB').save(OUT / f'{k}.jpg', quality=92, subsampling=0, optimize=True); lines.append(f'{k} jpg')
    (OUT / 'index.txt').write_bytes(('\n'.join(sorted(lines)) + '\n').encode('ascii'))
    print(len(lines), 'textures in', OUT)


def merge(base, dst):
    """Test pack: hard links of the base world pack plus out/world, one merged index.txt (verification only)."""
    dst.mkdir(parents=True, exist_ok=False)
    idx = {}
    for src in (base, OUT):
        for l in (src / 'index.txt').read_text().split('\n'):
            if l.strip():
                k, e = l.split(); idx[k] = (src, e)
    for k, (src, e) in idx.items():
        os.link(src / f'{k}.{e}', dst / f'{k}.{e}')
    (dst / 'index.txt').write_bytes(('\n'.join(f'{k} {e}' for k, (_, e) in sorted(idx.items())) + '\n').encode('ascii'))
    print(len(idx), 'entries in', dst)


def sheet(keys, out):
    """Original (nearest 4x) next to every candidate, each at 4x, one row per key."""
    tiles = []
    for k in keys:
        o = Image.open(CAT / 'originals' / f'{k}.png').convert('RGB')
        row = [o.resize((o.width * 4, o.height * 4), Image.BICUBIC)]
        row += [Image.open(p).convert('RGB') for p in sorted((SCN / 'cand').glob(f'{k}_s*.png'))]
        tiles.append(row)
    W = max(sum(i.width + 8 for i in r) for r in tiles); Hh = sum(max(i.height for i in r) + 8 for r in tiles)
    sh = Image.new('RGB', (W, Hh), (40, 0, 40)); y = 0
    for r in tiles:
        x = 0
        for i in r:
            sh.paste(i, (x, y)); x += i.width + 8
        y += max(i.height for i in r) + 8
    sh.save(out, quality=90)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=['gen', 'pick', 'sheet', 'merge'])
    ap.add_argument('keys', nargs='*')
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--out', default=str(ROOT / 'build/agent_lvladv/sheet_cand.jpg'))
    a = ap.parse_args()
    if a.cmd == 'gen':
        gen(a.seeds, a.only)
    elif a.cmd == 'pick':
        pick()
    elif a.cmd == 'merge':
        merge(ROOT / 'ready/hd_textures', Path(a.out))
    else:
        sheet(a.keys, a.out)
