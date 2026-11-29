"""Boss health bars (/monsters/*, 256 x 64, format 9: gold spear frames with the boss's head emblem, and the thin
coloured fills) brought to the HUD's new standard (user 2026-11-28).

frames  SDXL base + ControlNet-Tile (hd_hud_portraits.load_pipe) img2img from the pack image at strength 0.45 / control
        0.6: painted antique gold, every shape kept; the pack image's alpha is kept exactly.
fills   glossy glass tube like the player health bar (hd_hud_parts.bar): saturated colour, emissive core, a specular
        streak on the upper side, darker edges; alpha kept.
Writes the finished images into build/hdhud/portraits/<key>.png (pack PORTRAIT_DIR) and the pack folder.
  python -I tools/textures/hd_hud_boss_bars.py [--only key ...]
"""
import argparse, json, os, shutil, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
PACK, FINAL, PREV = ROOT / 'hd_hud', ROOT / 'build/hdhud/portraits', ROOT / 'build/hdhud/boss_prev'
PROMPT = ('ornate polished antique gold spear-shaped health bar frame with a carved monster head emblem, engraved gothic '
          'metalwork, deep shadows and bright gold highlights, dark fantasy game interface, crisp, sharp focus, black background')
NEG = 'blurry, soft, lowres, text, letters, noise, jpeg artifacts, photo, flat, plastic'


def pieces():
    c = json.loads((ROOT / 'build/hdtex_full/catalog.json').read_text(encoding='utf-8'))
    out = []
    for r in c:
        if any(d.startswith('/monsters/') for d in r['dirs']) and r['fmt'] == 9 and (r['width'], r['height']) == (256, 64):
            a = np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{r["key"]}.png').convert('RGBA'))[..., 3]
            rows = np.nonzero(a.any(1))[0]
            out.append((r['key'], 'fill' if len(rows) and rows.max() - rows.min() < 14 else 'frame'))
    return out


def current(key):
    p = PREV / f'{key}.png'
    if not p.exists():
        PREV.mkdir(parents=True, exist_ok=True)
        shutil.copy2(PACK / f'{key}.png', p)
    return np.asarray(Image.open(p).convert('RGBA')).astype(np.float32)


def fill(key):
    im = current(key); h, w = im.shape[:2]
    a = im[..., 3] / 255.0
    rows = np.nonzero((a > 0.5).any(1))[0]
    if not len(rows):
        return im
    y0, y1 = rows.min(), rows.max() + 1
    yy = np.arange(h, dtype=np.float32)[:, None]
    t = np.clip((yy - y0) / max(1, y1 - y0), 0, 1)                         # 0 at the top edge, 1 at the bottom
    col = im[..., :3]
    grey = col.mean(-1, keepdims=True); col = np.clip(grey + (col - grey) * 1.25, 0, 255)
    shade = 0.55 + 0.75 * np.exp(-((t - 0.45) / 0.32) ** 2)                 # rounded tube: bright core, dark edges
    rgb = col * shade[..., None]
    streak = np.exp(-((t - 0.22) / 0.07) ** 2)                              # glass streak near the top
    rgb += (255.0 - rgb) * (0.55 * streak)[..., None]
    return np.dstack([np.clip(rgb, 0, 255), im[..., 3]])


def frames(keys):
    import torch
    from hd_hud_portraits import load_pipe
    pipe = load_pipe()
    for key in keys:
        im = current(key); h, w = im.shape[:2]
        a = im[..., 3:] / 255.0
        rgb = (im[..., :3] * a).astype(np.uint8)
        W, H = 1536, 384
        src = Image.fromarray(rgb).resize((W, H), Image.LANCZOS)
        r = pipe(prompt=PROMPT, negative_prompt=NEG, image=src, control_image=src, strength=0.45, num_inference_steps=40,
                 guidance_scale=6.0, controlnet_conditioning_scale=0.6, width=W, height=H,
                 generator=torch.Generator('cuda').manual_seed(7)).images[0]
        new = np.asarray(r.resize((w, h), Image.LANCZOS), np.float32)
        out = np.dstack([new, im[..., 3]])
        save(key, out)
        print('frame', key, flush=True)


def save(key, im):
    FINAL.mkdir(parents=True, exist_ok=True)
    img = Image.fromarray(np.clip(im, 0, 255).round().astype(np.uint8), 'RGBA')
    img.save(FINAL / f'{key}.png', optimize=True); img.save(PACK / f'{key}.png', optimize=True)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--only', nargs='*')
    a = ap.parse_args()
    ps = [(k, kind) for k, kind in pieces() if not a.only or k in a.only]
    for k, kind in ps:
        if kind == 'fill':
            save(k, fill(k))
    frames([k for k, kind in ps if kind == 'frame'])
    print('pieces', len(ps))
