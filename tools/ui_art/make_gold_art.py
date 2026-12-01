#!/usr/bin/env python3
"""Hoard rank emblems, a gold coin and a treasure chest for the gold progress UI (runtime/ui/gold_hud.*).

Our own procedural art (nothing from the game): every piece is drawn as masks at 4x supersampling, given a
bevelled height field and lit like struck metal (diffuse + an environment band + specular), then reduced with a
Lanczos filter. Output: one lossless WebP atlas, embedded in the program by tools/embed_files.py (CMakeLists.txt).

    python -I tools/ui_art/make_gold_art.py [OUT.webp] [--preview PREVIEW.png]

Atlas layout (keep in sync with runtime/ui/gold_hud.cpp), 1152 x 960 for the procedural
edition, 1152 x 1440 with --painted DIR (one registered PNG per named cell):
  rank emblems 0-5 at 384 px: (x = 384 * (r % 3), y = 384 * (r / 3))
  y 768: coin 192 at x 0, chest 192 at x 192, small emblems 0-5 at 96 px from x 384, small coin 96 at x 960,
         small chest 96 at x 1056 (y 768..864)
  y 960 and below: painted slab, blank chips, divider, progress trough and fill, ember line, rays and halo.
"""
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont
if "--painted" not in sys.argv:
    from scipy import ndimage

ROOT = Path(__file__).resolve().parents[2]
FONT = ROOT / "third_party/fonts/grenze_gotisch/GrenzeGotisch-Variable.ttf"
SS = 4  # supersampling
KR = 0.80                 # the medallion's share of an emblem; the gothic frame ornaments stand out around it
R_FRAME = 0.462 * KR      # the rim's outer radius in emblem coordinates

RAMPS = {
    "gold": [(0.0, (34, 18, 4)), (0.3, (120, 72, 16)), (0.55, (206, 150, 52)), (0.75, (246, 206, 112)), (0.9, (255, 238, 178)), (1.0, (255, 252, 232))],
    "pale": [(0.0, (40, 26, 10)), (0.35, (150, 104, 40)), (0.6, (226, 186, 104)), (0.85, (252, 232, 170)), (1.0, (255, 252, 236))],
    "silver": [(0.0, (22, 24, 30)), (0.35, (88, 94, 106)), (0.6, (164, 172, 186)), (0.82, (220, 226, 236)), (1.0, (255, 255, 255))],
    "bronze": [(0.0, (30, 14, 6)), (0.35, (112, 58, 26)), (0.6, (182, 108, 54)), (0.82, (232, 172, 112)), (1.0, (255, 232, 196))],
    "copper": [(0.0, (28, 12, 8)), (0.35, (98, 44, 26)), (0.6, (156, 82, 52)), (0.82, (202, 132, 96)), (1.0, (236, 196, 170))],
    "iron": [(0.0, (14, 14, 16)), (0.35, (54, 54, 60)), (0.6, (104, 104, 112)), (0.82, (156, 156, 164)), (1.0, (214, 214, 220))],
    "rust": [(0.0, (12, 10, 10)), (0.35, (50, 42, 40)), (0.6, (90, 80, 74)), (0.82, (132, 120, 110)), (1.0, (186, 176, 166))],
    "dark": [(0.0, (10, 8, 8)), (0.4, (40, 34, 30)), (0.7, (84, 74, 64)), (1.0, (150, 138, 120))],
    "wood": [(0.0, (20, 10, 4)), (0.4, (70, 36, 16)), (0.7, (118, 66, 30)), (1.0, (170, 110, 60))],
}


def ramp(name, t):
    stops = RAMPS[name]
    t = np.clip(t, 0, 1)
    out = np.zeros(t.shape + (3,), np.float32)
    for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
        m = (t >= t0) & (t <= t1)
        k = ((t - t0) / max(t1 - t0, 1e-6))[m][:, None]
        out[m] = np.array(c0, np.float32) * (1 - k) + np.array(c1, np.float32) * k
    return out


class Canvas:
    def __init__(self, size):
        self.n = size * SS
        self.rgb = np.zeros((self.n, self.n, 3), np.float32)
        self.a = np.zeros((self.n, self.n), np.float32)
        yy, xx = np.mgrid[0:self.n, 0:self.n].astype(np.float32)
        self.x, self.y = (xx + 0.5) / self.n, (yy + 0.5) / self.n

    def mask(self, fn):
        img = Image.new("L", (self.n, self.n), 0)
        fn(ImageDraw.Draw(img), self.n)
        return np.asarray(img, np.float32) / 255.0

    def over(self, rgb, alpha):
        alpha = np.clip(alpha, 0, 1)[..., None]
        self.rgb = self.rgb * (1 - alpha) + rgb * alpha
        self.a = self.a + (1 - self.a) * alpha[..., 0]

    def add(self, rgb, alpha):  # additive glow (light, no cover)
        self.rgb = self.rgb + rgb * np.clip(alpha, 0, 1)[..., None]
        self.a = np.maximum(self.a, np.clip(alpha, 0, 1) * 0.85)

    def shadow(self, mask, dx=0.012, dy=0.018, blur=0.012, k=0.7):
        sh = ndimage.shift(mask, (dy * self.n, dx * self.n), order=1)
        sh = ndimage.gaussian_filter(sh, blur * self.n)
        self.over(np.zeros((self.n, self.n, 3), np.float32), sh * k)

    def image(self, size):
        rgba = np.dstack([np.clip(self.rgb, 0, 255), np.clip(self.a * 255, 0, 255)]).astype(np.uint8)
        img = Image.fromarray(rgba, "RGBA")
        # Reduce in premultiplied space so transparent edges never bleed black.
        pre = np.asarray(img, np.float32)
        pre[..., :3] *= pre[..., 3:4] / 255.0
        small = np.dstack([np.asarray(Image.fromarray(pre[..., c]).resize((size, size), Image.LANCZOS)) for c in range(4)])
        a = np.clip(small[..., 3], 0, 255)
        rgb = np.where(a[..., None] > 0.5, small[..., :3] * 255.0 / np.maximum(a[..., None], 1e-3), 0)
        return Image.fromarray(np.dstack([np.clip(rgb, 0, 255), a]).astype(np.uint8), "RGBA")


