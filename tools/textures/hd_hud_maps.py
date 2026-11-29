"""Level map lettering redrawn (docs/HD_HUD_TEXTURES.md, 2026-11-26).

Each realm's map (/maps/level<R><n>, assembled as its 512 x 384 sheet by hd_hud_pack.map_layouts) carries painted uncial
lettering: the realm title and the place names. The texels are too few for an upscaler to keep the letters crisp, so:
  remove()  before upscaling, the old lettering (dark ink inside each label's padded box) is inpainted away at 1x;
  draw()    after upscaling (4x), each label is set in Uncial Antiqua (titles) / MedievalSharp (place names), SIL OFL, fitted to the tight box of the old ink,
            in the original's own ink colour, with the soft dark halo the painted lettering has.
Label boxes (sheet texels x0, y0, x1, y1) were read off each realm's sheet; spellings are the game's own.
"""
from pathlib import Path
import numpy as np
import cv2
from PIL import Image, ImageDraw, ImageFont

FONTS = Path('D:/Arcade/AI/upscalers/fonts_fantasy')
TITLE_FONT, NAME_FONT = FONTS / 'UncialAntiqua-Regular.ttf', FONTS / 'MedievalSharp.ttf'   # SIL OFL

LABELS = {
    'A': [('CASTLE', 158, 30, 336, 66), ('Courtyard', 70, 108, 166, 130), ('Chimera', 316, 98, 418, 122),
          ('Armory', 216, 160, 290, 182), ('Treasury', 366, 186, 460, 206), ('Dungeon', 196, 252, 280, 272)],
    'B': [('MOUNTAIN', 40, 40, 306, 80), ('Cliff', 142, 158, 192, 178), ('Dragon', 366, 118, 460, 142),
          ('Cavern', 354, 164, 416, 186), ('Peak', 64, 200, 112, 222), ('Cave', 328, 222, 372, 240),
          ('Valley', 216, 254, 274, 274)],
    'C': [('DESERT', 128, 26, 314, 66), ('Pyramid', 132, 112, 216, 136), ('Tomb', 252, 144, 304, 162),
          ('Temple', 60, 182, 124, 204), ('Ruins', 176, 204, 226, 222), ('Genie', 378, 254, 446, 276)],
    'D': [('FOREST', 134, 30, 320, 80), ('Branches', 188, 116, 276, 136), ('Tree', 262, 150, 306, 168),
          ('Spider', 328, 132, 410, 153), ('Queen', 348, 157, 420, 176), ('Swamp', 30, 218, 96, 238),
          ('Roots', 404, 254, 464, 274)],
    'E': [('TEMPLE', 136, 36, 334, 72), ('Temple', 56, 120, 124, 140), ('Alter', 350, 208, 402, 230)],
    'F': [('Gates', 266, 44, 316, 60), ('THE', 48, 160, 120, 190), ('UNDERWORLD', 30, 188, 280, 222),
          ('Throne', 150, 248, 216, 266)],
    'G': [('PROVINCE', 170, 32, 336, 68), ('Town', 96, 70, 150, 88), ('Mausoleum', 300, 134, 392, 152),
          ('Cemetary', 212, 204, 294, 224), ('Fields', 130, 252, 184, 270), ('Lich', 356, 256, 414, 280)],
    'H': [('BATTLE', 170, 30, 346, 68), ('Towers', 176, 164, 240, 184), ("Garm's Citadel", 344, 182, 464, 200),
          ('Trenches', 62, 256, 146, 276), ('Fortress', 262, 262, 342, 282)],
    'I': [('ICE DOMAIN', 136, 38, 356, 70), ('Fissure', 334, 142, 404, 162), ('Docks', 36, 174, 90, 194),
          ('Mine', 244, 192, 292, 210), ('Camp', 66, 256, 116, 276), ("Yeti's Cavern", 220, 256, 336, 276)],
    'J': [('DREAM', 194, 38, 346, 72), ('Carnival', 58, 140, 134, 158), ('Illusion', 230, 176, 296, 194),
          ('House', 100, 262, 154, 280), ('Wraith', 362, 256, 442, 280)],
    'K': [('SKY', 210, 28, 290, 66), ('Shipyard', 312, 132, 398, 152), ('Docks', 190, 158, 240, 176),
          ('Spire', 68, 240, 122, 258), ('Plague Fiend', 296, 256, 416, 278)],
}
PAD = 4


def realm_of(dirs):
    for d in dirs:
        if d.startswith('/maps/level') and len(d) > 11:
            return d[11]
    return None


def ink_mask(rgb, box):
    """Dark painted lettering inside the padded box: darker than 55 % of the local parchment luminance."""
    x0, y0, x1, y1 = box
    h, w = rgb.shape[:2]
    X0, Y0, X1, Y1 = max(0, x0 - PAD), max(0, y0 - PAD), min(w, x1 + PAD), min(h, y1 + PAD)
    lum = rgb[..., :3].astype(np.float32) @ np.float32([0.299, 0.587, 0.114])
    ring = lum[max(0, Y0 - 6):min(h, Y1 + 6), max(0, X0 - 6):min(w, X1 + 6)]
    paper = float(np.percentile(ring, 70))
    m = np.zeros((h, w), bool)
    m[Y0:Y1, X0:X1] = lum[Y0:Y1, X0:X1] < 0.55 * paper
    n, lab, st, _ = cv2.connectedComponentsWithStats(m.astype(np.uint8), connectivity=8)
    keep = np.zeros(n, bool); keep[1:] = st[1:, cv2.CC_STAT_AREA] >= 3            # drop specks
    return keep[lab]


