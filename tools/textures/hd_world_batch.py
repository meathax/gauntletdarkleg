"""Whole-game world-texture HD pass (terrain, buildings, objects; never players/monsters/effects/UI).

Per unique texture (identity key from hd_catalog.py):
  1. flat/gradient            -> bicubic 4x (no AI)
  2. tiny (max side <= 32)    -> pre-clean + TextureDAT2 x4 + low-frequency colour lock
  3. everything else          -> SDXL + ControlNet-Tile refine of the DAT2/RealESRGAN base at an 8x/4x working
                                 size (circular padding when the texture tiles), colour-locked to the original,
                                 then downsampled to the final 4x. Gated by round-trip structure, hallucination
                                 and seam checks; falls back strong -> light -> DAT2 -> bicubic.
--class object (hd_catalog.py 'object': spawners, alpha-edged props, shots, pickup icons) uses alpha_kind:
  fx    (glows, sparkles, lightning)  -> 40% DAT2 over a smooth 4x, colour-locked, smooth alpha; never SDXL
  soft  (antialiased/soft edges)      -> as above per size, SDXL light only when >= 60% of texels are opaque
  solid (opaque or hard cutout)       -> the world recipe
  Alpha is enlarged with Real-ESRGAN (gated on coverage; bicubic fallback), and textures of one model set with
  the same size share a seed so damage stages and animation frames are refined alike.
Final files are exactly 4x the source size (old cache contract): <key>.jpg for opaque, <key>.png for cutouts.
Resumable; results.jsonl records the method, gate metrics and time for every texture.
"""
import argparse, io, json, os, sys, time, zlib
from pathlib import Path
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_world_samples as H  # colour_lock, preclean, run_sr, resize, wrap_blur, STYLE, NEG

LABELS = [
    ('stone brick wall', 'weathered fantasy castle stone brick wall'),
    ('cobblestone floor', 'cobblestone floor'),
    ('smooth stone slab', 'worn stone slab'),
    ('carved stone relief', 'carved ancient stone relief'),
    ('rough rock', 'rough rock surface'),
    ('marble', 'polished marble'),
    ('sand', 'desert sand'),
    ('dirt ground', 'packed earth dirt ground with small stones'),
    ('mud', 'wet mud'),
    ('grass', 'grass'),
    ('moss', 'moss'),
    ('leaves foliage', 'leafy foliage'),
    ('vines and roots', 'tangled vines and roots'),
    ('tree bark', 'rough tree bark'),
    ('wooden planks', 'old wooden planks'),
    ('wooden beam', 'weathered wooden beam'),
    ('log end grain', 'cut log end grain with growth rings'),
    ('straw', 'straw and hay'),
    ('cloth fabric', 'woven cloth fabric'),
    ('leather', 'worn leather'),
    ('rusty iron metal', 'rusty iron metal'),
    ('metal plate with rivets', 'riveted metal plate'),
    ('gold and gems', 'ornate gold and gems'),
    ('bones and skulls', 'bones and skulls'),
    ('lava', 'molten lava rock'),
    ('ice and snow', 'ice and snow'),
    ('water', 'water ripples'),
    ('ornate tiles', 'ornate patterned tiles'),
    ('carpet rug', 'patterned carpet rug'),
    ('glass', 'stained glass'),
    ('wallpaper pattern', 'decorative wall pattern'),
    ('crate or barrel', 'wooden crate or barrel'),
    ('door', 'heavy wooden door with iron bands'),
    ('treasure chest', 'treasure chest panel'),
    ('sky clouds', 'cloudy sky'),
    ('runes and glyphs', 'glowing runes carved into stone'),
]


def seed_of(key):
    return zlib.crc32(key.encode()) & 0x7fffffff


def lum_of(a):
    return a @ np.array([.299, .587, .114], np.float32)


def is_tiling(rgb):
    """Seam test: neighbour difference across the wrap edge vs across interior columns/rows."""
    l = lum_of(rgb)
    h, w = l.shape
    if min(h, w) < 16:
        return False
    sx = np.abs(l[:, 0] - l[:, -1]).mean()
    sy = np.abs(l[0, :] - l[-1, :]).mean()
    ix = np.abs(l[:, 1:] - l[:, :-1]).mean() + 1e-3
    iy = np.abs(l[1:, :] - l[:-1, :]).mean() + 1e-3
    return bool(sx <= 1.6 * ix + 0.004 and sy <= 1.6 * iy + 0.004)


def flatness(rgb):
    l = lum_of(rgb)
    gx = np.abs(np.diff(l, axis=1)).mean() * 255
    return float(l.std() * 255), float(gx)