def bevel(mask, width_px, profile="round"):
    inside = ndimage.distance_transform_edt(mask > 0.5)
    h = np.clip(inside / max(width_px, 1), 0, 1)
    if profile == "round":
        h = np.sqrt(1 - (1 - h) ** 2)
    elif profile == "ridge":
        h = 1 - np.abs(1 - 2 * np.clip(inside / max(width_px * 2, 1), 0, 1))
        h = np.sqrt(np.clip(h, 0, 1))
    return ndimage.gaussian_filter(h, 1.2) * mask


def metal(c, h, ramp_name, strength=1.0, spec=0.9, spec_pow=28, light=(-0.55, -0.7, 0.55), ambient=0.22):
    gy, gx = np.gradient(h * c.n * 0.06 * strength)
    nx, ny, nz = -gx, -gy, np.ones_like(h)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    nx, ny, nz = nx / ln, ny / ln, nz / ln
    lx, ly, lz = np.array(light) / np.linalg.norm(light)
    diff = np.clip(nx * lx + ny * ly + nz * lz, 0, 1)
    # environment band: reflected view direction's vertical component (a bright sky above, dark floor below)
    ry = 2 * nz * ny
    env = 0.5 - 0.5 * ry
    band = np.clip(0.55 + 0.45 * np.sin(env * 5.2 - 1.2), 0, 1)
    t = np.clip(ambient + 0.55 * diff + 0.28 * band * diff ** 0.5, 0, 1)
    col = ramp(ramp_name, t)
    hx, hy, hz = lx, ly, lz + 1
    hn = math.sqrt(hx * hx + hy * hy + hz * hz)
    s = np.clip((nx * hx + ny * hy + nz * hz) / hn, 0, 1) ** spec_pow
    col = col + (s * spec * 255)[..., None] * np.array([1.0, 0.97, 0.88], np.float32)
    return col


def layer(c, mask, ramp_name, bevel_w=0.02, profile="round", shadow=True, strength=1.0, spec=0.9, extra_h=None):
    if shadow:
        c.shadow(mask)
    h = bevel(mask, bevel_w * c.n, profile)
    if extra_h is not None:
        h = h + extra_h * mask
    c.over(metal(c, h, ramp_name, strength, spec), mask)
    return h


def noise(c, scale, seed):
    rng = np.random.default_rng(seed)
    return ndimage.gaussian_filter(rng.standard_normal((c.n, c.n)).astype(np.float32), scale * c.n)


def circle(cx, cy, r):
    return lambda d, n: d.ellipse([(cx - r) * n, (cy - r) * n, (cx + r) * n, (cy + r) * n], fill=255)


def ring(cx, cy, r0, r1):
    def f(d, n):
        d.ellipse([(cx - r1) * n, (cy - r1) * n, (cx + r1) * n, (cy + r1) * n], fill=255)
        d.ellipse([(cx - r0) * n, (cy - r0) * n, (cx + r0) * n, (cy + r0) * n], fill=0)
    return f


def poly(points):
    return lambda d, n: d.polygon([(x * n, y * n) for x, y in points], fill=255)


def star(cx, cy, r0, r1, k, rot=-math.pi / 2):
    pts = []
    for i in range(2 * k):
        a = rot + i * math.pi / k
        r = r1 if i % 2 == 0 else r0
        pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
    return pts


def gem(c, cx, cy, r, colour, facets=8):
    m = c.mask(circle(cx, cy, r))
    c.shadow(m, 0.006, 0.01, 0.006, 0.8)
    d = np.sqrt((c.x - cx) ** 2 + (c.y - cy) ** 2) / r
    base = np.array(colour, np.float32)
    shade = np.clip(1.15 - 0.75 * d ** 1.6, 0.15, 1.3)
    ang = np.arctan2(c.y - cy, c.x - cx)
    facet = 0.85 + 0.15 * np.cos(ang * facets) * (d > 0.45)
    col = base[None, None, :] * (shade * facet)[..., None]
    # inner glow, a white catch light and a dark girdle
    glow = np.clip(1 - np.sqrt((c.x - cx - r * 0.15) ** 2 + (c.y - cy - r * 0.2) ** 2) / (r * 0.6), 0, 1)
    col = col + glow[..., None] * base * 0.6
    hl = np.clip(1 - np.sqrt((c.x - cx + r * 0.35) ** 2 + (c.y - cy + r * 0.38) ** 2) / (r * 0.28), 0, 1) ** 1.5
    col = col + hl[..., None] * 255
    col = col * np.where(d > 0.9, 0.55, 1.0)[..., None]
    c.over(col, m)
    # a setting: thin gold collet
    layer(c, c.mask(ring(cx, cy, r * 0.97, r * 1.14)), "gold", 0.004, shadow=False)


def field(c, r, colour, seed, glow=None):
    m = c.mask(circle(0.5, 0.5, r))
    d = np.sqrt((c.x - 0.5) ** 2 + (c.y - 0.5) ** 2) / r
    base = np.array(colour, np.float32)
    tex = noise(c, 0.004, seed) * 0.9 + noise(c, 0.02, seed + 1) * 2.0
    shade = np.clip(1.25 - 0.9 * d ** 2.2 + tex * 0.12, 0.2, 1.6)
    col = base[None, None, :] * shade[..., None]
    if glow is not None:
        g = np.clip(1 - d, 0, 1) ** 2
        col = col + g[..., None] * np.array(glow, np.float32) * 0.6
    c.over(col, m)
    # inner shadow under the rim
    c.over(np.zeros_like(c.rgb), m * np.clip((d - 0.82) / 0.18, 0, 1) ** 2 * 0.85)


