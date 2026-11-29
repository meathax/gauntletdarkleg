"""World-texture HD upscale bake-off (terrain, buildings, objects; no characters/effects/UI).

Methods per texture:
  nearest     original pixels (display reference)
  lanczos     plain resample
  realesrgan  RealESRGAN x4plus (general GAN)
  texdat      4xTextureDAT2_otf (texture-trained DAT2)
  anchored    pre-clean + TextureDAT2 + low-frequency colour lock to the original
  diffusion   anchored result refined by SDXL + ControlNet-Tile at low denoise,
              circular padding for tiling surfaces, then colour lock again (8x)

Usage: venv python hd_world_samples.py --work build/hdtex_samples_20261125 --stage upscale|diffuse|pbr|sheets
Research output only: nothing here is a shipping pack or a runtime change.
"""
import argparse, json, os, sys, time
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
ORIG = ROOT / 'build/texture_comparison_20261121/originals'

# key, file, label, tiling, prompt
SAMPLES = [
    ('bark_wall',    '09_0006.png', 'Bark/log wall with moss', True, 'giant tree bark wall with moss growing at the base'),
    ('moss_ground',  '09_0013.png', 'Mossy forest ground',   True,  'mossy forest floor with grass and leaves'),
    ('carved_stone', '09_0031.png', 'Carved stone panel',    True,  'carved mossy stone relief panel, ancient ruins'),
    ('log_side',     '09_0042.png', 'Log side (wood + bark)', True, 'side of a cut log, smooth pale wood with strips of dark rough bark'),
    ('tree_rings',   '09_0043.png', 'Tree stump (end grain)', False, 'cut tree trunk end grain with growth rings and bark'),
    ('crate',        '09_0020.png', 'Wooden crate',          True,  'old wooden crate planks with iron nails'),
    ('chest',        '16_0263.png', 'Treasure chest',        False, 'fantasy treasure chest, dark wood planks with gold metal trim'),
    ('stone_block',  '16_0200.png', 'Stone block',           True,  'rough grey stone block surface'),
]
STYLE = ', hand-painted fantasy game texture, highly detailed, crisp, flat even lighting, top-down orthographic texture'
NEG = 'blurry, low quality, text, watermark, logo, perspective, people, frame, border, jpeg artifacts, noise, oversaturated'


def load_rgb(f):
    im = Image.open(ORIG / f).convert('RGB')
    return np.asarray(im).astype(np.float32) / 255.0


def gblur(a, sigma):
    if sigma <= 0:
        return a
    import cv2
    o = cv2.GaussianBlur(np.ascontiguousarray(a, np.float32), (0, 0), sigma, borderType=cv2.BORDER_REFLECT)
    return o.reshape(a.shape)


def wrap_blur(a, sigma, tiling):
    p = int(sigma * 3) + 2
    mode = 'wrap' if tiling else 'reflect'
    pa = np.pad(a, ((p, p), (p, p), (0, 0)), mode=mode)
    return gblur(pa, sigma)[p:-p, p:-p]


def resize(a, size, method=Image.LANCZOS):
    im = Image.fromarray(np.clip(a * 255 + 0.5, 0, 255).astype(np.uint8))
    return np.asarray(im.resize(size, method), np.float32) / 255.0


def colour_lock(out, src, tiling, sigma_src=1.2):
    """Keep the output's high frequencies, take low frequencies (colour/tone) from the original."""
    h, w = out.shape[:2]
    scale = w / src.shape[1]
    src_low = resize(wrap_blur(src, sigma_src, tiling), (w, h), Image.BICUBIC)
    out_low = wrap_blur(out, sigma_src * scale, tiling)
    return np.clip(out - out_low + src_low, 0, 1)


def preclean(src, tiling):
    """Soften YIQ422 chroma blocks and quantisation steps before the model sees them."""
    # chroma: blur chroma only (YIQ-ish via YCbCr)
    im = Image.fromarray(np.clip(src * 255 + .5, 0, 255).astype(np.uint8)).convert('YCbCr')
    y, cb, cr = [np.asarray(c, np.float32) / 255 for c in im.split()]
    p = 3
    def b(c, s):
        pc = np.pad(c, p, mode='wrap' if tiling else 'reflect')
        return gblur(pc[..., None], s)[p:-p, p:-p, 0]
    cb, cr = b(cb, 0.9), b(cr, 0.9)
    y = 0.75 * y + 0.25 * b(y, 0.5)
    merged = Image.merge('YCbCr', [Image.fromarray(np.clip(c * 255 + .5, 0, 255).astype(np.uint8)) for c in (y, cb, cr)]).convert('RGB')
    return np.asarray(merged, np.float32) / 255


