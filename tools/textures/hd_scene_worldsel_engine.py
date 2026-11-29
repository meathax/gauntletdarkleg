"""GPU engine for the Select-a-Journey scene pack (tools/textures/hd_scene_worldsel.py, docs/HD_SCENE_WORLDSEL.md).

RealVisXL V5.0 + xinsir ControlNet-Union promax (Tile mode 6 + Canny mode 3) img2img over a TextureDAT2 / Real-ESRGAN
base, colour-locked to the original and gated like tools/textures/hd_world_batch.py (round-trip structure, colour drift,
invented detail, softness, seams), with the same fallbacks strong -> light -> DAT2 -> smooth.
Padding: 'none', 'both' (circular, tiling texture) or 'x' (circular horizontally only: a panorama that closes on itself).
"""
import os, time
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_world_samples as H
import hd_world_batch as B

WORK = ROOT / 'build/hdtex_samples_20261125'          # Real-ESRGAN / TextureDAT2 weights, CLIP cache
STYLE = (', dark gothic fantasy, intricate hand-crafted detail, rich materials, sharp focus, highly detailed, '
         'masterpiece, 8k texture')
NEG = ('blurry, soft, lowres, jpeg artifacts, noise, text, watermark, logo, signature, letters, frame, border, people, '
       'face, cartoon, anime, flat colours, oversaturated, neon, plastic, cgi render')


def canny(a):
    import cv2
    g = cv2.GaussianBlur(np.asarray(Image.fromarray(np.clip(a * 255 + .5, 0, 255).astype(np.uint8)).convert('L')), (0, 0), 1.0)
    e = cv2.Canny(g, 30, 90)
    return Image.fromarray(np.dstack([e] * 3))


class Engine:
    def __init__(self, clip=True):
        import torch, spandrel
        from huggingface_hub import snapshot_download
        from diffusers import StableDiffusionXLControlNetUnionImg2ImgPipeline, ControlNetUnionModel, AutoencoderKL
        self.torch = torch
        ld = spandrel.ModelLoader()
        self.sr = {'realesrgan': ld.load_from_file(str(WORK / 'models/RealESRGAN_x4plus.pth')).eval().to('cuda'),
                   'texdat': ld.load_from_file(str(WORK / 'models/4xTextureDAT2_otf.safetensors')).eval().to('cuda')}
        cn_dir = Path(snapshot_download('xinsir/controlnet-union-sdxl-1.0', revision='801a4a3fa3d4c936f4feea95b98607bc6726f80c'))
        d = ROOT / 'build/agent_worldsel/cn_union_promax'
        d.mkdir(parents=True, exist_ok=True)
        for s, t in (('config_promax.json', 'config.json'), ('diffusion_pytorch_model_promax.safetensors', 'diffusion_pytorch_model.safetensors')):
            if not (d / t).exists():
                os.link(cn_dir / s, d / t)
        dt = torch.float16
        cn = ControlNetUnionModel.from_pretrained(d, torch_dtype=dt)
        vae = AutoencoderKL.from_pretrained(snapshot_download('madebyollin/sdxl-vae-fp16-fix', revision='207b116dae70ace3637169f1ddd2434b91b3a8cd'), torch_dtype=dt)
        base = snapshot_download('SG161222/RealVisXL_V5.0', revision='ac93e0dda1f6d448cae19bbfab8c5e720a5e48bc')
        self.pipe = StableDiffusionXLControlNetUnionImg2ImgPipeline.from_pretrained(base, controlnet=cn, vae=vae, variant='fp16', torch_dtype=dt).to('cuda')
        self.pipe.set_progress_bar_config(disable=True)
        self.convs = [m for mod in (self.pipe.unet, self.pipe.vae, self.pipe.controlnet) for m in mod.modules()
                      if isinstance(m, torch.nn.Conv2d) and m.padding != (0, 0) and m.padding != 'valid']
        for m in self.convs:
            m._ws_pad = tuple(m.padding)
            m._ws_mode = 'none'
            m.register_forward_pre_hook(self._hook)
        self.clip = None
        if clip:
            from transformers import CLIPModel, CLIPProcessor
            cd = WORK / 'hf/hub'
            self.clip = CLIPModel.from_pretrained('openai/clip-vit-large-patch14', torch_dtype=dt, cache_dir=cd).to('cuda').eval()
            self.clipp = CLIPProcessor.from_pretrained('openai/clip-vit-large-patch14', cache_dir=cd)
            with torch.no_grad():
                t = self.clipp(text=[f'a game texture of {a}' for a, _ in B.LABELS], return_tensors='pt', padding=True).to('cuda')
                f = self.clip.text_projection(self.clip.text_model(**t).pooler_output)
                self.text_f = f / f.norm(dim=-1, keepdim=True)

    @staticmethod
    def _hook(m, args):
        if m._ws_mode == 'none':
            return None
        F = __import__('torch').nn.functional
        x = args[0]
        py, px = m._ws_pad
        x = F.pad(x, (px, px, 0, 0), mode='circular')
        x = F.pad(x, (0, 0, py, py), mode='circular' if m._ws_mode == 'both' else 'replicate')
        return (x,)

    def set_padding(self, mode):
        for m in self.convs:
            m._ws_mode = mode
            m.padding = (0, 0) if mode != 'none' else m._ws_pad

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
        return B.LABELS[i][1], B.LABELS[i][0]

    def diffuse(self, base_a, tw, th, prompt, pad, strength, cs, seed, steps=34):
        self.set_padding(pad)
        base = Image.fromarray(np.clip(H.resize(base_a, (tw, th)) * 255 + .5, 0, 255).astype(np.uint8))
        g = self.torch.Generator('cuda').manual_seed(seed)
        img = self.pipe(prompt=prompt + STYLE, negative_prompt=NEG, image=base, control_image=[canny(np.asarray(base, np.float32) / 255), base],
                        control_mode=[3, 6], controlnet_conditioning_scale=[0.45 * cs, cs], strength=strength,
                        num_inference_steps=steps, guidance_scale=5.5, width=tw, height=th, generator=g).images[0]
        self.set_padding('none')
        return np.asarray(img, np.float32) / 255