def rays(c, colour, count):
    if count:
        pts_mask = np.zeros((c.n, c.n), np.float32)
        for i in range(count):
            a = i * 2 * math.pi / count - math.pi / 2
            long = 0.5 if i % 2 == 0 else 0.44
            w = 0.06 if i % 2 == 0 else 0.04
            p = [(0.5 + math.cos(a - w) * 0.3, 0.5 + math.sin(a - w) * 0.3), (0.5 + math.cos(a) * long, 0.5 + math.sin(a) * long),
                 (0.5 + math.cos(a + w) * 0.3, 0.5 + math.sin(a + w) * 0.3)]
            pts_mask = np.maximum(pts_mask, c.mask(poly(p)))
        glow = ndimage.gaussian_filter(pts_mask, 0.03 * c.n)
        c.add(np.full_like(c.rgb, 1.0) * np.array(colour, np.float32), glow * 0.9)
        layer(c, pts_mask, "pale", 0.012, profile="ridge")


def rim(c, metal_name, r_in, r_out, studs, spikes=0, crack=False):
    if spikes:
        sm = np.zeros((c.n, c.n), np.float32)
        for i in range(spikes):
            a = (i + 0.5) * 2 * math.pi / spikes - math.pi / 2
            w = math.pi / spikes * 0.42
            p = [(0.5 + math.cos(a - w) * (r_out - 0.01), 0.5 + math.sin(a - w) * (r_out - 0.01)),
                 (0.5 + math.cos(a) * (r_out + 0.035), 0.5 + math.sin(a) * (r_out + 0.035)),
                 (0.5 + math.cos(a + w) * (r_out - 0.01), 0.5 + math.sin(a + w) * (r_out - 0.01))]
            sm = np.maximum(sm, c.mask(poly(p)))
        layer(c, sm, "dark" if metal_name in ("iron", "bronze") else metal_name, 0.01, profile="ridge")
    m = c.mask(ring(0.5, 0.5, r_in, r_out))
    if crack:  # a notch broken out of the rim
        notch = c.mask(poly([(0.80, 0.70), (0.90, 0.74), (0.86, 0.80), (0.79, 0.76)]))
        m = np.clip(m - notch, 0, 1)
    c.shadow(m, 0.01, 0.016, 0.012, 0.8)
    h = bevel(m, (r_out - r_in) * 0.5 * c.n, "round")
    # a groove along the middle of the rim
    d = np.sqrt((c.x - 0.5) ** 2 + (c.y - 0.5) ** 2)
    mid = (r_in + r_out) * 0.5
    h = h - 0.25 * np.exp(-((d - mid) / ((r_out - r_in) * 0.08)) ** 2) * m
    c.over(metal(c, h, metal_name), m)
    inner = c.mask(ring(0.5, 0.5, r_in - 0.012, r_in - 0.003))
    layer(c, inner, metal_name, 0.004, shadow=False)
    sm = np.zeros((c.n, c.n), np.float32)
    for i in range(studs):
        a = i * 2 * math.pi / studs - math.pi / 2
        sm = np.maximum(sm, c.mask(circle(0.5 + math.cos(a) * mid, 0.5 + math.sin(a) * mid, (r_out - r_in) * 0.3)))
    if studs:
        layer(c, sm, metal_name, (r_out - r_in) * 0.3, strength=1.4, spec=1.2)


def coin_shape(c, cx, cy, r, metal_name="gold", emboss=None, shadow=True):
    m = c.mask(circle(cx, cy, r))
    if shadow:
        c.shadow(m, 0.006, 0.01, 0.006, 0.7)
    d = np.sqrt((c.x - cx) ** 2 + (c.y - cy) ** 2) / r
    h = bevel(m, r * 0.18 * c.n) - 0.35 * np.clip((0.78 - d) / 0.05, 0, 1) * m
    if emboss is not None:
        h = h + emboss * 0.5
    c.over(metal(c, h, metal_name, 1.2), m)


def letter_mask(c, text, cx, cy, size):
    img = Image.new("L", (c.n, c.n), 0)
    font = ImageFont.truetype(str(FONT), int(size * c.n))
    try:
        font.set_variation_by_axes([900])
    except Exception:
        pass
    d = ImageDraw.Draw(img)
    box = d.textbbox((0, 0), text, font=font)
    d.text((cx * c.n - (box[0] + box[2]) / 2, cy * c.n - (box[1] + box[3]) / 2), text, font=font, fill=255)
    return np.asarray(img, np.float32) / 255.0


# ---- Emblems --------------------------------------------------------------------------------------------------

# ---- Gothic frame ornaments (the HD HUD's pointed silver filigree and skull bosses) ----------------------------
def fleurs(c, metal_name, count, tip=0.495, width=0.2, start=-math.pi / 2):
    """Pointed gothic lobes standing out of the rim, each with a ball finial; behind the rim."""
    m = np.zeros((c.n, c.n), np.float32)
    balls = np.zeros((c.n, c.n), np.float32)
    for i in range(count):
        a = start + i * 2 * math.pi / count
        w = width * (4.0 / count) ** 0.5
        pts = []
        for k in range(9):  # a pointed arch: two arcs meeting at the tip
            t = k / 8
            ang = a - w + w * t
            r = R_FRAME - 0.03 + (tip - 0.02 - R_FRAME + 0.03) * math.sin(t * math.pi / 2) ** 1.6
            pts.append((0.5 + math.cos(ang) * r, 0.5 + math.sin(ang) * r))
        pts.append((0.5 + math.cos(a) * tip, 0.5 + math.sin(a) * tip))
        for k in range(8, -1, -1):
            t = k / 8
            ang = a + w - w * t
            r = R_FRAME - 0.03 + (tip - 0.02 - R_FRAME + 0.03) * math.sin(t * math.pi / 2) ** 1.6
            pts.append((0.5 + math.cos(ang) * r, 0.5 + math.sin(ang) * r))
        m = np.maximum(m, c.mask(poly(pts)))
        # a trefoil hole in each lobe (gothic tracery)
        hx, hy = 0.5 + math.cos(a) * (tip - 0.055), 0.5 + math.sin(a) * (tip - 0.055)
        m = np.clip(m - c.mask(circle(hx, hy, 0.016)), 0, 1)
        balls = np.maximum(balls, c.mask(circle(0.5 + math.cos(a + w * 0.62) * (R_FRAME + 0.02), 0.5 + math.sin(a + w * 0.62) * (R_FRAME + 0.02), 0.013)))
        balls = np.maximum(balls, c.mask(circle(0.5 + math.cos(a - w * 0.62) * (R_FRAME + 0.02), 0.5 + math.sin(a - w * 0.62) * (R_FRAME + 0.02), 0.013)))
    layer(c, m, metal_name, 0.02, profile="ridge", strength=1.2)
    layer(c, balls, metal_name, 0.013, shadow=False, strength=1.5, spec=1.2)


