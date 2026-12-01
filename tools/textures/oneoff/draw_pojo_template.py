"""Hand-built white rooster (Pojo) used as the costume reference for the code-character select painting.
Drawn procedurally with PIL (no model): python -I tools/textures/oneoff/draw_pojo_template.py OUT.png"""
import math, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageChops

S = 2; W, H = 1024 * S, 1280 * S
def P(pts): return [(x * S, y * S) for x, y in pts]
def mask(): return Image.new('L', (W, H), 0)
def ell(d, c, rx, ry, ang=0, fill=255, n=72):
    pts = []
    for i in range(n):
        t = 2 * math.pi * i / n; x, y = rx * math.cos(t), ry * math.sin(t)
        a = math.radians(ang); pts.append((c[0] + x * math.cos(a) - y * math.sin(a), c[1] + x * math.sin(a) + y * math.cos(a)))
    d.polygon(P(pts), fill=fill)
def grad(top, bot, y0, y1):
    y = np.clip((np.arange(H)[:, None] / S - y0) / (y1 - y0), 0, 1)[..., None]
    g = np.array(top, np.float32) * (1 - y) + np.array(bot, np.float32) * y
    return np.broadcast_to(g, (H, W, 3)).copy()

img = np.zeros((H, W, 3), np.float32); alpha = np.zeros((H, W), np.float32)
def paint(m, col, soft=1.5):
    global img, alpha
    a = np.asarray(m.filter(ImageFilter.GaussianBlur(soft * S)), np.float32)[..., None] / 255
    c = col if isinstance(col, np.ndarray) else np.broadcast_to(np.array(col, np.float32), (H, W, 3))
    img = img * (1 - a) + c * a; alpha = np.maximum(alpha, a[..., 0])
def strokes(curves, col, width):
    m = mask(); d = ImageDraw.Draw(m)
    for c in curves: d.line(P(c), fill=255, width=width * S, joint='curve')
    paint(m, col, 1.2)
def bez(p0, p1, p2, n=24):
    return [((1-t)**2*p0[0]+2*(1-t)*t*p1[0]+t*t*p2[0], (1-t)**2*p0[1]+2*(1-t)*t*p1[1]+t*t*p2[1]) for t in (i/n for i in range(n+1))]

WHITE = grad((250, 250, 248), (196, 198, 204), 300, 820)
# tail: sickle feathers fanning up and back (right)
for k, (ang, ln, w) in enumerate([(-75, 330, 46), (-58, 360, 50), (-40, 350, 52), (-22, 320, 50), (-5, 280, 46), (12, 230, 40)]):
    m = mask(); d = ImageDraw.Draw(m)
    a = math.radians(ang); base = (700, 500)
    tip = (base[0] + ln * math.cos(a), base[1] + ln * math.sin(a))
    ctrl = (base[0] + ln * 0.6 * math.cos(a) + 60, base[1] + ln * 0.6 * math.sin(a) - 40)
    curve = bez(base, ctrl, tip)
    for i, (x, y) in enumerate(curve):
        r = w * (1 - i / len(curve)) ** 0.7 + 6
        d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=255)
    paint(m, grad((236, 237, 240), (176, 180, 190), 150, 620) - k * 3)
    strokes([curve], (160, 164, 176), 3)
# legs and feet (yellow, scaly)
LEG = (226, 178, 52)
for lx, fx in ((470, 430), (560, 545)):
    m = mask(); d = ImageDraw.Draw(m)
    d.line(P([(lx, 700), (lx - 6, 800), (fx, 900)]), fill=255, width=40 * S, joint='curve')
    for tx, ty in ((fx - 95, 930), (fx - 40, 948), (fx + 30, 938), (fx + 66, 890)):
        d.line(P([(fx, 900), (tx, ty)]), fill=255, width=20 * S)
        d.ellipse(P([(tx - 9, ty - 9), (tx + 9, ty + 9)]), fill=255)
    paint(m, grad((236, 190, 70), (196, 140, 36), 700, 1010))
    strokes([[(lx - 14, 740 + 18 * i), (lx + 12, 744 + 18 * i)] for i in range(8)], (170, 120, 30), 2)