def lap_energy(a):
    import cv2
    g = lum_of(a).astype(np.float32)
    return float(cv2.Laplacian(g, cv2.CV_32F).var())


def ncc(a, b):
    a = a - a.mean(); b = b - b.mean()
    return float((a * b).sum() / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-6))


def box_down(a, w, h):
    return H.resize(a, (w, h), Image.BOX)


def seam_ratio(out):
    l = lum_of(out)
    sx = np.abs(l[:, 0] - l[:, -1]).mean(); sy = np.abs(l[0, :] - l[-1, :]).mean()
    ix = np.abs(l[:, 1:] - l[:, :-1]).mean() + 1e-4; iy = np.abs(l[1:, :] - l[:-1, :]).mean() + 1e-4
    return float(max(sx / ix, sy / iy))


def gate(out, src, base4, lanczos4, tiling):
    """Return (ok, metrics). out/base4 are float RGB at working res and 4x res."""
    h, w = src.shape[:2]
    small = box_down(out, w, h)
    blur = lambda a: H.wrap_blur(a, 0.8, tiling)
    n = ncc(lum_of(blur(small)), lum_of(blur(src)))
    cdiff = float(np.abs(small.reshape(-1, 3).mean(0) - src.reshape(-1, 3).mean(0)).max())
    out4 = H.resize(out, (w * 4, h * 4))
    e_ratio = lap_energy(out4) / (lap_energy(base4) + 1e-6)
    e_soft = lap_energy(out4) / (lap_energy(lanczos4) + 1e-6)
    seam = seam_ratio(out4) if tiling else 0.0
    m = dict(ncc=round(n, 4), colour=round(cdiff, 4), energy=round(e_ratio, 3), soft=round(e_soft, 2), seam=round(seam, 3))
    ok = n >= 0.93 and cdiff <= 0.045 and e_ratio <= 3.2 and e_soft >= 0.9 and (not tiling or seam <= 3.5)
    return ok, m


class Engine:
    def __init__(self, w, use_clip=True):
        import torch, spandrel
        from diffusers import StableDiffusionXLControlNetImg2ImgPipeline, ControlNetModel, AutoencoderKL
        self.torch = torch
        dev = 'cuda'
        self.sr = {
            'realesrgan': spandrel.ModelLoader().load_from_file(str(w / 'models/RealESRGAN_x4plus.pth')).eval().to(dev),
            'texdat': spandrel.ModelLoader().load_from_file(str(w / 'models/4xTextureDAT2_otf.safetensors')).eval().to(dev),
        }
        dt = torch.float16
        cn = ControlNetModel.from_pretrained('xinsir/controlnet-tile-sdxl-1.0', torch_dtype=dt)
        vae = AutoencoderKL.from_pretrained('madebyollin/sdxl-vae-fp16-fix', torch_dtype=dt)
        snap = sorted((Path(os.environ['HF_HOME']) / 'hub/models--stabilityai--stable-diffusion-xl-base-1.0/snapshots').iterdir())[-1]
        self.pipe = StableDiffusionXLControlNetImg2ImgPipeline.from_pretrained(snap, controlnet=cn, vae=vae, torch_dtype=dt, variant='fp16').to('cuda')
        self.pipe.set_progress_bar_config(disable=True)
        self.pad_mode = None
        self.clip = None
        if use_clip:
            from transformers import CLIPModel, CLIPProcessor
            self.clip = CLIPModel.from_pretrained('openai/clip-vit-large-patch14', torch_dtype=dt).to('cuda').eval()
            self.clipp = CLIPProcessor.from_pretrained('openai/clip-vit-large-patch14')
            with torch.no_grad():
                t = self.clipp(text=[f'a game texture of {a}' for a, _ in LABELS], return_tensors='pt', padding=True).to('cuda')
                f = self.clip.text_projection(self.clip.text_model(**t).pooler_output)
                self.text_f = f / f.norm(dim=-1, keepdim=True)

    def tag(self, rgb):
        if self.clip is None:
            return 'material surface', None
        torch = self.torch
        im = Image.fromarray(np.clip(H.resize(rgb, (224, 224)) * 255 + .5, 0, 255).astype(np.uint8))
        with torch.no_grad():
            x = self.clipp(images=im, return_tensors='pt').to('cuda')
            f = self.clip.visual_projection(self.clip.vision_model(pixel_values=x['pixel_values'].half()).pooler_output)
            f = f / f.norm(dim=-1, keepdim=True)
            s = (f @ self.text_f.T)[0].float().cpu().numpy()
        i = int(s.argmax())
        return LABELS[i][1], LABELS[i][0]

    def set_padding(self, circular):
        mode = 'circular' if circular else 'zeros'
        if self.pad_mode == mode:
            return
        for mod in (self.pipe.unet, self.pipe.vae, self.pipe.controlnet):
            for m in mod.modules():
                if isinstance(m, self.torch.nn.Conv2d):
                    m.padding_mode = mode
        self.pad_mode = mode

    def diffuse(self, base_a, tw, th, prompt, tiling, strength, cs, seed):
        self.set_padding(tiling)
        base = Image.fromarray(np.clip(H.resize(base_a, (tw, th)) * 255 + .5, 0, 255).astype(np.uint8))
        g = self.torch.Generator('cuda').manual_seed(seed)
        img = self.pipe(prompt=prompt + H.STYLE, negative_prompt=H.NEG, image=base, control_image=base,
                        strength=strength, num_inference_steps=36, guidance_scale=6.5,
                        controlnet_conditioning_scale=cs, width=tw, height=th, generator=g).images[0]
        return np.asarray(img, np.float32) / 255