def skull_mask(c, cx, cy, s):
    """A small skull (cranium, cheeks, jaw) and its dark holes (eyes, nose, teeth gaps)."""
    m = np.maximum(c.mask(circle(cx, cy - s * 0.12, s * 0.5)),
                   c.mask(lambda d, n: d.rounded_rectangle([(cx - s * 0.3) * n, (cy + s * 0.05) * n, (cx + s * 0.3) * n, (cy + s * 0.48) * n],
                                                           radius=s * 0.1 * n, fill=255)))
    holes = np.maximum(c.mask(circle(cx - s * 0.2, cy - s * 0.04, s * 0.14)), c.mask(circle(cx + s * 0.2, cy - s * 0.04, s * 0.14)))
    holes = np.maximum(holes, c.mask(poly([(cx, cy + s * 0.08), (cx - s * 0.07, cy + s * 0.22), (cx + s * 0.07, cy + s * 0.22)])))
    for k in (-1, 0, 1):
        holes = np.maximum(holes, c.mask(lambda d, n, k=k: d.rectangle([(cx + k * s * 0.12 - s * 0.012) * n, (cy + s * 0.32) * n,
                                                                         (cx + k * s * 0.12 + s * 0.012) * n, (cy + s * 0.48) * n], fill=255)))
    return m, holes


def skull_boss(c, metal_name, eyes=None, at=(0.5, 0.5 + R_FRAME + 0.02), s=0.11):
    """A skull boss on the rim, as on the HUD's column tops; `eyes`: a glow colour for the sockets."""
    cx, cy = at
    m, holes = skull_mask(c, cx, cy, s)
    plate = c.mask(lambda d, n: d.polygon([((cx - s * 0.75) * n, (cy - s * 0.2) * n), ((cx + s * 0.75) * n, (cy - s * 0.2) * n),
                                           ((cx + s * 0.4) * n, (cy + s * 0.55) * n), ((cx - s * 0.4) * n, (cy + s * 0.55) * n)], fill=255))
    layer(c, plate, "dark", 0.006)
    layer(c, m, metal_name, 0.016, strength=1.3)
    c.over(np.zeros_like(c.rgb) + 6, holes * 0.95)
    if eyes is not None:
        eye = np.maximum(c.mask(circle(cx - s * 0.2, cy - s * 0.04, s * 0.07)), c.mask(circle(cx + s * 0.2, cy - s * 0.04, s * 0.07)))
        c.add(np.zeros_like(c.rgb) + np.array(eyes, np.float32), ndimage.gaussian_filter(eye, 0.012 * c.n) * 1.2)
        c.over(np.zeros_like(c.rgb) + np.array([255, 240, 200], np.float32), eye * 0.7)


def horns(c, metal_name):
    """Two curved dragon horns rising from the top of the rim."""
    m = np.zeros((c.n, c.n), np.float32)
    for sgn in (-1, 1):
        base, ctrl, tip = (0.5 + sgn * 0.17, 0.2), (0.5 + sgn * 0.30, 0.02), (0.5 + sgn * 0.48, 0.06)
        left, right = [], []
        for k in range(21):
            t = k / 20
            x = (1 - t) ** 2 * base[0] + 2 * (1 - t) * t * ctrl[0] + t * t * tip[0]
            y = (1 - t) ** 2 * base[1] + 2 * (1 - t) * t * ctrl[1] + t * t * tip[1]
            dx = 2 * (1 - t) * (ctrl[0] - base[0]) + 2 * t * (tip[0] - ctrl[0])
            dy = 2 * (1 - t) * (ctrl[1] - base[1]) + 2 * t * (tip[1] - ctrl[1])
            ln = math.hypot(dx, dy) or 1
            w = 0.06 * (1 - t) ** 0.9
            left.append((x - dy / ln * w, y + dx / ln * w)); right.append((x + dy / ln * w, y - dx / ln * w))
        m = np.maximum(m, c.mask(poly(left + right[::-1])))
    ridges = (np.sin((c.x * 0 + np.hypot(c.x - 0.5, c.y - 0.2)) * 260) * 0.5 + 0.5) * 0.15
    layer(c, m, metal_name, 0.02, extra_h=ridges)


def wings(c):
    """Golden feathered wings behind the medallion (Legend)."""
    for sgn in (-1, 1):
        fm = np.zeros((c.n, c.n), np.float32)
        for k in range(7):
            ang = math.radians(200 - k * 17) if sgn < 0 else math.radians(-20 + k * 17)
            L = 0.27 - k * 0.015
            px, py = 0.5 + sgn * 0.24, 0.40 + k * 0.02
            ex, ey = px + math.cos(ang) * L, py + math.sin(ang) * L * 0.75
            nx, ny = -(ey - py), (ex - px)
            ln = math.hypot(nx, ny) or 1
            w = 0.05
            fm = np.maximum(fm, c.mask(poly([(px + nx / ln * w, py + ny / ln * w), (ex, ey), (px - nx / ln * w, py - ny / ln * w)])))
        fm *= (np.hypot(c.x - 0.5, c.y - 0.5) > R_FRAME - 0.05)
        layer(c, fm, "pale", 0.012, profile="ridge", strength=1.1)


