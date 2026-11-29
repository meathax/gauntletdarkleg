"""Bottom-HUD panel backgrounds re-rendered with SDXL (user 2026-11-28: enhance the purple etc. areas behind the HUD).

The master-sheet pieces (hd_hud_frames.PIECES: the four in-game player panels with coloured smoke, the purple centre
panel, the four select / empty-slot tabs with stained planks) keep their background as a smoothed upscale. This
re-renders only the background: RealVisXL img2img with ControlNet-Union Tile (layout and colours locked), then the
silver frame (master coverage) and, on the centre panel, the painted skull jaw are put back pixel-exact. Output: the
finished 8x piece in build/hdhud/panel_bg/<key>.png (hd_hud_pack.py takes it after the piece is cut).
  python -I tools/textures/hd_hud_panel_bg.py --seeds 1,2          # candidates in build/hdhud/panel_bg/cand
  python -I tools/textures/hd_hud_panel_bg.py --pick 1             # finished pieces from that seed
"""
import argparse, os, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_frames as F, hd_hud_metal as M, hd_hud_skull_jaw as J

OUT = ROOT / 'build/hdhud/panel_bg'
SMOKE = ('swirling {c} magical fire and smoke wisps rising in deep darkness, glowing embers, dark fantasy, rich detailed '
         'painted texture, sharp')
PLANKS = ('ancient weathered dark wooden planks stained deep {c}, cracks and wood grain, dramatic vignette lighting, dark '
          'fantasy texture, sharp, highly detailed')
BG = {
    '25f21b25f70810c9': SMOKE.format(c='blood red'), '67c7fbca011e4310': SMOKE.format(c='golden yellow'),
    '8131802f3627339b': SMOKE.format(c='deep blue'), 'b2d924f9ebc36fbb': SMOKE.format(c='emerald green'),
    '5fd01590a5effa36': 'swirling violet arcane lightning tendrils and purple smoke in darkness, magical energy, dark '
                        'fantasy, rich detailed painted texture, sharp',
    'bfcff1ccf4a07447': PLANKS.format(c='ochre yellow'), '66edf2033042f4a1': PLANKS.format(c='royal blue'),
    '41601bacc2738092': PLANKS.format(c='crimson red'), '2039448215a5405d': PLANKS.format(c='forest green'),
}
NEG = 'text, letters, frame, border, metal, skull, face, blurry, lowres, jpeg artifacts, noise, cartoon, flat'


def keep_mask(key, h, w):
    """0..1: what stays from the current piece (master metal coverage, plus the skull jaw on the centre panel)."""
    kind, X, R, used = F.PIECES[key]
    m, _, _, margin = M.shade('select' if kind in ('selpanel', 'band') else '')
    S = M.S
    cm = np.zeros((h, w), np.float32)
    ch, cw = min(h, m.shape[0] - margin - R * S), min(w, m.shape[1] - margin - X * S)
    cm[:ch, :cw] = m[margin + R * S:margin + R * S + ch, margin + X * S:margin + X * S + cw]
    cm[:, used * S:] = 1
    cm = np.clip(M.gauss(np.clip(cm * 1.6, 0, 1), 1.5), 0, 1)                   # a little past the metal's soft rim
    jaw = J.OUT / f'{key}.png'
    if jaw.exists():
        ja = np.asarray(Image.open(jaw).convert('RGBA'), np.float32)[..., 3] / 255.0
        if ja.shape == cm.shape:
            cm = np.maximum(cm, np.clip(M.gauss(ja, 3.0) * 1.5, 0, 1))
    return cm


def current(key):
    """The piece as the pack has it now; the original stays in build/hdhud/panel_bg/prev (re-runs start from it)."""
    prev = OUT / 'prev' / f'{key}.png'
    if not prev.exists():
        prev.parent.mkdir(parents=True, exist_ok=True)
        Image.open(ROOT / 'hd_hud' / f'{key}.png').save(prev)
    return np.asarray(Image.open(prev).convert('RGBA'))


def generate(seeds, strength, only=None, tile=0.3):
    import torch
    from hd_select_sdxl import pipe_load
    pipe = pipe_load()
    (OUT / 'cand').mkdir(parents=True, exist_ok=True)
    for key, prompt in BG.items():
        if only and key not in only:
            continue
        cur = current(key)
        a = cur[..., 3:] / 255.0
        rgb = Image.fromarray((cur[..., :3] * a).astype(np.uint8))
        W, H = rgb.size
        for seed in seeds:
            r = pipe(prompt=prompt, negative_prompt=NEG, image=rgb, control_image=[rgb, rgb], control_mode=[6, 6],
                     controlnet_conditioning_scale=[tile, 0.0], strength=strength, num_inference_steps=40, guidance_scale=5.5,
                     width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            r.save(OUT / 'cand' / f'{key}_s{seed}.png'); print('bg', key, seed, flush=True)


PICKS = {'25f21b25f70810c9': 3, 'b2d924f9ebc36fbb': 3, '5fd01590a5effa36': 3, '41601bacc2738092': 7,
         '2039448215a5405d': 7}             # per-texture seed where it differs from --pick (review 2026-11-28; --pick 2)


def pick(seed):
    for key in BG:
        seed_k = PICKS.get(key, seed)
        cur = current(key).astype(np.float32)
        new = np.asarray(Image.open(OUT / 'cand' / f'{key}_s{seed_k}.png').convert('RGB'), np.float32)
        h, w = cur.shape[:2]
        keep = keep_mask(key, h, w)[..., None]
        rgb = cur[..., :3] * keep + new * (1 - keep)
        out = np.dstack([rgb, cur[..., 3]]).clip(0, 255).round().astype(np.uint8)
        Image.fromarray(out, 'RGBA').save(OUT / f'{key}.png', optimize=True)


def apply(key, out8):
    """Pack hook: the finished piece replaces the cut one (same size)."""
    p = OUT / f'{key}.png'
    if key in BG and p.exists():
        im = np.asarray(Image.open(p).convert('RGBA'))
        if im.shape == out8.shape:
            return im
    return out8


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--strength', type=float, default=0.45)
    ap.add_argument('--pick', type=int)
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--tile', type=float, default=0.3)
    a = ap.parse_args()
    if a.seeds:
        generate(a.seeds, a.strength, a.only, a.tile)
    if a.pick is not None:
        pick(a.pick)