def wrap_blur(a, sigma, pad):
    if pad == 'x':
        p = int(sigma * 3) + 2
        pa = np.pad(a, ((0, 0), (p, p), (0, 0)), mode='wrap')
        pa = np.pad(pa, ((p, p), (0, 0), (0, 0)), mode='reflect')
        return H.gblur(pa, sigma)[p:-p, p:-p]
    return H.wrap_blur(a, sigma, pad == 'both')


def colour_lock(out, src, pad, sigma_src=1.2):
    h, w = out.shape[:2]
    scale = w / src.shape[1]
    src_low = H.resize(wrap_blur(src, sigma_src, pad), (w, h), Image.BICUBIC)
    return np.clip(out - wrap_blur(out, sigma_src * scale, pad) + src_low, 0, 1)


def seam_x(out):
    l = B.lum_of(out)
    return float(np.abs(l[:, 0] - l[:, -1]).mean() / (np.abs(l[:, 1:] - l[:, :-1]).mean() + 1e-4))


def gate(out, src, base4, lanczos4, pad, strict=True):
    h, w = src.shape[:2]
    small = B.box_down(out, w, h)
    n = B.ncc(B.lum_of(wrap_blur(small, 0.8, pad)), B.lum_of(wrap_blur(src, 0.8, pad)))
    cdiff = float(np.abs(small.reshape(-1, 3).mean(0) - src.reshape(-1, 3).mean(0)).max())
    out4 = H.resize(out, (w * 4, h * 4))
    e_ratio = B.lap_energy(out4) / (B.lap_energy(base4) + 1e-6)
    e_soft = B.lap_energy(out4) / (B.lap_energy(lanczos4) + 1e-6)
    seam = B.seam_ratio(out4) if pad == 'both' else seam_x(out4) if pad == 'x' else 0.0
    m = dict(ncc=round(n, 4), colour=round(cdiff, 4), energy=round(e_ratio, 3), soft=round(e_soft, 2), seam=round(seam, 3))
    ok = n >= (0.93 if strict else 0.9) and cdiff <= 0.045 and e_ratio <= 3.2 and e_soft >= 0.9 and (pad == 'none' or seam <= 3.5)
    return ok, m