def lugs(c, metal_name, count):
    m = np.zeros((c.n, c.n), np.float32)
    rv = np.zeros((c.n, c.n), np.float32)
    for i in range(count):
        a = i * 2 * math.pi / count - math.pi / 2
        ux, uy = math.cos(a), math.sin(a)
        vx, vy = -uy, ux
        r0, r1, w = R_FRAME - 0.03, R_FRAME + 0.05, 0.05
        m = np.maximum(m, c.mask(poly([(0.5 + ux * r0 + vx * w, 0.5 + uy * r0 + vy * w), (0.5 + ux * r1 + vx * w * 0.7, 0.5 + uy * r1 + vy * w * 0.7),
                                      (0.5 + ux * r1 - vx * w * 0.7, 0.5 + uy * r1 - vy * w * 0.7), (0.5 + ux * r0 - vx * w, 0.5 + uy * r0 - vy * w)])))
        rv = np.maximum(rv, c.mask(circle(0.5 + ux * (R_FRAME + 0.025), 0.5 + uy * (R_FRAME + 0.025), 0.012)))
    layer(c, m, metal_name, 0.012)
    layer(c, rv, metal_name, 0.012, shadow=False, strength=1.5, spec=1.2)


def back_ornaments(c, rank):
    if rank == 1:
        lugs(c, "bronze", 4)
    elif rank == 2:
        fleurs(c, "silver", 4)
    elif rank == 3:
        fleurs(c, "gold", 8)
    elif rank == 4:
        horns(c, "bronze")
        fleurs(c, "gold", 8, start=-math.pi / 2 + math.pi / 8)
    elif rank == 5:
        wings(c)
        fleurs(c, "gold", 8)


def front_ornaments(c, rank):
    if rank == 3:
        skull_boss(c, "pale")
    elif rank == 4:
        skull_boss(c, "pale", eyes=(255, 80, 20))
    elif rank == 5:
        skull_boss(c, "pale", eyes=(190, 120, 255))
        gem(c, 0.5, 0.5 - R_FRAME - 0.035, 0.03, (170, 80, 255))


def emblem(rank, size):
    back = Canvas(size)
    back_ornaments(back, rank)
    back.shadow(back.mask(circle(0.5, 0.5, R_FRAME)), 0.01, 0.016, 0.014, 0.8)
    img = back.image(size)
    inner = medallion(rank, int(round(size * KR)))
    o = (size - inner.width) // 2
    img.alpha_composite(inner, (o, o))
    front = Canvas(size)
    front_ornaments(front, rank)
    img.alpha_composite(front.image(size))
    return img