def run_sr(model, a, tiling, device):
    import torch
    pad = 16
    pa = np.pad(a, ((pad, pad), (pad, pad), (0, 0)), mode='wrap' if tiling else 'reflect')
    t = torch.from_numpy(pa).permute(2, 0, 1)[None].to(device)
    with torch.no_grad():
        o = model(t).clamp(0, 1)[0].permute(1, 2, 0).float().cpu().numpy()
    s = model.scale
    return o[pad * s:-pad * s, pad * s:-pad * s]


def stage_upscale(w):
    import torch, spandrel
    dev = 'cuda'
    models = {
        'realesrgan': spandrel.ModelLoader().load_from_file(str(w / 'models/RealESRGAN_x4plus.pth')).eval().to(dev),
        'texdat': spandrel.ModelLoader().load_from_file(str(w / 'models/4xTextureDAT2_otf.safetensors')).eval().to(dev),
    }
    out = w / 'out'; out.mkdir(exist_ok=True)
    rec = {}
    for key, f, label, tiling, _ in SAMPLES:
        src = load_rgb(f); h, wd = src.shape[:2]
        res = {'nearest': resize(src, (wd * 4, h * 4), Image.NEAREST), 'lanczos': resize(src, (wd * 4, h * 4))}
        for name, m in models.items():
            t0 = time.time(); res[name] = run_sr(m, src, tiling, dev); rec[f'{key}/{name}'] = round(time.time() - t0, 3)
        clean = preclean(src, tiling)
        res['anchored'] = colour_lock(run_sr(models['texdat'], clean, tiling, dev), src, tiling)
        for name, a in res.items():
            Image.fromarray(np.clip(a * 255 + .5, 0, 255).astype(np.uint8)).save(out / f'{key}__{name}.png')
        print(key, 'done', flush=True)
    json.dump(rec, open(w / 'out/upscale_timings.json', 'w'), indent=1)


def circular_conv(module):
    import torch.nn as nn
    for m in module.modules():
        if isinstance(m, nn.Conv2d):
            m.padding_mode = 'circular'