# thigh fluff
m = mask(); d = ImageDraw.Draw(m); ell(d, (505, 680), 150, 85); paint(m, grad((236, 237, 240), (178, 182, 192), 620, 770), 2)
# body
m = mask(); d = ImageDraw.Draw(m); ell(d, (540, 520), 250, 190, -8); paint(m, WHITE, 2)
# breast (front, left)
m = mask(); d = ImageDraw.Draw(m); ell(d, (370, 500), 150, 170, 10); paint(m, grad((252, 252, 250), (205, 207, 212), 360, 680), 3)
# shading under body
sh = mask(); d = ImageDraw.Draw(sh); ell(d, (540, 650), 230, 80, -6)
a = np.asarray(sh.filter(ImageFilter.GaussianBlur(40 * S)), np.float32)[..., None] / 255 * 0.35
img = img * (1 - a) + np.array((120, 126, 140), np.float32) * a
# wing with feather rows
m = mask(); d = ImageDraw.Draw(m); ell(d, (580, 500), 170, 105, -10); paint(m, grad((244, 245, 247), (190, 194, 204), 400, 610), 2)
rows = []
for r in range(4):
    for i in range(7):
        x = 470 + i * 34 + r * 18; y = 450 + r * 30 + i * 4
        rows.append(bez((x, y), (x + 18, y + 22 + r * 3), (x + 44, y + 16 + r * 2)))
strokes(rows, (172, 176, 190), 3)
strokes([bez((470, 590 - i * 6), (600, 612 - i * 4), (735, 560 - i * 10)) for i in range(3)], (165, 170, 184), 3)
# neck with hackle feathers
m = mask(); d = ImageDraw.Draw(m)
d.polygon(P([(230, 300), (300, 230), (380, 250), (440, 320), (500, 410), (470, 500), (330, 520), (250, 430)]), fill=255)
paint(m, grad((252, 252, 250), (214, 216, 222), 260, 480), 6)
strokes([bez((290 + i * 16, 330 + (i % 3) * 8), (310 + i * 17, 410), (330 + i * 14, 490 + (i % 2) * 14)) for i in range(10)],
        (200, 204, 214), 3)
# head
m = mask(); d = ImageDraw.Draw(m); ell(d, (292, 268), 88, 78, -10); paint(m, grad((253, 253, 251), (222, 224, 228), 210, 330), 2)
RED = grad((222, 34, 30), (170, 16, 20), 150, 400)
# comb: five rounded lobes
m = mask(); d = ImageDraw.Draw(m)
d.polygon(P([(215, 196), (360, 190), (362, 236), (226, 250)]), fill=255)
for i, (cx, cy, r) in enumerate([(222, 192, 30), (256, 166, 36), (294, 158, 38), (330, 168, 34), (360, 192, 28)]):
    ell(d, (cx, cy), r * 0.8, r)
paint(m, RED, 2)
strokes([bez((240 + i * 30, 230), (246 + i * 30, 205), (250 + i * 30, 182)) for i in range(4)], (150, 14, 18), 2)
# red face skin, wattles, ear lobe
m = mask(); d = ImageDraw.Draw(m); ell(d, (252, 284), 50, 36, -5); paint(m, (214, 52, 46), 3)
m = mask(); d = ImageDraw.Draw(m); ell(d, (222, 362), 26, 46, 8); ell(d, (256, 356), 24, 42, -6); paint(m, RED, 2)
m = mask(); d = ImageDraw.Draw(m); ell(d, (322, 304), 16, 20); paint(m, (240, 236, 228), 2)
# beak
m = mask(); d = ImageDraw.Draw(m); d.polygon(P([(212, 262), (156, 290), (214, 306)]), fill=255)
paint(m, grad((242, 200, 80), (200, 150, 40), 262, 300), 1)
strokes([[(158, 290), (212, 286)]], (150, 110, 30), 2)
# eye
m = mask(); d = ImageDraw.Draw(m); ell(d, (258, 264), 16, 16); paint(m, (226, 134, 30), 1)
m = mask(); d = ImageDraw.Draw(m); ell(d, (256, 264), 9, 9); paint(m, (12, 10, 10), 0.6)
m = mask(); d = ImageDraw.Draw(m); ell(d, (252, 259), 4, 4); paint(m, (255, 255, 255), 0.5)
# fine feather texture over white areas
rng = np.random.default_rng(7); n = np.asarray(Image.fromarray((rng.random((H // 6, W // 6)) * 255).astype(np.uint8))
                                              .resize((W, H), Image.BICUBIC), np.float32)[..., None] / 255 - 0.5
img = img + n * 10 * (img.mean(-1, keepdims=True) > 200)
out = Image.fromarray(img.clip(0, 255).astype(np.uint8)).convert('RGBA'); out.putalpha(Image.fromarray((alpha * 255).astype(np.uint8)))
out = out.resize((W // S, H // S), Image.LANCZOS)
bb = out.getchannel('A').point(lambda v: 255 if v > 8 else 0).getbbox(); out = out.crop(bb)
out.save(sys.argv[1]); print(out.size)
