"""Bake-off of 4x upscale methods for GDL spawner / world-object textures (2026-12-04, docs/HD_WORLD_TEXTURES.md).
venv python -I tools/textures/hd_grain_bake.py KEYS.json OUTDIR [--methods a,b,...]
Methods: dat2 ultrasharp pbrify esrgan (model + colour lock), dat2_grain / pbr_grain / esr_grain / us_grain / mix40
(model, colour lock sigma 0.8, + 0.5x re-injected source grain), sdxl03 (SDXL tile 0.30), fx_smooth/fx_dat20/fx_dat40.
Writes OUTDIR/<method>/<key>.png (RGBA, exactly 4x) and OUTDIR/metrics.jsonl.
"""
import sys, json, time, os
from pathlib import Path
import numpy as np
from PIL import Image
R = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(R / 'tools/textures')]
os.environ.setdefault('HF_HOME', str(R / 'build/hdtex_samples_20261125/hf'))
import hd_world_samples as H
import hd_world_batch as B
from gpu_lock import gpu_lock

WORK = R / 'build/hdtex_samples_20261125'
ORIG = R / 'build/hdtex_full/originals'


def is_fx(rgba):
    a = rgba[..., 3]
    semi = float(((a > 0.06) & (a < 0.94)).mean())
    vis = float((a > 0.06).mean()) + 1e-6
    return semi / vis > 0.35


def lap(g):
    return np.abs(4 * g[1:-1, 1:-1] - g[:-2, 1:-1] - g[2:, 1:-1] - g[1:-1, :-2] - g[1:-1, 2:])


def metrics(out, a4, src, alpha):
    h, w = src.shape[:2]
    small = B.box_down(out, w, h)
    m = alpha[1:-1, 1:-1] > 0.5 if alpha is not None else np.ones((h - 2, w - 2), bool)
    if m.sum() < 8:
        m = np.ones_like(m)
    lo = lap(B.lum_of(src))[m].mean(); ld = lap(B.lum_of(small))[m].mean()
    mse = ((small - src) ** 2).mean(); psnr = 10 * np.log10(1 / max(mse, 1e-8))
    bic = H.resize(src, (w * 4, h * 4), Image.BICUBIC)
    g4 = B.lap_energy(out) / (B.lap_energy(bic) + 1e-6)
    return dict(psnr=round(float(psnr), 2), detail=round(float(ld / (lo + 1e-4)), 3), sharp=round(float(g4), 2),
                ncc=round(B.ncc(B.lum_of(small), B.lum_of(src)), 4))


class Eng:
    def __init__(self, sdxl):
        import torch, spandrel
        L = spandrel.ModelLoader()
        dev = 'cuda'
        self.sr = {n: L.load_from_file(str(WORK / 'models' / f)).eval().to(dev) for n, f in
                   [('texdat', '4xTextureDAT2_otf.safetensors'), ('ultrasharp', '4x-UltraSharpV2.safetensors'),
                    ('pbrify', '4x-PBRify_UpscalerV4.pth'), ('realesrgan', 'RealESRGAN_x4plus.pth')]}
        self.full = B.Engine(WORK, use_clip=True) if sdxl else None


def sr(eng, name, a, tiling):
    o = H.run_sr(eng.sr[name], a, tiling, 'cuda')
    s = eng.sr[name].scale
    if s != 4:
        o = H.resize(o, (a.shape[1] * 4, a.shape[0] * 4), Image.LANCZOS)
    return o


def sdxl(eng, src, base4, tiling, key, strength, cs):
    h, w = src.shape[:2]
    s = 8 if max(w, h) <= 128 else 4
    tw, th = w * s, h * s
    if max(tw, th) < 640:
        s = int(np.ceil(640 / max(w, h))); tw, th = w * s, h * s
    tw, th = tw // 8 * 8, th // 8 * 8
    prompt, _ = eng.full.tag(src)
    d = eng.full.diffuse(base4, tw, th, prompt, tiling, strength, cs, B.seed_of(key))
    d = H.colour_lock(d, src, tiling, sigma_src=1.0)
    return H.resize(d, (w * 4, h * 4), Image.LANCZOS)


