"""The ten 16 x 16 item icons of the HUD (gold key, four potions, rune stone, four gem keys) painted as HD icons
(user 2026-11-28: the vector redraws looked bad; icons in the game's gothic dark-fantasy look, not over-detailed).

Same model as the approved Hall-of-Legends portraits (hd_hud_portraits.load_pipe: SDXL base 1.0 + xinsir
ControlNet-Tile): the arcade icon, softly enlarged to 1024 on a dark backdrop, is repainted with an icon brief; the
silhouette is the arcade alpha traced smooth (hd_hud_trace.trace), with a thin dark rim so the icon reads on the HUD.
Output 128 x 128 (8x) into build/hdhud/portraits/<key>.png, which hd_hud_pack.py takes first (PORTRAIT_DIR).
  python -I tools/textures/hd_hud_item_icons.py --seeds 1,2,3          # candidates in build/hdhud/item_icons/cand
  python -I tools/textures/hd_hud_item_icons.py --pick 2 [--per key=seed,...]
"""
import argparse, os, shutil, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))

OUT = ROOT / 'build/hdhud/item_icons'
FINAL = ROOT / 'build/hdhud/portraits'
S = 8
POTION = 'round-bellied glass potion flask filled with glowing {c} elixir, small golden stopper, bright glint on the glass'
GEM_KEY = 'ornate antique gold key with a square gothic bow set with a cut glowing {c} gemstone, long shaft and two teeth'
ICONS = {
    '377701ab04c325ae': 'ornate antique gold key with a round gothic ring bow, long shaft and two square teeth',
    '496c0c3c2cd83b5e': POTION.format(c='deep blue'),
    '1a76de3055a222c9': POTION.format(c='emerald green'),
    '5dd635524d7ff1dc': POTION.format(c='blood red'),
    '2f3a3a50d4714385': POTION.format(c='golden yellow'),
    '0a72d3b8884e3983': 'small rough carved grey granite rune stone with a glowing magenta rune engraved in it',
    'd72a394f5528c646': GEM_KEY.format(c='sapphire blue'),
    '22482227d1d55efc': GEM_KEY.format(c='emerald green'),
    '73a26c37d3f3518e': GEM_KEY.format(c='ruby red'),
    '044ec46568239ae0': GEM_KEY.format(c='amber orange'),
    # power-up timer hourglass (128 x 128, /powerups) and the rune-stone counter icon (32 x 32, /static)
    'fefba4de8f742132': 'ornate gothic hourglass with a dark wrought-iron and gold frame, glowing violet glass bulbs, empty of sand',
    'd1a5cd89e6c1b648': 'small rough carved grey granite rune stone tablet with a deep engraved rune glyph',
}
STYLE = (', single video game item icon, centred, bold readable silhouette, clean dark outline, hand-painted gothic dark '
         'fantasy art, rich glossy shading, warm rim light, crisp edges, plain black background')
NEG = ('text, letters, frame, border, several objects, hands, cluttered, busy background, photo, blurry, noisy, '
       'jpeg artifacts, deformed')
BACK = np.float32([14, 10, 18])


def src(key):
    return np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGBA'))


def silhouette(rgba):
    """The arcade alpha traced smooth at 8x (0..1)."""
    import cv2
    from hd_hud_trace import trace
    a = rgba[..., 3].astype(np.float32) / 255.0
    soft = np.clip(cv2.resize(a, (a.shape[1] * S, a.shape[0] * S), interpolation=cv2.INTER_CUBIC), 0, 1)
    p = 4 * S
    return trace(np.pad(soft, p, mode='edge'), sigma=0.45 * S)[p:-p, p:-p]


def init_image(rgba):
    """The icon softly enlarged to 1024 over the dark backdrop (no pixel blocks for the model to copy)."""
    import cv2
    a = rgba[..., 3:].astype(np.float32) / 255.0
    rgb = rgba[..., :3].astype(np.float32) * a + BACK * (1 - a)
    big = cv2.resize(rgb, (1024, 1024), interpolation=cv2.INTER_CUBIC)
    big = cv2.GaussianBlur(big, (0, 0), 6)
    return Image.fromarray(np.clip(big, 0, 255).astype(np.uint8))


