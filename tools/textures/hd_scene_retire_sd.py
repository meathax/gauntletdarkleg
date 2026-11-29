"""SDXL helpers for hd_scene_retire.py: RealVisXL V5.0 + xinsir ControlNet-Union promax (Tile mode 6, Canny mode 3)
img2img, colour lock to the arcade original, structure gate and fallbacks (as hd_world_batch.py / hd_select_sdxl.py).
"""
import numpy as np
from PIL import Image

NEG = ('blurry, soft, lowres, jpeg artifacts, noise, text, letters, watermark, signature, logo, frame, border, '
       'cartoon, anime, oversaturated, deformed, nsfw, nude')


def pipe_load():
    import hd_select_sdxl as S
    p = S.pipe_load()
    p.set_progress_bar_config(disable=True)
    try:
        p.vae.enable_tiling()
    except Exception:
        pass
    return p


def canny(im, lo=40, hi=110, sigma=1.2):
    import cv2
    g = cv2.GaussianBlur(np.asarray(im.convert('L')), (0, 0), sigma)
    return Image.fromarray(np.dstack([cv2.Canny(g, lo, hi)] * 3))


def gblur(a, s):
    import cv2
    return cv2.GaussianBlur(a, (0, 0), s, borderType=cv2.BORDER_REFLECT)


def colour_lock(out, ref, sigma):
    """Low band from ref (same size, float 0..255), high band from out."""
    return np.clip(out - gblur(out, sigma) + gblur(ref, sigma), 0, 255)


def ncc(a, b):
    a = a - a.mean(); b = b - b.mean()
    return float((a * b).sum() / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-6))


def lum(a):
    return a[..., :3] @ np.array([.299, .587, .114], np.float32)


def gate(out4, src1, min_ncc=0.9, max_drift=14.0):
    """Round-trip structure (normalised correlation of the box-reduced result with the source, luminance and
    lightly blurred) and mean colour drift.  Returns (ok, metrics)."""
    h, w = src1.shape[:2]
    small = np.asarray(Image.fromarray(out4.clip(0, 255).astype(np.uint8)).resize((w, h), Image.BOX), np.float32)
    c = ncc(gblur(lum(small), 0.7), gblur(lum(src1), 0.7))
    drift = float(np.abs(gblur(small, 2.0) - gblur(src1, 2.0)).mean())
    return (c >= min_ncc and drift <= max_drift), dict(ncc=round(c, 4), drift=round(drift, 2))


def img2img(pipe, rgb, prompt, strength, tile=0.45, cny=0.5, steps=36, cfg=5.0, seed=1, neg=NEG, size=None):
    """rgb: float/uint8 HxWx3 (already at working size, multiple of 8).  Returns float array of the same size."""
    import torch
    im = Image.fromarray(np.asarray(rgb).clip(0, 255).astype(np.uint8))
    if size:
        im = im.resize(size, Image.LANCZOS)
    W, H = im.size
    r = pipe(prompt=prompt, negative_prompt=neg, image=im, control_image=[canny(im), im], control_mode=[3, 6],
             controlnet_conditioning_scale=[cny, tile], strength=strength, num_inference_steps=steps,
             guidance_scale=cfg, width=W // 8 * 8, height=H // 8 * 8, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
    if r.size != (W, H):          # the pipeline works in multiples of 8
        r = r.resize((W, H), Image.LANCZOS)
    return np.asarray(r, np.float32)


def upscale_model(a, model='4x-UltraSharpV2.safetensors'):
    """4x model upscale (spandrel) of float RGB 0..255, tiled.  Used as the SDXL base and as a fallback."""
    import torch
    from pathlib import Path
    from spandrel import ModelLoader
    root = Path(__file__).resolve().parents[2] / 'build/hdtex_samples_20261125/models'
    global _sr
    try:
        _sr
    except NameError:
        _sr = {}
    if model not in _sr:
        _sr[model] = ModelLoader().load_from_file(str(root / model)).model.eval().float().cuda()
    m = _sr[model]
    x = torch.from_numpy(np.ascontiguousarray(a.transpose(2, 0, 1) / 255.0)).float().cuda()[None]   # fp16 gives NaN (DAT2)
    h, w = a.shape[:2]
    out = torch.zeros((1, 3, h * 4, w * 4), dtype=torch.float32, device='cuda')
    T, M = 192, 16
    with torch.no_grad():
        for y in range(0, h, T):
            for x0 in range(0, w, T):
                ya, yb = max(0, y - M), min(h, y + T + M); xa, xb = max(0, x0 - M), min(w, x0 + T + M)
                o = m(x[..., ya:yb, xa:xb]).float()
                oy, ox = (y - ya) * 4, (x0 - xa) * 4
                th, tw = min(T, h - y) * 4, min(T, w - x0) * 4
                out[..., y * 4:y * 4 + th, x0 * 4:x0 * 4 + tw] = o[..., oy:oy + th, ox:ox + tw]
    return (out[0].clamp(0, 1).cpu().numpy().transpose(1, 2, 0) * 255).astype(np.float32)