def stage_diffuse(w):
    import torch
    from diffusers import StableDiffusionXLControlNetImg2ImgPipeline, ControlNetModel, AutoencoderKL
    dt = torch.float16
    cn = ControlNetModel.from_pretrained('xinsir/controlnet-tile-sdxl-1.0', torch_dtype=dt)
    vae = AutoencoderKL.from_pretrained('madebyollin/sdxl-vae-fp16-fix', torch_dtype=dt)
    pipe = StableDiffusionXLControlNetImg2ImgPipeline.from_pretrained(
        sorted((Path(os.environ['HF_HOME']) / 'hub/models--stabilityai--stable-diffusion-xl-base-1.0/snapshots').iterdir())[-1],
        controlnet=cn, vae=vae, torch_dtype=dt, variant='fp16').to('cuda')
    pipe.set_progress_bar_config(disable=True)
    out = w / 'out'
    for key, f, label, tiling, prompt in SAMPLES:
        src = load_rgb(f); h, wd = src.shape[:2]
        rd = lambda n: np.asarray(Image.open(out / f'{key}__{n}.png').convert('RGB'), np.float32) / 255
        anch, resr = rd('anchored'), rd('realesrgan')
        # target ~8x, long side capped at 1024 (SDXL native)
        s = min(8, 1024 // max(h, wd))
        tw, th = wd * s, h * s
        for mod in (pipe.unet, pipe.vae, pipe.controlnet):
            for m in mod.modules():
                if isinstance(m, torch.nn.Conv2d):
                    m.padding_mode = 'circular' if tiling else 'zeros'
        # light: faithful detail pass; strong: re-render detail, smoother base avoids DAT mesh
        for name, base_a, st, cs, lock in (('diffusion', anch, 0.42, 0.85, 1.0),
                                          ('diffusion_strong', 0.5 * anch + 0.5 * resr, 0.62, 0.65, 1.4)):
            base = Image.fromarray(np.clip(resize(base_a, (tw, th)) * 255 + .5, 0, 255).astype(np.uint8))
            g = torch.Generator('cuda').manual_seed(1234)
            img = pipe(prompt=prompt + STYLE, negative_prompt=NEG, image=base, control_image=base,
                       strength=st, num_inference_steps=40, guidance_scale=6.5,
                       controlnet_conditioning_scale=cs, width=tw, height=th, generator=g).images[0]
            a = colour_lock(np.asarray(img, np.float32) / 255, src, tiling, sigma_src=lock)
            Image.fromarray(np.clip(a * 255 + .5, 0, 255).astype(np.uint8)).save(out / f'{key}__{name}.png')
        print(key, 'diffused', tw, th, flush=True)


# ---------------- PBR derivation + lit preview ----------------
def derive_pbr(a, tiling):
    lum = a @ np.array([.299, .587, .114], np.float32)
    h, w = lum.shape
    s = w / 256.0
    # multi-scale height: fine detail + mid forms, de-lit by subtracting very low frequency
    l3 = lum[..., None]
    height = (0.5 * (l3 - wrap_blur(l3, 2 * s, tiling)) + 0.35 * (wrap_blur(l3, 1 * s, tiling) - wrap_blur(l3, 8 * s, tiling))
              + 0.15 * (wrap_blur(l3, 4 * s, tiling) - wrap_blur(l3, 32 * s, tiling)))[..., 0]
    mode = 'wrap' if tiling else 'edge'
    hp = np.pad(height, 1, mode=mode)
    dx = (hp[1:-1, 2:] - hp[1:-1, :-2]) * 0.5
    dy = (hp[2:, 1:-1] - hp[:-2, 1:-1]) * 0.5
    k = 6.0 * w / 256.0
    n = np.stack([-dx * k, -dy * k, np.ones_like(dx)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    detail = np.abs(l3[..., 0] - wrap_blur(l3, 1.5 * s, tiling)[..., 0])
    rough = np.clip(0.88 - 0.35 * lum - 1.5 * detail, 0.35, 0.95)
    cav = np.clip(1 + 3 * (height - wrap_blur(height[..., None], 6 * s, tiling)[..., 0]), 0.55, 1.0)
    return n, rough, cav


def shade(albedo, n, rough, cav, light):
    L = np.array(light, np.float32); L /= np.linalg.norm(L)
    V = np.array([0, 0, 1], np.float32); H = (L + V) / np.linalg.norm(L + V)
    ndl = np.clip(n @ L, 0, 1)[..., None]
    ndh = np.clip(n @ H, 0, 1)
    shin = 2.0 / np.maximum(rough ** 4, 1e-3) - 2
    spec = (((shin + 8) / (8 * np.pi)) * ndh ** shin * 0.04)[..., None] * ndl
    amb = 0.22 * cav[..., None]
    col = albedo ** 2.2 * (ndl * 1.35 * cav[..., None] + amb) + spec * 1.3
    return np.clip(col, 0, 1) ** (1 / 2.2)


def stage_pbr(w):
    out = w / 'out'
    for key, f, label, tiling, _ in SAMPLES:
        for name in ('lanczos', 'diffusion_strong'):
            a = np.asarray(Image.open(out / f'{key}__{name}.png').convert('RGB'), np.float32) / 255
            a = resize(a, (1024, int(1024 * a.shape[0] / a.shape[1])))
            n, r, c = derive_pbr(a, tiling)
            Image.fromarray(((n * 0.5 + 0.5) * 255).astype(np.uint8)).save(out / f'{key}__{name}__normal.png')
            Image.fromarray((r * 255).astype(np.uint8)).save(out / f'{key}__{name}__rough.png')
            lit = shade(a, n, r, c, (-0.75, -0.45, 0.48))
            Image.fromarray((lit * 255 + .5).astype(np.uint8)).save(out / f'{key}__{name}__lit.png')
        print(key, 'pbr', flush=True)


# ---------------- comparison sheets ----------------
def font(sz):
    for p in ('C:/Windows/Fonts/segoeuib.ttf', 'C:/Windows/Fonts/arial.ttf'):
        if os.path.exists(p):
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()


def stage_sheets(w):
    out = w / 'out'; sh = w / 'sheets'; sh.mkdir(exist_ok=True)
    cols = [('nearest', 'ORIGINAL (arcade)'), ('lanczos', 'Lanczos'), ('realesrgan', 'RealESRGAN x4'),
            ('texdat', 'TextureDAT2 x4'), ('anchored', 'Anchored DAT2 x4'), ('diffusion', 'SDXL-Tile light x8'), ('diffusion_strong', 'SDXL-Tile strong x8')]
    D = 512; F = font(22); Fs = font(17)
    for key, f, label, tiling, _ in SAMPLES:
        src = Image.open(ORIG / f)
        ar = src.height / src.width
        dh = int(D * ar)
        W = len(cols) * (D + 8) + 8
        H = 56 + (dh + 34) * 2 + 8
        img = Image.new('RGB', (W, H), (24, 24, 28)); d = ImageDraw.Draw(img)
        d.text((10, 12), f'{label}  -  {f} ({src.width}x{src.height})   top: full texture   bottom: 4x zoom of top-left quarter', font=F, fill=(240, 240, 240))
        for i, (m, t) in enumerate(cols):
            im = Image.open(out / f'{key}__{m}.png').convert('RGB')
            full = im.resize((D, dh), Image.LANCZOS if m != 'nearest' else Image.NEAREST)
            cw, ch = im.width // 4, im.height // 4
            crop = im.crop((0, 0, cw, ch)).resize((D, dh), Image.NEAREST if m == 'nearest' else Image.LANCZOS)
            x = 8 + i * (D + 8)
            d.text((x, 34 + dh + 2), f'{t}  {im.width}x{im.height}', font=Fs, fill=(255, 220, 90) if m.startswith('diffusion') else (200, 200, 200))
            img.paste(full, (x, 34)); img.paste(crop, (x, 34 + dh + 30))
        img.save(sh / f'{key}_methods.png')
        # PBR lit + tiling sheet: original(lanczos) vs best
        T = 640
        img2 = Image.new('RGB', (T * 3 + 32, int(T * ar) * 2 + 120), (24, 24, 28)); d2 = ImageDraw.Draw(img2)
        d2.text((10, 10), f'{label}: offline lit preview with derived normal/roughness/cavity (grazing light)', font=F, fill=(240, 240, 240))
        th = int(T * ar)
        for r, (m, t) in enumerate((('lanczos', 'ORIGINAL upsampled'), ('diffusion_strong', 'NEW HD (SDXL-Tile strong)'))):
            y = 44 + r * (th + 34)
            alb = Image.open(out / f'{key}__{m}.png').convert('RGB').resize((T, th), Image.LANCZOS)
            lit = Image.open(out / f'{key}__{m}__lit.png').resize((T, th), Image.LANCZOS)
            nrm = Image.open(out / f'{key}__{m}__normal.png').resize((T, th), Image.LANCZOS)
            for c, (im, cap) in enumerate(((alb, 'albedo'), (lit, 'lit (PBR preview)'), (nrm, 'derived normal'))):
                img2.paste(im, (8 + c * (T + 8), y))
                d2.text((12 + c * (T + 8), y + th + 4), f'{t} - {cap}', font=Fs, fill=(255, 220, 90) if r else (200, 200, 200))
        img2.save(sh / f'{key}_pbr.png')
        if tiling:
            im = Image.open(out / f'{key}__diffusion_strong.png').convert('RGB')
            t2 = Image.new('RGB', (im.width * 2, im.height * 2))
            for yy in range(2):
                for xx in range(2):
                    t2.paste(im, (xx * im.width, yy * im.height))
            t2.resize((1024, int(1024 * t2.height / t2.width)), Image.LANCZOS).save(sh / f'{key}_tiled2x2.png')
        print(key, 'sheets', flush=True)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(); ap.add_argument('--work', type=Path, required=True); ap.add_argument('--stage', required=True)
    a = ap.parse_args()
    {'upscale': stage_upscale, 'diffuse': stage_diffuse, 'pbr': stage_pbr, 'sheets': stage_sheets}[a.stage](a.work.resolve())
