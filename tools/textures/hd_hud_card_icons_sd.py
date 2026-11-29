"""Shop card icons re-rendered photoreal with SDXL (RealVisXL V5.0 + xinsir ControlNet-Union promax), user 2026-11-27:
the procedural arrow and the hiscore rune stone looked like cartoons on the cards.

Starts from hd_hud_cards' own layout (the icon region of the card at 8x: rune_tablet() / reflect_arrow() composite), so
size and placement stay, then img2img with Canny + Tile at `strength`. Writes build/hdhud/card_icons/<item>_s<seed>.png
(RGB, icon region only) for review; --pick writes <item>.png, which hd_hud_cards.card() uses.
  python -I tools/textures/hd_hud_card_icons_sd.py --seeds 1,2,3
  python -I tools/textures/hd_hud_card_icons_sd.py --pick rune=2,reflect=1
"""
import argparse, os, shutil, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_cards as C

OUT = ROOT / 'build/hdhud/card_icons'
ITEMS = {
    'rune': (('RUNE', 'STONE'), 'a carved dark blue-grey slate rune stone tablet with a glowing red rune, a complete tablet with a '
             'clean finished right edge, on old orange parchment, detailed realistic stone texture, sharp focus', 0.45),
    'reflect': (('REFLECT', 'SHOT'), 'photorealistic magic arrow flying diagonally up and to the right, polished steel arrowhead '
                'at the upper right tip, real yellow feather fletching at the lower left end, a crackling white-hot zigzag '
                'ricochet energy trail along the shaft, dark background, dramatic rim light, macro photo, sharp focus', 0.75),
}
NEG = 'cartoon, flat, vector, clipart, drawing, illustration, plastic, blurry, lowres, text, watermark, frame'


def region(item):
    """(card key, icon-region RGB at 8x on a dark backdrop, alpha of the region, tx)."""
    names = ITEMS[item][0]
    key = next(k for k, v in C.CARDS.items() if v[0] == names and not v[3])
    src = np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGBA'))
    hd4 = np.asarray(Image.open(ROOT / f'build/hudfont/prev/{key}.png').convert('RGBA'))
    tx = C.TEXT_X[names]
    big = np.asarray(Image.fromarray(hd4).resize((src.shape[1] * C.S, src.shape[0] * C.S), Image.LANCZOS)).astype(np.float32)
    # the rune starts from the completed-tablet layout; the arrow from the arcade icon itself (the vector redraw was flat)
    lay = big                                        # the arcade icon itself, polished
    reg = lay[:, :tx * C.S]
    a = reg[..., 3:] / 255.0
    rgb = reg[..., :3] * a + np.float32([26, 18, 34]) * (1 - a)
    return key, rgb.clip(0, 255).astype(np.uint8), reg[..., 3], tx


def generate(seeds):
    import torch
    from hd_select_sdxl import pipe_load, canny
    pipe = pipe_load()
    OUT.mkdir(parents=True, exist_ok=True)
    for item, (_, prompt, strength) in ITEMS.items():
        if item != 'rune':
            continue                                 # the reflect-shot rope stays the arcade icon (user pick)
        _, rgb, _, _ = region(item)
        h, w = rgb.shape[:2]
        k = 1024 / max(h, w); W, H = int(w * k) // 8 * 8, int(h * k) // 8 * 8
        src = Image.fromarray(rgb).resize((W, H), Image.LANCZOS)
        for seed in seeds:
            r = pipe(prompt=prompt, negative_prompt=NEG, image=src, control_image=[canny(src), src], control_mode=[3, 6],
                     controlnet_conditioning_scale=[0.5, 0.5], strength=strength, num_inference_steps=40, guidance_scale=6.0,
                     width=W, height=H, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            r.resize((w, h), Image.LANCZOS).save(OUT / f'{item}_s{seed}.png'); print(item, seed, flush=True)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--pick', type=lambda s: dict(kv.split('=') for kv in s.split(',')))
    a = ap.parse_args()
    if a.seeds:
        generate(a.seeds)
    for item, seed in (a.pick or {}).items():
        shutil.copy2(OUT / f'{item}_s{seed}.png', OUT / f'{item}.png')