def medallion(rank, size):
    c = Canvas(size)
    R_IN, R_OUT = 0.385, 0.462
    if rank == 0:  # Pauper: cracked slate, an iron rim with a notch, one worn copper coin
        field(c, R_IN, (34, 31, 34), 11)
        cr = np.zeros((c.n, c.n), np.float32)
        img = Image.new("L", (c.n, c.n), 0)
        d = ImageDraw.Draw(img)
        for path in ([(0.18, 0.40), (0.30, 0.45), (0.36, 0.42), (0.44, 0.50)], [(0.62, 0.20), (0.60, 0.30), (0.66, 0.36), (0.64, 0.44)],
                     [(0.56, 0.84), (0.58, 0.74), (0.66, 0.70), (0.80, 0.72)]):
            d.line([(x * c.n, y * c.n) for x, y in path], fill=255, width=int(0.006 * c.n), joint="curve")
        cr = np.asarray(img, np.float32) / 255.0
        c.over(np.zeros_like(c.rgb) + np.array([6, 5, 6], np.float32), cr * 0.9)
        rim(c, "rust", R_IN, R_OUT, 8, crack=True)
        coin_shape(c, 0.5, 0.53, 0.17, "copper")
        hole = c.mask(poly([(0.465, 0.495), (0.535, 0.495), (0.535, 0.565), (0.465, 0.565)]))
        c.over(np.zeros_like(c.rgb) + np.array([20, 18, 20], np.float32), hole)
        layer(c, c.mask(lambda d, n: (d.rectangle([0.445 * n, 0.475 * n, 0.555 * n, 0.585 * n], fill=255),
                                      d.rectangle([0.465 * n, 0.495 * n, 0.535 * n, 0.565 * n], fill=0))), "copper", 0.006, shadow=False)
        # wear: dark speckles
        sp = (noise(c, 0.002, 5) > 0.5).astype(np.float32) * c.mask(circle(0.5, 0.53, 0.16))
        c.over(np.zeros_like(c.rgb) + 20, sp * 0.5)
    elif rank == 1:  # Scavenger: a tied coin purse on brown leather, bronze rim
        field(c, R_IN, (52, 30, 18), 21)
        rim(c, "bronze", R_IN, R_OUT, 8)
        for (x, y, r) in ((0.30, 0.72, 0.055), (0.70, 0.73, 0.05), (0.62, 0.79, 0.045)):
            coin_shape(c, x, y, r, "gold")
        body = np.maximum(c.mask(circle(0.5, 0.58, 0.175)), c.mask(poly([(0.40, 0.46), (0.60, 0.46), (0.55, 0.38), (0.45, 0.38)])))
        layer(c, body, "bronze", 0.07, extra_h=noise(c, 0.01, 3) * 0.2)
        top = c.mask(poly([(0.36, 0.25), (0.44, 0.36), (0.56, 0.36), (0.64, 0.25), (0.57, 0.29), (0.5, 0.24), (0.43, 0.29)]))
        layer(c, top, "bronze", 0.025)
        tie = c.mask(lambda d, n: d.rounded_rectangle([0.42 * n, 0.355 * n, 0.58 * n, 0.4 * n], radius=0.02 * n, fill=255))
        layer(c, tie, "gold", 0.015)
        coin_shape(c, 0.5, 0.6, 0.07, "gold", emboss=bevel(letter_mask(c, "G", 0.5, 0.6, 0.09), 0.006 * c.n), shadow=False)
    elif rank == 2:  # Treasure Hunter: a key across a compass star, silver rim, teal enamel
        field(c, R_IN, (14, 40, 48), 31, glow=(20, 60, 70))
        rim(c, "silver", R_IN, R_OUT, 12)
        layer(c, c.mask(poly(star(0.5, 0.5, 0.07, 0.33, 4))), "bronze", 0.03, profile="ridge")
        layer(c, c.mask(poly(star(0.5, 0.5, 0.05, 0.21, 4, rot=-math.pi / 4))), "silver", 0.02, profile="ridge")
        key = Image.new("L", (c.n, c.n), 0)
        d = ImageDraw.Draw(key)
        n = c.n
        d.ellipse([0.20 * n, 0.40 * n, 0.38 * n, 0.60 * n], fill=255)
        for (x, y) in ((0.215, 0.41), (0.215, 0.59), (0.17, 0.5)):
            d.ellipse([(x - 0.045) * n, (y - 0.045) * n, (x + 0.045) * n, (y + 0.045) * n], fill=255)
        d.ellipse([0.25 * n, 0.455 * n, 0.33 * n, 0.545 * n], fill=0)
        d.rectangle([0.36 * n, 0.48 * n, 0.80 * n, 0.52 * n], fill=255)
        d.rectangle([0.40 * n, 0.465 * n, 0.43 * n, 0.535 * n], fill=255)
        d.rectangle([0.68 * n, 0.52 * n, 0.72 * n, 0.60 * n], fill=255)
        d.rectangle([0.75 * n, 0.52 * n, 0.80 * n, 0.63 * n], fill=255)
        key = key.rotate(38, resample=Image.BICUBIC, center=(0.5 * n, 0.5 * n))
        layer(c, np.asarray(key, np.float32) / 255.0, "pale", 0.014, strength=1.3)
        gem(c, 0.5, 0.5, 0.035, (60, 200, 210))
    elif rank == 3:  # Gold Baron: a jewelled crown over stacked coins, gold rim with spikes, crimson enamel
        field(c, R_IN, (70, 12, 16), 41, glow=(60, 10, 10))
        rim(c, "gold", R_IN, R_OUT, 12)
        for i, (x, n_coins) in enumerate(((0.36, 3), (0.5, 4), (0.64, 3))):
            for k in range(n_coins):
                y = 0.74 - k * 0.032 + (0.02 if i != 1 else 0)
                m = c.mask(lambda d, n, x=x, y=y: d.ellipse([(x - 0.075) * n, (y - 0.03) * n, (x + 0.075) * n, (y + 0.03) * n], fill=255))
                layer(c, m, "gold", 0.01)
        crown = poly([(0.29, 0.55), (0.29, 0.40), (0.36, 0.47), (0.40, 0.33), (0.45, 0.44), (0.5, 0.27), (0.55, 0.44), (0.6, 0.33),
                      (0.64, 0.47), (0.71, 0.40), (0.71, 0.55)])
        layer(c, c.mask(crown), "gold", 0.022, profile="ridge")
        band = c.mask(lambda d, n: d.rounded_rectangle([0.28 * n, 0.52 * n, 0.72 * n, 0.59 * n], radius=0.015 * n, fill=255))
        layer(c, band, "gold", 0.014)
        balls = np.zeros((c.n, c.n), np.float32)
        for (x, y) in ((0.29, 0.39), (0.40, 0.32), (0.5, 0.255), (0.6, 0.32), (0.71, 0.39)):
            balls = np.maximum(balls, c.mask(circle(x, y, 0.022)))
        layer(c, balls, "pale", 0.02, strength=1.5, spec=1.3)
        gem(c, 0.5, 0.555, 0.026, (210, 30, 40))
        gem(c, 0.38, 0.555, 0.018, (40, 80, 220))
        gem(c, 0.62, 0.555, 0.018, (40, 80, 220))
    elif rank == 4:  # Dragon's Hoard: dragon wings over a heap of gold with a great ruby, gold rim, ember enamel
        field(c, R_IN, (40, 8, 6), 51, glow=(140, 40, 10))
        wings = np.zeros((c.n, c.n), np.float32)
        for s in (-1, 1):
            p = [(0.5, 0.52), (0.5 + s * 0.08, 0.36), (0.5 + s * 0.2, 0.22), (0.5 + s * 0.37, 0.13), (0.5 + s * 0.33, 0.27),
                 (0.5 + s * 0.40, 0.36), (0.5 + s * 0.31, 0.37), (0.5 + s * 0.35, 0.48), (0.5 + s * 0.25, 0.45), (0.5 + s * 0.24, 0.56),
                 (0.5 + s * 0.15, 0.50)]
            wings = np.maximum(wings, c.mask(poly(p)))
        layer(c, wings, "bronze", 0.016, profile="ridge")
        bones = np.zeros((c.n, c.n), np.float32)
        img = Image.new("L", (c.n, c.n), 0)
        d = ImageDraw.Draw(img)
        for s in (-1, 1):
            for tip in ((0.37, 0.13), (0.40, 0.36), (0.35, 0.48)):
                d.line([(0.5 + s * 0.07) * c.n, 0.42 * c.n, (0.5 + s * tip[0]) * c.n, tip[1] * c.n], fill=255, width=int(0.012 * c.n))
        bones = np.asarray(img, np.float32) / 255.0 * wings
        layer(c, bones, "gold", 0.006, shadow=False)
        rim(c, "gold", R_IN, R_OUT, 12)
        heap = c.mask(lambda d, n: d.chord([0.2 * n, 0.52 * n, 0.8 * n, 0.98 * n], 180, 360, fill=255))
        heap = heap * (c.y < 0.79)
        rng = np.random.default_rng(7)
        bumps = np.zeros((c.n, c.n), np.float32)
        for _ in range(70):
            x, y = rng.uniform(0.22, 0.78), rng.uniform(0.57, 0.78)
            r = rng.uniform(0.022, 0.034)
            bumps = np.maximum(bumps, c.mask(circle(x, y, r)) * rng.uniform(0.5, 1.0))
        layer(c, heap, "gold", 0.03, extra_h=bevel(bumps, 0.012 * c.n) * 0.6)
        gem(c, 0.5, 0.56, 0.06, (220, 24, 28), facets=10)
    else:  # Legend: rays and a violet glow behind, gold rim, a laurel wreath, a star with an amethyst
        rays(c, (150, 90, 255), 24)
        field(c, R_IN, (40, 14, 66), 61, glow=(120, 60, 200))
        rim(c, "gold", R_IN, R_OUT, 16)
        leaves = np.zeros((c.n, c.n), np.float32)
        stem = Image.new("L", (c.n, c.n), 0)
        ds = ImageDraw.Draw(stem)
        for side in (-1, 1):
            pts = []
            for i in range(10):
                th = math.radians(102 + i * 14.5)
                rr = 0.30 + (0.022 if i % 2 else -0.022)
                cx, cy = 0.5 + (math.cos(th) if side < 0 else -math.cos(th)) * rr, 0.5 + math.sin(th) * rr
                tx, ty = -math.sin(th), math.cos(th)  # towards the top along the wreath (left side)
                if side > 0:
                    tx = -tx
                tilt = math.radians(28 if i % 2 else -28) * (1 if side < 0 else -1)
                dx, dy = tx * math.cos(tilt) - ty * math.sin(tilt), tx * math.sin(tilt) + ty * math.cos(tilt)
                L, W = 0.048 - i * 0.0012, 0.021
                leaf = []
                for k in range(24):
                    t = k / 24 * 2 * math.pi
                    a, b = math.cos(t) * L, math.sin(t) * W * (1 - 0.45 * math.cos(t) ** 2)
                    leaf.append((cx + dx * a - dy * b + dx * L * 0.6, cy + dy * a + dx * b + dy * L * 0.6))
                leaves = np.maximum(leaves, c.mask(poly(leaf)))
                pts.append((0.5 + (math.cos(th) * 0.3 if side < 0 else -math.cos(th) * 0.3), 0.5 + math.sin(th) * 0.3))
            ds.line([(x * c.n, y * c.n) for x, y in pts], fill=255, width=int(0.008 * c.n), joint="curve")
        layer(c, np.asarray(stem, np.float32) / 255.0, "gold", 0.004)
        layer(c, leaves, "gold", 0.008, profile="ridge")
        layer(c, c.mask(poly(star(0.5, 0.48, 0.09, 0.22, 5))), "pale", 0.03, profile="ridge", strength=1.2)
        gem(c, 0.5, 0.49, 0.05, (160, 70, 255), facets=10)
    return c.image(size)