def generate(seeds, strength, cs):
    import torch
    from hd_hud_portraits import load_pipe
    pipe = load_pipe()
    (OUT / 'cand').mkdir(parents=True, exist_ok=True)
    for key, subject in ICONS.items():
        im = init_image(src(key))
        for seed in seeds:
            r = pipe(prompt=subject + STYLE, negative_prompt=NEG, image=im, control_image=im, strength=strength,
                     num_inference_steps=40, guidance_scale=6.5, controlnet_conditioning_scale=cs, width=1024, height=1024,
                     generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            r.save(OUT / 'cand' / f'{key}_s{seed}.png'); print('icon', key, seed, flush=True)


def finish(key, seed):
    """Candidate -> 128 x 128 RGBA. The painting is on plain black and fuller than the 16-texel arcade shape, so its own
    outline is the silhouette (lit pixels, holes filled, 1-texel feather), with a thin dark rim outside it."""
    import cv2
    paint = np.asarray(Image.open(OUT / 'cand' / f'{key}_s{seed}.png').convert('RGB'), np.float32)
    lit = (paint.max(-1) > 34).astype(np.uint8)
    lit = cv2.morphologyEx(lit, cv2.MORPH_CLOSE, np.ones((15, 15), np.uint8))
    n, lab, stats, _ = cv2.connectedComponentsWithStats(lit)
    keep = np.zeros_like(lit)
    for c in range(1, n):                                       # the object, not stray glints in the background
        if stats[c, cv2.CC_STAT_AREA] > 0.02 * lit.size:
            keep[lab == c] = 1
    # fill small holes (dark specks inside the object), keep real openings such as the key's ring transparent
    n2, lab2, st2, _ = cv2.connectedComponentsWithStats((1 - keep).astype(np.uint8))
    fill = keep.copy()
    for c in range(1, n2):
        x, y, w, h, area = st2[c]
        touches = x == 0 or y == 0 or x + w == keep.shape[1] or y + h == keep.shape[0]
        if not touches and area < 0.004 * keep.size:
            fill[lab2 == c] = 1
    N = src(key).shape[1] * S if src(key).shape[1] <= 32 else 1024   # 8x; the 128 x 128 hourglass at 1024
    sil = cv2.resize(cv2.GaussianBlur(fill.astype(np.float32), (0, 0), 3), (N, N), interpolation=cv2.INTER_AREA)
    sil = np.clip((sil - 0.5) * 2.2 + 0.5, 0, 1)
    rgb = cv2.resize(paint, (N, N), interpolation=cv2.INTER_AREA)
    if src(key).shape[1] >= 64:                     # big sources with soft glows: the arcade alpha, smoothly enlarged
        a0 = src(key)[..., 3].astype(np.float32) / 255.0
        a = np.clip(cv2.GaussianBlur(cv2.resize(a0, (N, N), interpolation=cv2.INTER_CUBIC), (0, 0), S * 0.4), 0, 1)
        out = np.dstack([rgb, a * 255]).clip(0, 255).round().astype(np.uint8)
        FINAL.mkdir(parents=True, exist_ok=True)
        Image.fromarray(out, 'RGBA').save(FINAL / f'{key}.png', optimize=True)
        return
    rim = np.clip(cv2.GaussianBlur(cv2.dilate(sil, np.ones((3, 3), np.uint8)), (0, 0), 0.8), 0, 1)
    a = np.maximum(sil, rim * 0.9)
    rgb = rgb * sil[..., None] + np.float32([12, 6, 4]) * (1 - sil[..., None])
    out = np.dstack([rgb, a * 255]).clip(0, 255).round().astype(np.uint8)
    FINAL.mkdir(parents=True, exist_ok=True)
    Image.fromarray(out, 'RGBA').save(FINAL / f'{key}.png', optimize=True)

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--strength', type=float, default=0.8)
    ap.add_argument('--cs', type=float, default=0.5)
    ap.add_argument('--pick', type=int)
    ap.add_argument('--per', type=lambda s: dict(kv.split('=') for kv in s.split(',')), default={})
    a = ap.parse_args()
    if a.seeds:
        generate(a.seeds, a.strength, a.cs)
    if a.pick is not None:
        for key in ICONS:
            finish(key, int(a.per.get(key, a.pick)))