def extend_rgb(rgba):
    rgb = rgba[..., :3].copy(); valid = rgba[..., 3] > 0.01
    if valid.all() or not valid.any():
        return np.where(valid[..., None], rgb, rgb.mean((0, 1)))
    for _ in range(max(rgb.shape[:2])):
        acc = np.zeros(rgb.shape, np.float32); cnt = np.zeros(valid.shape, np.float32)
        vp = np.pad(valid, 1); rp = np.pad(rgb, ((1, 1), (1, 1), (0, 0)))
        h, w = valid.shape
        for dy, dx in [(-1, 0), (1, 0), (0, -1), (0, 1)]:
            v = vp[1 + dy:1 + dy + h, 1 + dx:1 + dx + w]
            acc += rp[1 + dy:1 + dy + h, 1 + dx:1 + dx + w] * v[..., None]; cnt += v
        take = (~valid) & (cnt > 0)
        rgb[take] = acc[take] / cnt[take, None]; valid |= take
        if valid.all():
            break
    return rgb


def alpha_up(eng, alpha, kind, size4):
    bic = H.resize(np.repeat(alpha[..., None], 3, 2), size4, Image.BICUBIC)[..., 0]
    if kind is None or kind == 'fx' or min(alpha.shape) < 4:
        return (np.clip((bic - 0.5) * 1.15 + 0.5, 0, 1) if kind is None else bic), 'bicubic'
    sr = H.run_sr(eng.sr['realesrgan'], np.repeat(alpha[..., None], 3, 2), False, 'cuda').mean(2)
    sr = H.resize(np.repeat(sr[..., None], 3, 2), size4, Image.LANCZOS)[..., 0]
    if kind == 'solid':
        sr = np.clip((sr - 0.5) * 1.1 + 0.5, 0, 1)
    err = float(np.abs(box_down(np.repeat(sr[..., None], 3, 2), alpha.shape[1], alpha.shape[0])[..., 0] - alpha).mean())
    return (sr, 'esrgan') if err <= 0.06 else (bic, 'bicubic')