def hammered(c, cx, cy, r, seed):
    rng = np.random.default_rng(seed)
    ph = rng.uniform(0, 6.28, 3)
    pts = []
    for k in range(96):
        a = k * 2 * math.pi / 96
        rr = r * (1 + 0.018 * math.sin(3 * a + ph[0]) + 0.012 * math.sin(7 * a + ph[1]) + 0.008 * math.sin(13 * a + ph[2]))
        pts.append((cx + math.cos(a) * rr, cy + math.sin(a) * rr))
    return c.mask(poly(pts))


def struck_coin(c, cx, cy, r, seed, stamp=True):
    m = hammered(c, cx, cy, r, seed)
    c.shadow(m, 0.01, 0.016, 0.012, 0.75)
    d = np.sqrt((c.x - cx) ** 2 + (c.y - cy) ** 2) / r
    h = bevel(m, r * 0.16 * c.n) - 0.32 * np.clip((0.8 - d) / 0.04, 0, 1) * m
    beads = np.zeros((c.n, c.n), np.float32)
    for k in range(28):
        a = k * 2 * math.pi / 28
        beads = np.maximum(beads, c.mask(circle(cx + math.cos(a) * r * 0.87, cy + math.sin(a) * r * 0.87, r * 0.035)))
    h = h + bevel(beads, r * 0.03 * c.n) * 0.5
    if stamp:
        sk, holes = skull_mask(c, cx, cy - r * 0.05, r * 0.95)
        h = h + bevel(sk, r * 0.05 * c.n) * 1.1 - ndimage.gaussian_filter(holes, 1.5) * 0.9
    h = h + noise(c, 0.003, seed) * 0.08 * m
    c.over(metal(c, h, "gold", 1.2), m)


def coin(size):
    c = Canvas(size)
    struck_coin(c, 0.37, 0.38, 0.30, 5, stamp=False)
    struck_coin(c, 0.56, 0.57, 0.38, 6)
    return c.image(size)