def tight(m, box):
    ys, xs = np.nonzero(m)
    x0, y0, x1, y1 = box
    if len(xs) < 8:
        return box
    t = (int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1)
    ok = 0.7 <= (t[2] - t[0]) / (x1 - x0) <= 1.3 and 0.6 <= (t[3] - t[1]) / (y1 - y0) <= 1.4
    return t if ok else box


def plan(canvas, realm):
    """[(text, tight box, ink colour, removal mask)] for a sheet (1x RGBA)."""
    out = []
    for text, *box in LABELS.get(realm, []):
        m = ink_mask(canvas, box)
        b = tight(m, box)
        px = canvas[..., :3][m].astype(np.float32)
        if len(px):
            lum = px @ np.float32([0.299, 0.587, 0.114])
            ink = np.median(px[lum <= np.percentile(lum, 40)], 0)
        else:
            ink = np.float32([34, 20, 8])
        out.append((text, b, ink, m))
    # place names share their realm's ink (one label's samples can pick up the drawing behind it, e.g. Sky's Docks);
    # titles keep their own colour (the Underworld title is red)
    names = [o for o in out if o[0].upper() != o[0]]
    if names:
        shared = np.median(np.float32([o[2] for o in names]), 0)
        out = [(t, b, ink if t.upper() == t else shared, m) for t, b, ink, m in out]
    return out


def remove(canvas, labels):
    if not labels:
        return canvas
    m = np.zeros(canvas.shape[:2], np.uint8)
    for *_, lm in labels:
        m |= lm.astype(np.uint8)
    m = cv2.dilate(m, np.ones((3, 3), np.uint8))
    out = canvas.copy()
    out[..., :3] = cv2.inpaint(np.ascontiguousarray(canvas[..., :3]), m, 3, cv2.INPAINT_TELEA)
    return out


def text_mask(text, w, h, ss=4):
    """Anti-aliased coverage (h x w) of the text fitted to w x h: uniform size, then up to 12 % horizontal adjustment."""
    # the painted lettering is a heavy brush uncial: Uncial Antiqua with a faux-bold outline in the fill colour, sized
    # to the label's width (descenders may run up to 30 % past the box height, as the original's do)
    # realm titles (all capitals) in Uncial Antiqua like the painted titles; place names in MedievalSharp, whose
    # lowercase stays readable (Uncial Antiqua's n/i read as u/l at this size)
    title = text.upper() == text
    FONT = TITLE_FONT if title else NAME_FONT
    size = 400
    sw = lambda n: max(1, round((0.03 if title else 0.025) * n))
    f = ImageFont.truetype(str(FONT), size)
    x0, y0, x1, y1 = f.getbbox(text, stroke_width=sw(size))
    s = min(w * ss / (x1 - x0), 1.3 * h * ss / (y1 - y0))
    n = max(4, int(size * s))
    f = ImageFont.truetype(str(FONT), n)
    x0, y0, x1, y1 = f.getbbox(text, stroke_width=sw(n))
    im = Image.new('L', (x1 - x0 + 4, y1 - y0 + 4), 0)
    ImageDraw.Draw(im).text((2 - x0, 2 - y0), text, font=f, fill=255, stroke_width=sw(n), stroke_fill=255)
    tw = int(round(np.clip(w * ss, im.width * 0.88, im.width * 1.12)))
    th = im.height
    im = im.resize((tw, th), Image.LANCZOS)
    a = np.asarray(im.resize((max(1, tw // ss), max(1, th // ss)), Image.LANCZOS), np.float32) / 255.0
    return a


def draw(sheet4, labels, scale=4):
    """Sets the labels on the upscaled sheet (uint8 RGBA, `scale` x the 1x sheet)."""
    if not labels:
        return sheet4
    rgb = sheet4[..., :3].astype(np.float32)
    H, W = rgb.shape[:2]
    for text, (x0, y0, x1, y1), ink, _ in labels:
        a = text_mask(text, (x1 - x0) * scale, (y1 - y0) * scale)
        cx, cy = (x0 + x1) * scale / 2, (y0 + y1) * scale / 2
        X, Y = int(round(cx - a.shape[1] / 2)), int(round(cy - a.shape[0] / 2))
        full = np.zeros((H, W), np.float32)
        sx0, sy0 = max(0, X), max(0, Y)
        sx1, sy1 = min(W, X + a.shape[1]), min(H, Y + a.shape[0])
        full[sy0:sy1, sx0:sx1] = a[sy0 - Y:sy1 - Y, sx0 - X:sx1 - X]
        halo = cv2.GaussianBlur(full, (0, 0), 1.2 * scale) * 0.55
        dark = np.float32(ink) * 0.6
        rgb = rgb * (1 - halo[..., None]) + dark * halo[..., None]
        # ink with a slight top-to-bottom tone, as a brush stroke reads
        t = np.clip((np.arange(H, dtype=np.float32)[:, None] - Y) / max(1, a.shape[0]), 0, 1)[..., None]
        colour = np.float32(ink) * (1.12 - 0.24 * t)
        rgb = rgb * (1 - full[..., None]) + colour * full[..., None]
    out = sheet4.copy()
    out[..., :3] = np.clip(rgb, 0, 255).round().astype(np.uint8)
    return out