def process(eng, row, orig_dir):
    key = row['key']
    im = Image.open(orig_dir / f'{key}.png').convert('RGBA')
    rgba = np.asarray(im, np.float32) / 255
    h, w = rgba.shape[:2]
    alpha = rgba[..., 3]
    cutout = bool((alpha < 0.99).any())
    src = extend_rgb(rgba)
    tiling = (not cutout) and is_tiling(src)
    std, grad = flatness(src)
    t0 = time.time()
    kind = row.get('alpha_kind') if row.get('class') == 'object' else None
    info = dict(key=key, w=w, h=h, tiling=tiling, cutout=cutout, std=round(std, 2), kind=kind)
    size4 = (w * 4, h * 4)
    lanczos4 = H.resize(src, size4)
    opaque = float((alpha > 0.94).mean())
    if kind == 'fx' and not (std < 4.0 or grad < 0.9):
        dat = H.run_sr(eng.sr['texdat'], H.preclean(src, False), False, 'cuda')
        out, info['method'] = H.colour_lock(0.4 * dat + 0.6 * lanczos4, src, False), 'fx'
    elif std < 4.0 or grad < 0.9:
        out, info['method'] = lanczos4, 'smooth'
    else:
        clean = H.preclean(src, tiling)
        dat = H.run_sr(eng.sr['texdat'], clean, tiling, 'cuda')
        anch = H.colour_lock(dat, src, tiling)
        info['method'] = 'dat2'
        out = anch
        small = max(w, h) <= 32 or min(w, h) < 48 or (kind == 'soft' and opaque < 0.6)
        if not small:
            prompt_core, label = eng.tag(src)
            info['label'] = label
            s = 8 if max(w, h) <= 128 else 4
            tw, th = w * s, h * s
            if max(tw, th) < 640:
                s = int(np.ceil(640 / max(w, h))); tw, th = w * s, h * s
            tw, th = tw // 8 * 8, th // 8 * 8
            real = H.run_sr(eng.sr['realesrgan'], clean, tiling, 'cuda')
            seed = seed_of(row['dirs'][0] + f'{w}x{h}') if kind else seed_of(key)
            attempts = [('sdxl_strong', 0.5 * anch + 0.5 * real, 0.60, 0.65, 1.4),
                        ('sdxl_light', anch, 0.42, 0.85, 1.0)]
            if cutout:
                attempts = attempts[1:]
            for name, base_a, st, cs, lock in attempts:
                d = eng.diffuse(base_a, tw, th, prompt_core, tiling, st, cs, seed)
                d = H.colour_lock(d, src, tiling, sigma_src=lock)
                ok, m = gate(d, src, anch, lanczos4, tiling)
                info[name] = m
                if ok:
                    out, info['method'] = H.resize(d, size4, Image.LANCZOS), name
                    break
    out = np.clip(out, 0, 1)
    a4 = None
    if cutout:
        a4, info['alpha'] = alpha_up(eng, alpha, kind, size4)
    info['secs'] = round(time.time() - t0, 2)
    return out, a4, cutout, info


def write(out_dir, key, out, a4, cutout, size4):
    rgb8 = np.clip(out * 255 + .5, 0, 255).astype(np.uint8)
    if not cutout:
        p = out_dir / f'{key}.jpg'
        Image.fromarray(rgb8).save(p, format='JPEG', quality=92, subsampling=0, optimize=True)
        return p
    a8 = (np.clip(a4, 0, 1) * 255 + .5).astype(np.uint8)
    p = out_dir / f'{key}.png'
    Image.fromarray(np.dstack([rgb8, a8]), 'RGBA').save(p, format='PNG', optimize=True)
    return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--work', type=Path, required=True)       # venv/models/hf live here
    ap.add_argument('--catalog', type=Path, required=True)    # hd_catalog output dir
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--only', default='')                     # comma list of dir prefixes
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--no-clip', action='store_true')
    ap.add_argument('--class', dest='cls', default='world', choices=('world', 'object'))
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    rows = [r for r in json.loads((a.catalog / 'catalog.json').read_text()) if r['class'] == a.cls]
    order = lambda r: (0 if r['dirs'][0].startswith('/levels') else 1, r['dirs'][0], r['key'])
    rows.sort(key=order)
    if a.only:
        pre = ['/' + p.lstrip('/') for p in a.only.split(',')]
        rows = [r for r in rows if any(d.startswith(p) for p in pre for d in r['dirs'])]
    if a.limit:
        rows = rows[:a.limit]
    done = {}
    log = a.out / 'results.jsonl'
    if log.exists():
        for line in log.read_text().splitlines():
            try:
                j = json.loads(line); done[j['key']] = j
            except Exception:
                pass
    todo = [r for r in rows if r['key'] not in done or not ((a.out / f"{r['key']}.jpg").exists() or (a.out / f"{r['key']}.png").exists())]
    print(f'{len(rows)} textures, {len(todo)} to do', flush=True)
    eng = Engine(a.work, use_clip=not a.no_clip)
    t_start = time.time()
    with log.open('a') as lf:
        for i, r in enumerate(todo):
            try:
                out, a4, cutout, info = process(eng, r, a.catalog / 'originals')
                p = write(a.out, r['key'], out, a4, cutout, (r['width'] * 4, r['height'] * 4))
                info['bytes'] = p.stat().st_size
            except Exception as e:  # keep going; failures keep the original texture at runtime
                info = dict(key=r['key'], method='error', error=repr(e)[:200])
            lf.write(json.dumps(info) + '\n'); lf.flush()
            if i % 20 == 0:
                el = time.time() - t_start
                print(f'{i + 1}/{len(todo)} {info.get("method")} {el / 60:.1f} min, eta {el / (i + 1) * (len(todo) - i - 1) / 60:.0f} min', flush=True)


if __name__ == '__main__':
    main()