def run_sr(eng, name, a, pad, chunk=192, ctx=24):
    """SR with wrap/reflect context; wide images go in column chunks (each with ctx px of real neighbours on both sides),
    since DAT2 over a 2176-px strip in one call needs > 20 GB and spilled into shared memory."""
    h, w = a.shape[:2]
    if w <= chunk + 2 * ctx and h <= 4 * chunk:
        if pad == 'x':
            p = 16
            pa = np.pad(np.pad(a, ((0, 0), (p, p), (0, 0)), mode='wrap'), ((p, p), (0, 0), (0, 0)), mode='reflect')
            o = H.run_sr(eng.sr[name], pa, False, 'cuda')
            s = eng.sr[name].scale
            return o[p * s:-p * s, p * s:-p * s]
        return H.run_sr(eng.sr[name], a, pad == 'both', 'cuda')
    s = eng.sr[name].scale
    mode = 'wrap' if pad in ('x', 'both') else 'reflect'
    pa = np.pad(a, ((0, 0), (ctx, ctx), (0, 0)), mode=mode)
    outs = []
    for x0 in range(0, w, chunk):
        x1 = min(w, x0 + chunk)
        piece = pa[:, x0:x1 + 2 * ctx]
        o = H.run_sr(eng.sr[name], piece, False, 'cuda')   # reflect top/bottom inside H.run_sr
        outs.append(o[:, ctx * s:ctx * s + (x1 - x0) * s])
    return np.concatenate(outs, 1)


def refine(eng, src, prompt, pad, seed, cutout=False, kind=None, strict=True):
    """src float RGB (alpha already extended). Returns (out4 float RGB, info)."""
    h, w = src.shape[:2]
    size4 = (w * 4, h * 4)
    lanczos4 = H.resize(src, size4)
    std, grad = B.flatness(src)
    info = dict(std=round(std, 2))
    if kind == 'fx' and not (std < 4.0 or grad < 0.9):
        dat = run_sr(eng, 'texdat', H.preclean(src, pad == 'both'), pad)
        info['method'] = 'fx'
        return colour_lock(0.4 * dat + 0.6 * lanczos4, src, pad), info
    if std < 4.0 or grad < 0.9:
        info['method'] = 'smooth'
        return lanczos4, info
    clean = H.preclean(src, pad == 'both')
    dat = run_sr(eng, 'texdat', clean, pad)
    anch = colour_lock(dat, src, pad)
    info['method'] = 'dat2'
    out = anch
    if max(w, h) <= 32 or min(w, h) < 32:
        return out, info
    if prompt is None:
        prompt, label = eng.tag(src)
        info['label'] = label
    info['prompt'] = prompt
    s = 8 if max(w, h) <= 160 else 4
    tw, th = w * s, h * s
    if max(tw, th) < 768:
        s = int(np.ceil(768 / max(w, h))); tw, th = w * s, h * s
    while tw * th > 2048 * 1024:
        s -= 1; tw, th = w * s, h * s
    tw, th = tw // 8 * 8, th // 8 * 8
    real = run_sr(eng, 'realesrgan', clean, pad)
    attempts = [('sdxl_strong', 0.5 * anch + 0.5 * real, 0.55, 0.7, 1.4), ('sdxl_light', anch, 0.38, 0.9, 1.0)]
    if cutout:
        attempts = attempts[1:]
    for name, base_a, st, cs, lock in attempts:
        d = eng.diffuse(base_a, tw, th, prompt, pad, st, cs, seed)
        d = colour_lock(d, src, pad, sigma_src=lock)
        ok, m = gate(d, src, anch, lanczos4, pad, strict)
        info[name] = m
        if ok:
            info['method'] = name
            return H.resize(d, size4, Image.LANCZOS), info
    return out, info
