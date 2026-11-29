"""Shop category banners (/static, 128 x 64: GOLD, SPECIAL ITEMS, MAGIC, KEY) with the baked lettering set again in a real
gothic font (user rule: no upscaled lettering; 2026-11-28 HUD upgrade).

The pack image is taken to 8x, the arcade word and its coloured haze are painted out (cv2 inpaint inside the measured
text box plus its glow margin) and the word is set in New Rocker (SIL OFL) centred in the same box: a vertical fill
ramp (white into the banner colour), a dark outline and a soft outer glow in the banner colour.
  python -I tools/textures/hd_hud_banners.py
"""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import cv2

ROOT = Path(__file__).resolve().parents[2]
PACK, FINAL, PREV = ROOT / 'hd_hud', ROOT / 'build/hdhud/portraits', ROOT / 'build/hdhud/banner_prev'
FONT = 'D:/Arcade/AI/upscalers/fonts_fantasy/NewRocker-Regular.ttf'
S = 8
# key -> (lines, text box in texels x0, y0, x1, y1, fill top, fill bottom, glow)
BANNERS = {
    'c5eb98f4c7c80155': (('GOLD',), (58, 17, 105, 30), (255, 250, 220), (238, 168, 40), (255, 150, 20)),
    '9d30f8ec60ca1af8': (('SPECIAL', 'ITEMS'), (50, 10, 102, 31), (255, 236, 228), (214, 34, 28), (200, 10, 10)),
    '8686411a612e65c9': (('MAGIC',), (65, 17, 107, 27), (240, 250, 255), (60, 140, 255), (20, 90, 255)),
    '0317f096f3795595': (('KEY',), (59, 23, 101, 36), (255, 250, 220), (238, 168, 40), (255, 150, 20)),
}


def base(key):
    p = PREV / f'{key}.png'
    if not p.exists():
        PREV.mkdir(parents=True, exist_ok=True)
        Image.open(PACK / f'{key}.png').save(p)
    im = Image.open(p).convert('RGBA')
    return np.asarray(im.resize((128 * S, 64 * S), Image.LANCZOS)).copy()


def text_layer(lines, box):
    x0, y0, x1, y1 = (v * S for v in box)
    bw, bh = x1 - x0, y1 - y0
    n = len(lines); gap = int(0.12 * bh) if n > 1 else 0
    lh = (bh - gap * (n - 1)) / n
    K = 4
    lay = Image.new('L', (128 * S * K, 64 * S * K), 0); d = ImageDraw.Draw(lay)
    for i, t in enumerate(lines):
        f = ImageFont.truetype(FONT, 400); b = f.getbbox(t)
        size = 400 * lh * K / (b[3] - b[1])
        f = ImageFont.truetype(FONT, int(size)); b = f.getbbox(t)
        if b[2] - b[0] > bw * K:
            f = ImageFont.truetype(FONT, int(size * bw * K / (b[2] - b[0]))); b = f.getbbox(t)
        cx, cy = (x0 + bw / 2) * K, (y0 + i * (lh + gap) + lh / 2) * K
        d.text((cx - (b[0] + b[2]) / 2, cy - (b[1] + b[3]) / 2), t, font=f, fill=255)
    return np.asarray(lay.resize((128 * S, 64 * S), Image.LANCZOS), np.float32) / 255.0


def banner(key):
    lines, box, top, bot, glow = BANNERS[key]
    im = base(key).astype(np.float32)
    x0, y0, x1, y1 = box
    m = np.zeros((64 * S, 128 * S), np.uint8)
    m[max(4 * S, (y0 - 4) * S):(y1 + 4) * S, max(0, (x0 - 4) * S):min(106 * S, (x1 + 4) * S)] = 255   # clear of the frame pillar
    rgb = np.ascontiguousarray(im[..., :3].clip(0, 255).astype(np.uint8))
    rgb = cv2.inpaint(rgb, m, 9, cv2.INPAINT_TELEA).astype(np.float32)
    # a dark haze behind the word, so the inpaint never shows through as mush
    feather = cv2.GaussianBlur(m.astype(np.float32) / 255.0, (0, 0), S * 1.5)
    rgb = rgb * (1 - 0.55 * feather[..., None])
    t = text_layer(lines, box)
    outline = cv2.dilate(t, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9)))
    halo = cv2.GaussianBlur(cv2.dilate(t, np.ones((15, 15), np.uint8)), (0, 0), S * 1.4)
    ys = np.arange(64 * S, dtype=np.float32)[:, None]
    ramp = np.clip((ys - y0 * S) / max(1, (y1 - y0) * S), 0, 1)[..., None]
    fill = np.float32(top) * (1 - ramp) + np.float32(bot) * ramp
    for layer, col in ((np.clip(halo * 0.9, 0, 1), np.float32(glow)), (outline, np.float32([24, 10, 6])), (t, fill)):
        rgb = rgb * (1 - layer[..., None]) + col * layer[..., None]
    # the shop banners stand in a player slot under the empty-slot band, whose bottom edge is the top half of the select
    # rail (R 17.2): the rail's lower half and the slot's frame from the same master sheet go on top, so the two meet
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import hd_hud_metal as M
    mm, metal, _, margin = M.shade('select')
    X, R = 112, 16
    cm = mm[margin + R * S:margin + R * S + 64 * S, margin + X * S:margin + X * S + 128 * S].copy()
    cmet = metal[margin + R * S:margin + R * S + 64 * S, margin + X * S:margin + X * S + 128 * S]
    cm[4 * S:] = 0                                   # only the rail and the frame's top: the banner keeps its own art below
    cm[:, 112 * S:] = 0
    rgb = rgb * (1 - cm[..., None]) + cmet * cm[..., None]
    out = np.dstack([rgb, np.maximum(im[..., 3], cm * 255)]).clip(0, 255).round().astype(np.uint8)
    FINAL.mkdir(parents=True, exist_ok=True)
    Image.fromarray(out, 'RGBA').save(FINAL / f'{key}.png', optimize=True)
    Image.fromarray(out, 'RGBA').save(PACK / f'{key}.png', optimize=True)


if __name__ == '__main__':
    for k in BANNERS:
        banner(k)
    print('banners', len(BANNERS))