def chest(size):
    c = Canvas(size)
    n = c.n
    # spilled coins at the foot
    for (x, y, r) in ((0.15, 0.88, 0.055), (0.84, 0.9, 0.05), (0.75, 0.93, 0.045)):
        coin_shape(c, x, y, r, "gold")
    # the box, a little narrower at the back (seen from slightly above)
    box = c.mask(poly([(0.12, 0.50), (0.88, 0.50), (0.86, 0.90), (0.14, 0.90)]))
    planks = 0.18 * (np.abs(np.sin((c.y - 0.5) * math.pi / 0.1)) ** 0.3) * box
    layer(c, box, "wood", 0.025, extra_h=planks + noise(c, 0.006, 9) * 0.08 + np.sin(c.x * 90 + noise(c, 0.02, 4) * 6) * 0.02)
    # the gap under the lid: dark inside, heaped coins, golden glow
    gap = c.mask(poly([(0.13, 0.50), (0.87, 0.50), (0.84, 0.40), (0.16, 0.40)]))
    c.over(np.zeros_like(c.rgb) + np.array([30, 16, 6], np.float32), gap)
    rng = np.random.default_rng(3)
    for _ in range(18):
        coin_shape(c, rng.uniform(0.2, 0.8), rng.uniform(0.43, 0.51), rng.uniform(0.035, 0.05), "gold")
    c.add(np.zeros_like(c.rgb) + np.array([255, 190, 70], np.float32), ndimage.gaussian_filter(gap, 0.05 * n) * 0.8)
    # the lid, domed and raised
    lid = c.mask(lambda d, n: d.chord([0.10 * n, 0.08 * n, 0.90 * n, 0.66 * n], 180, 360, fill=255)) * (c.y < 0.40)
    lid = np.maximum(lid, c.mask(poly([(0.10, 0.37), (0.90, 0.37), (0.90, 0.41), (0.10, 0.41)])))
    staves = 0.15 * (np.abs(np.sin((c.x - 0.1) * math.pi / 0.1)) ** 0.3) * lid
    layer(c, lid, "wood", 0.03, extra_h=staves + noise(c, 0.006, 10) * 0.08)
    # gold bands, corner guards, rivets, the lock plate with a keyhole
    bands = np.zeros((c.n, c.n), np.float32)
    for x in (0.26, 0.74):
        bands = np.maximum(bands, c.mask(lambda d, n, x=x: d.polygon([((x - 0.035) * n, 0.5 * n), ((x + 0.035) * n, 0.5 * n),
                                                                       ((x + 0.034) * n, 0.9 * n), ((x - 0.034) * n, 0.9 * n)], fill=255)))
        bands = np.maximum(bands, lid * (np.abs(c.x - x) < 0.035))
    for (x0, y0, x1, y1) in ((0.12, 0.50, 0.88, 0.54), (0.13, 0.86, 0.87, 0.90), (0.10, 0.37, 0.90, 0.41)):
        bands = np.maximum(bands, c.mask(lambda d, n, b=(x0, y0, x1, y1): d.rectangle([b[0] * n, b[1] * n, b[2] * n, b[3] * n], fill=255)))
    for (x, y) in ((0.12, 0.50), (0.88, 0.50), (0.14, 0.90), (0.86, 0.90)):
        bands = np.maximum(bands, c.mask(poly([(x - 0.05, y - 0.05), (x + 0.05, y - 0.05), (x + 0.05, y + 0.05), (x - 0.05, y + 0.05)])) * box)
    layer(c, bands, "gold", 0.01)
    rv = np.zeros((c.n, c.n), np.float32)
    for x in (0.26, 0.74):
        for y in (0.6, 0.7, 0.8, 0.26, 0.32):
            rv = np.maximum(rv, c.mask(circle(x, y, 0.011)))
    layer(c, rv, "pale", 0.01, shadow=False, strength=1.5)
    plate = c.mask(poly([(0.42, 0.50), (0.58, 0.50), (0.58, 0.64), (0.5, 0.70), (0.42, 0.64)]))
    layer(c, plate, "gold", 0.018)
    sk, holes = skull_mask(c, 0.5, 0.585, 0.09)
    layer(c, sk, "pale", 0.008, shadow=False)
    c.over(np.zeros_like(c.rgb) + 8, holes)
    return c.image(size)


NAMES = ["rank0", "rank1", "rank2", "rank3", "rank4", "rank5", "coin", "chest"]
PAINTED_UI = {
    "slab": (0, 960, 768, 288),
    "tag_gold": (0, 1248, 384, 64), "tag_steel": (384, 1248, 384, 64),
    "rule": (0, 1312, 384, 40), "trough": (384, 1312, 384, 48),
    "fill": (0, 1360, 384, 40), "ember": (384, 1360, 384, 32),
    "rays": (768, 960, 384, 288), "glow": (768, 1248, 384, 192),
}


def piece(name, size):
    if name.startswith("rank"):
        return emblem(int(name[4:]), size)
    return coin(size) if name == "coin" else chest(size)


def bases(folder, size=1024):
    """The drawn pieces at `size` (supersampled 2x) as RGBA PNGs: the guides for the painted pass (make_gold_art_sd.py)."""
    global SS
    SS = 2
    folder.mkdir(parents=True, exist_ok=True)
    for n in NAMES:
        piece(n, size).save(folder / f"{n}.png")
        print("base", n, flush=True)


def painted_atlas(folder):
    atlas = Image.new("RGBA", (1152, 1440))
    icons = [(384 * (r % 3), 384 * (r // 3), 384, 384) for r in range(6)]
    icons += [(0, 768, 192, 192), (192, 768, 192, 192)]
    for name, (x, y, w, h) in dict(zip(NAMES, icons, strict=True), **PAINTED_UI).items():
        with Image.open(folder / f"{name}.png") as src:
            if src.size != (w, h):
                raise ValueError(f"{name}: expected {w}x{h}, found {src.size}")
            image = src.convert("RGBA")
        if image.getchannel("A").getextrema()[0] != 0:
            raise ValueError(f"{name}: transparent padding required")
        atlas.paste(image, (x, y))
        if name in NAMES:
            small = image.resize((96, 96), Image.Resampling.LANCZOS)
            rgb = small.convert("RGB")
            mask = small.getchannel("A")
            sharp = rgb.filter(ImageFilter.UnsharpMask(radius=0.85, percent=90, threshold=2))
            result = Image.composite(sharp, rgb, mask)
            result.putalpha(mask)
            atlas.paste(result, (384 + NAMES.index(name) * 96, 768))
    return atlas


def main():
    if "--bases" in sys.argv:
        bases(Path(sys.argv[sys.argv.index("--bases") + 1]))
        return
    out = Path(sys.argv[1]) if len(sys.argv) > 1 and not sys.argv[1].startswith("--") else ROOT / "assets/ui/gold_art.webp"
    preview = None
    if "--preview" in sys.argv:
        preview = Path(sys.argv[sys.argv.index("--preview") + 1])
    if "--painted" in sys.argv:
        atlas = painted_atlas(Path(sys.argv[sys.argv.index("--painted") + 1]))
    else:
        atlas = Image.new("RGBA", (1152, 960))
        for r in range(6):
            atlas.alpha_composite(emblem(r, 384), (384 * (r % 3), 384 * (r // 3)))
            atlas.alpha_composite(emblem(r, 96), (384 + 96 * r, 768))
            print("emblem", r, flush=True)
        atlas.alpha_composite(coin(192), (0, 768))
        atlas.alpha_composite(chest(192), (192, 768))
        atlas.alpha_composite(coin(96), (960, 768))
        atlas.alpha_composite(chest(96), (1056, 768))
    out.parent.mkdir(parents=True, exist_ok=True)
    atlas.save(out, "WEBP", lossless=True, quality=100, method=6, exact=False)
    print(out, out.stat().st_size, "bytes")
    if preview:
        bg = Image.new("RGBA", atlas.size, (22, 16, 20, 255))
        bg.alpha_composite(atlas)
        bg.convert("RGB").save(preview)


if __name__ == "__main__":
    main()
