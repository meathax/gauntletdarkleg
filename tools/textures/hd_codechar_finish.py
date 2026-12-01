"""Approve a painted code-character candidate: 4x UltraSharpV2 (as the HUD pack), down to 896 x 2560, record it in the
manifest as p1_approved (2026-12-02). Then hd_codechar_variants.py makes the four player frames and
hd_select_codechars.py pack puts them in the game.
  build/hdtex_samples_20261125/venv/Scripts/python.exe -I tools/textures/hd_codechar_finish.py get=q_s2 gep=q_s1 ...
Candidate: build/selart_new/raw/<id>_<pick>.png. Output: build/selart_new/approved/<id>_p1.png.
"""
import json, sys
from pathlib import Path
import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
import hd_hud_pack as P                       # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
SEL = ROOT / 'build/selart_new'
MODELS = ROOT / 'build/hdtex_samples_20261125/models'
OUT_W, OUT_H = 896, 2560


def upscale(up, rgb, band=320, ov=24):
    """4x in horizontal bands (DAT2 at full panel size does not fit beside other GPU users)."""
    h = rgb.shape[0]; out = np.zeros((h * 4, rgb.shape[1] * 4, 3), np.float32); wsum = np.zeros((h * 4, 1, 1), np.float32)
    y = 0
    while y < h:
        y0, y1 = max(0, y - ov), min(h, y + band + ov)
        r = up(np.ascontiguousarray(rgb[y0:y1]))
        w = np.ones((r.shape[0], 1, 1), np.float32)
        ramp = np.linspace(0, 1, ov * 4, dtype=np.float32)[:, None, None]
        if y0 > 0: w[:ov * 4] = ramp
        if y1 < h: w[-ov * 4:] = ramp[::-1]
        out[y0 * 4:y1 * 4] += r * w; wsum[y0 * 4:y1 * 4] += w
        y += band
    return out / wsum


class CpuUpscaler:
    """The same UltraSharpV2 model on the CPU (--cpu: the user's GPU stays free, 2026-12-02)."""
    def __init__(self, models):
        import torch
        from spandrel import ModelLoader
        self.torch = torch
        d = ModelLoader().load_from_file(str(Path(models) / P.MODEL)).eval()
        self.m = (d.model if hasattr(d, 'model') else d).float()

    def __call__(self, rgb_u8, pad=8):
        t = self.torch
        with t.inference_mode():
            x = t.from_numpy(rgb_u8).permute(2, 0, 1)[None].float().div(255)
            x = t.nn.functional.pad(x, (pad, pad, pad, pad), mode='replicate')
            y = self.m(x).clamp(0, 1)[0, :, pad * 4:-pad * 4, pad * 4:-pad * 4]
            return y.permute(1, 2, 0).numpy() * 255.0


def main():
    cpu = '--cpu' in sys.argv
    picks = dict(a.split('=', 1) for a in sys.argv[1:] if a != '--cpu')
    if not picks:
        raise SystemExit(__doc__)
    up = CpuUpscaler(MODELS) if cpu else P.Upscaler(MODELS)
    (SEL / 'approved').mkdir(exist_ok=True)
    mf = SEL / 'code_characters_manifest.json'
    man = json.loads(mf.read_text(encoding='utf-8'))
    for d, pick in picks.items():
        src = np.asarray(Image.open(SEL / 'raw' / f'{d}_{pick}.png').convert('RGB'))
        big = upscale(up, src).clip(0, 255).astype(np.uint8)
        dst = SEL / 'approved' / f'{d}_p1.png'
        Image.fromarray(big).resize((OUT_W, OUT_H), Image.LANCZOS).save(dst, optimize=True)
        for e in man:
            if e['id'] == d:
                e.update(status='p1_approved', p1_output_path=str(dst), notes=f'APPROVED: raw/{d}_{pick}.png, 4x UltraSharpV2')
        print('approved', d, pick, flush=True)
    tmp = mf.with_suffix('.tmp'); tmp.write_text(json.dumps(man, indent=2, ensure_ascii=False), encoding='utf-8'); tmp.replace(mf)


if __name__ == '__main__':
    main()