def run(eng, key, method):
    rgba = np.asarray(Image.open(ORIG / f'{key}.png').convert('RGBA'), np.float32) / 255
    h, w = rgba.shape[:2]
    alpha = rgba[..., 3]
    cutout = bool((alpha < 0.99).any())
    src = B.extend_rgb(rgba)
    tiling = (not cutout) and B.is_tiling(src)
    size4 = (w * 4, h * 4)
    fx = cutout and is_fx(rgba)
    lanc = H.resize(src, size4)
    clean = H.preclean(src, tiling)
    if method.startswith('fx_') or fx:
        mix = {'fx_smooth': 0.0, 'fx_dat20': 0.2, 'fx_dat40': 0.4}.get(method, 0.2)
        out = lanc if mix == 0 else H.colour_lock(mix * sr(eng, 'texdat', clean, False) + (1 - mix) * lanc, src, False)
    elif method == 'sdxl03':
        base = H.colour_lock(sr(eng, 'texdat', clean, tiling), src, tiling)
        out = sdxl(eng, src, base, tiling, key, 0.30, 0.9)
    elif method == 'dat2_grain':
        d = H.colour_lock(sr(eng, 'texdat', clean, tiling), src, tiling, sigma_src=0.8)
        hf = src - H.wrap_blur(src, 0.7, tiling)
        out = d + 0.5 * H.wrap_blur(H.resize(hf * 0.5 + 0.5, size4, Image.BICUBIC) * 2 - 1, 0.8, tiling)
    elif method in ('mix40', 'pbr_grain', 'esr_grain', 'us_grain'):
        if method == 'mix40':
            base = 0.4 * sr(eng, 'texdat', clean, tiling) + 0.6 * lanc
        else:
            base = sr(eng, {'pbr_grain': 'pbrify', 'esr_grain': 'realesrgan', 'us_grain': 'ultrasharp'}[method], clean, tiling)
        d = H.colour_lock(base, src, tiling, sigma_src=0.8)
        hf = src - H.wrap_blur(src, 0.7, tiling)
        out = d + 0.5 * H.wrap_blur(H.resize(hf * 0.5 + 0.5, size4, Image.BICUBIC) * 2 - 1, 0.8, tiling)
    else:
        name = {'dat2': 'texdat', 'ultrasharp': 'ultrasharp', 'pbrify': 'pbrify', 'esrgan': 'realesrgan'}[method]
        out = H.colour_lock(sr(eng, name, clean, tiling), src, tiling)
    out = np.clip(out, 0, 1)
    a4 = None
    if cutout:
        if fx:
            a4 = H.resize(np.repeat(alpha[..., None], 3, 2), size4, Image.BICUBIC)[..., 0]
        else:
            a4, _ = B.alpha_up(eng, alpha, 'solid', size4)
    return out, a4, src, (alpha if cutout else None), dict(fx=fx, tiling=tiling, cutout=cutout)


def save(p, out, a4):
    rgb8 = np.clip(out * 255 + .5, 0, 255).astype(np.uint8)
    a8 = np.full(rgb8.shape[:2], 255, np.uint8) if a4 is None else (np.clip(a4, 0, 1) * 255 + .5).astype(np.uint8)
    p.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(np.dstack([rgb8, a8]), 'RGBA').save(p)


def main():
    keys = json.load(open(sys.argv[1])); out = Path(sys.argv[2])
    methods = sys.argv[sys.argv.index('--methods') + 1].split(',') if '--methods' in sys.argv else \
        ['dat2', 'ultrasharp', 'pbrify', 'esrgan', 'dat2_grain', 'sdxl03']
    with gpu_lock():
        eng = Eng('sdxl03' in methods)
        with open(out / 'metrics.jsonl', 'a') as lf:
            for k in keys:
                rgba = np.asarray(Image.open(ORIG / f'{k}.png').convert('RGBA'), np.float32) / 255
                ms = ['fx_smooth', 'fx_dat20', 'fx_dat40'] if (rgba[..., 3] < 0.99).any() and is_fx(rgba) else methods
                for m in ms:
                    t0 = time.time()
                    o, a4, src, al, info = run(eng, k, m)
                    save(out / m / f'{k}.png', o, a4)
                    info.update(metrics(o, a4, src, al)); info.update(key=k, method=m, secs=round(time.time() - t0, 1))
                    lf.write(json.dumps(info) + '\n'); lf.flush()
                print(k, flush=True)


if __name__ == '__main__':
    main()
