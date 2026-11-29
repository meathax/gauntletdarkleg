#!/usr/bin/env python3
"""Procedural generator for the project's own special-effects atlases.

Writes (deterministically, from code only -- no downloads, no source art, no AI models):
  assets/fx/particles.png   2048x2048 RGBA, premultiplied greyscale luminance shapes
  assets/fx/decals.png      2048x2048 RGBA, channel-packed decal masks (see DECAL CHANNELS)
  assets/fx/atlas.json      every cell: name, uv rect, frames, blend, emissive, tint source

Style target: the 1999 arcade effect art -- hand-painted, bold blob silhouettes, white-hot
core fading to a coloured rim, mottled/grainy interiors, posterised value steps, no
photographic smoke.  All shapes are luminance + alpha so the renderer can gradient-map them
with palettes extracted from the player's own disk at run time.

PARTICLE CHANNELS (particles.png): premultiplied. rgb = lum*alpha (r=g=b except the few
  cells flagged "intrinsic_colour"), a = coverage.  Recover lum = rgb/a.  Intended use:
  colour = ramp(lum) where ramp goes black -> rim(dark) -> rim -> core -> white.
DECAL CHANNELS (decals.png): straight (not premultiplied) packed masks.
  R = shade (albedo luminance multiplier: 0 = soot black, 1 = bright),
  G = emissive mask (0..1, added as tint*G*intensity, ignores lighting),
  B = tint mask (1 = take palette colour, 0 = neutral grey/black e.g. toon outline),
  A = coverage.

Usage: python tools/fx/make_atlases.py [--out assets/fx] [--preview build/agent_fxart/previews]
"""
from __future__ import annotations

import argparse
import json
import math
import os
import zlib

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

SS = 2  # supersampling factor for every cell
ATLAS = 2048


# --------------------------------------------------------------------------- helpers
def rng_for(name: str) -> np.random.RandomState:
    return np.random.RandomState(zlib.crc32(name.encode()) & 0x7FFFFFFF)


def grid(w, h):
    """Coordinates in [-1,1] (x right, y down) for a w x h supersampled canvas."""
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    x = (xs + 0.5) / w * 2 - 1
    y = (ys + 0.5) / h * 2 - 1
    return x * (w / max(w, h)), y * (h / max(w, h))


def value_noise(rng, w, h, cells):
    """Smooth value noise in [0,1] with roughly `cells` features across the larger side."""
    gw = max(2, int(cells * w / max(w, h)) + 3)
    gh = max(2, int(cells * h / max(w, h)) + 3)
    g = rng.rand(gh, gw).astype(np.float32)
    z = ndimage.zoom(g, (h / (gh - 2), w / (gw - 2)), order=3, mode="wrap")
    return np.clip(z[:h, :w], 0, 1)


def fbm(rng, w, h, base=4, octaves=4, gain=0.5):
    acc = np.zeros((h, w), np.float32)
    amp, tot, f = 1.0, 0.0, base
    for _ in range(octaves):
        acc += amp * value_noise(rng, w, h, f)
        tot += amp
        amp *= gain
        f *= 2
    return acc / tot


def sstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def posterize(v, levels=10, soft=0.35):
    """Painted value steps: quantise then blend back a little so steps are visible but soft."""
    q = np.round(v * levels) / levels
    return np.clip(q * (1 - soft) + v * soft, 0, 1)


def grain(rng, v, amt=0.05):
    n = rng.rand(*v.shape).astype(np.float32) - 0.5
    n = ndimage.gaussian_filter(n, 0.7) * 2.2
    return np.clip(v + n * amt, 0, 1)


def paint(rng, lum, alpha, levels=9, grain_amt=0.05, soft=0.0):
    lum = grain(rng, posterize(lum, levels), grain_amt)
    alpha = np.clip(alpha, 0, 1)
    if soft > 0:  # airbrushed rim like the 1999 art: blurred copy under the bold body
        b = ndimage.gaussian_filter(alpha, soft * alpha.shape[1])
        alpha = np.maximum(alpha * 0.75 + b * 0.25, b)
    return lum, alpha


def mottle(rng, w, h, base=12, levels=5):
    """Cellular bright/dark speckle seen inside every original fire/puff texture."""
    n = fbm(rng, w, h, base, 3, 0.55)
    n = (n - n.mean()) / (n.std() + 1e-6) * 0.18 + 0.5
    return posterize(np.clip(n, 0, 1), levels, 0.25)


def polar(x, y):
    return np.sqrt(x * x + y * y), np.arctan2(y, x)


def angular_noise(rng, theta, k=6, amp=0.25, octaves=3):
    """Periodic noise in angle (seamless around the circle)."""
    out = np.zeros_like(theta)
    a = amp
    for o in range(octaves):
        kk = k * (2 ** o)
        ph = rng.rand(kk) * 2 * math.pi
        co = rng.randn(kk) / math.sqrt(kk)
        for i in range(kk):
            out += a * co[i] * np.cos((i + 1) * theta + ph[i]) * (1.0 / (i + 1) ** 0.5)
        a *= 0.5
    return out


def seg_dist(x, y, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    L = dx * dx + dy * dy + 1e-12
    t = np.clip(((x - ax) * dx + (y - ay) * dy) / L, 0, 1)
    px, py = ax + t * dx - x, ay + t * dy - y
    return np.sqrt(px * px + py * py), t


def polyline_dist(x, y, pts, widths=None):
    """Distance to a polyline; optional per-vertex width gives normalised distance d/w."""
    best = np.full(x.shape, 1e9, np.float32)
    for i in range(len(pts) - 1):
        d, t = seg_dist(x, y, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1])
        if widths is not None:
            w = widths[i] * (1 - t) + widths[i + 1] * t
            d = d / np.maximum(w, 1e-4)
        best = np.minimum(best, d)
    return best


def poly_mask(w, h, pts, scale=1.0):
    """Antialiased-ish polygon fill via PIL on the supersampled canvas; pts in [-1,1]."""
    im = Image.new("L", (w, h), 0)
    s = max(w, h) / 2
    ImageDraw.Draw(im).polygon([(w / 2 + p[0] * s * scale, h / 2 + p[1] * s * scale) for p in pts], fill=255)
    return np.asarray(im, np.float32) / 255.0


def hot_blob(rng, w, h, radius=0.6, wob=0.22, k=5, core=0.35, halo=0.35, mott=0.35, cx=0.0, cy=0.0):
    """The signature arcade glob: bold wobbly silhouette, white core, mottled rim, faint halo."""
    x, y = grid(w, h)
    r, th = polar(x - cx, y - cy)
    rr = radius * (1 + angular_noise(rng, th, k, wob))
    d = r / np.maximum(rr, 1e-3)
    n = fbm(rng, w, h, 5, 4)
    body = sstep(1.0, 0.82, d + (n - 0.5) * 0.25)
    glow = np.exp(-(d ** 2) * 1.6) * halo
    mt = mottle(rng, w, h, 10)
    lum = np.clip(1.0 - d * (1 - core) * 1.25 - (n - 0.5) * mott * d + (mt - 0.5) * 1.1 * (0.35 + d), 0, 1)
    lum = np.clip(lum + np.exp(-(d / 0.3) ** 2) * 0.45, 0, 1)
    alpha = np.maximum(body, glow)
    return lum, alpha


# --------------------------------------------------------------------------- particle cells
def p_ember(rng, w, h, i):
    lum, a = hot_blob(rng, w, h, radius=0.46 + 0.06 * (i % 2), wob=0.3, k=4 + i, halo=0.55)
    return paint(rng, lum, a, soft=0.03)


def p_spark_streak(rng, w, h, i):
    x, y = grid(w, h)
    # tapered comet along +x: head at x=0.75, tail to -0.9
    t = np.clip((x + 0.9) / 1.65, 0, 1)
    half = 0.02 + 0.10 * t ** 1.6 * (0.7 + 0.3 * i)
    wav = (fbm(rng, w, h, 3, 2) - 0.5) * 0.04 * (1 - t)
    d = np.abs(y - wav) / half
    inside = (x > -0.9) & (x < 0.78)
    body = np.where(inside, sstep(1.0, 0.5, d), 0) * sstep(0.0, 0.25, t)
    head = np.exp(-(((x - 0.72) / 0.12) ** 2 + (y / 0.1) ** 2))
    a = np.maximum(body, head) + np.exp(-(d ** 2) * 0.5) * 0.2 * inside * t
    lum = np.clip(0.35 + 0.65 * t ** 1.5 + head * 0.5 - d * 0.25, 0, 1)
    return paint(rng, lum, a)


def flame_field(rng, w, h, phase=0.0, height=1.0, spread=1.0, tongues=3, seedn=None):
    x, y = grid(w, h)
    yy = (y + 0.85) / 1.75  # 0 top .. 1 bottom
    up = 1 - yy  # 0 base .. 1 tip
    n1 = fbm(seedn if seedn is not None else rng, w, h * 2, 3, 4)
    off = int((phase % 1.0) * h)
    n1 = np.roll(n1, -off, axis=0)[:h]
    # tongue envelope: width shrinks toward tip, wavy centreline
    cl = 0.12 * np.sin(up * 6.0 + phase * 6.283 * 2) * up
    width = spread * (0.48 * np.maximum(1 - up / height, 0) ** 0.8) * (1 + 0.15 * np.cos(x * tongues * 3.1 + phase * 6.283))
    width = np.where(up < height, width, 0)
    d = np.where(width > 0.01, np.abs(x - cl) / np.maximum(width, 1e-3), 99.0)
    src = seedn if seedn is not None else rng
    hf = fbm(src, w, h, 14, 2)
    f = 1.0 - d - (n1 - 0.5) * 1.4 * (0.3 + up) - (hf - 0.5) * 0.35
    f = f * sstep(-0.02, 0.06, yy) * sstep(1.0, 0.92, yy)
    a = sstep(0.0, 0.22, f)
    mt = mottle(src, w, h, 14)
    lum = np.clip(f * 1.2 + (1 - up) * 0.3 + (mt - 0.5) * 0.9, 0, 1)
    return lum, a


def p_flame_lick(rng, w, h, i):
    lum, a = flame_field(rng, w, h, phase=0.17 * i, height=0.95 - 0.08 * (i % 2), spread=0.8 + 0.12 * i)
    return paint(rng, lum, a, soft=0.025)


def cloud(rng, w, h, n=6, spread=0.45, size=0.32, light=(-0.6, -0.7), base=0.6, edge=0.1, cx=0, cy=0):
    x, y = grid(w, h)
    f = np.zeros_like(x)
    shade = np.zeros_like(x)
    pts = []
    for k in range(n):
        ang = rng.rand() * 2 * math.pi
        rad = spread * math.sqrt(rng.rand()) if k else 0
        px, py = cx + rad * math.cos(ang), cy + rad * math.sin(ang) * 0.8
        s = size * (0.7 + 0.5 * rng.rand()) * (1.15 if k == 0 else 1)
        pts.append((px, py, s))
    for px, py, s in pts:
        d = np.sqrt((x - px) ** 2 + (y - py) ** 2) / s
        b = np.clip(1 - d * d, 0, 1)
        f = np.maximum(f, b)
        # per-lobe lighting: brighter toward the light direction
        nz = np.sqrt(np.clip(1 - d * d, 0, 1))
        lit = np.clip(((x - px) / s * light[0] + (y - py) / s * light[1]) * 0.6 + nz * 0.7, 0, 1)
        shade = np.where(b >= f - 1e-6, lit, shade)
    n1 = fbm(rng, w, h, 6, 4)
    mt = mottle(rng, w, h, 11)
    a = sstep(edge, edge + 0.4, f + (n1 - 0.5) * 0.45)
    lum = np.clip(base * 0.7 + shade * 0.3 + (n1 - 0.5) * 0.35 + (mt - 0.5) * 0.9 + f * 0.15, 0, 1)
    return lum, a, f


def p_smoke(rng, w, h, i):
    lum, a, f = cloud(rng, w, h, n=5 + i, spread=0.42, size=0.34, base=0.55)
    a = a * (0.6 + 0.4 * sstep(0.0, 0.6, f))  # painted soft body, still a bold outline
    return paint(rng, lum, a, levels=7, grain_amt=0.06, soft=0.04)


def p_ice(rng, w, h, i):
    x, y = grid(w, h)
    lum = np.zeros_like(x)
    a = np.zeros_like(x)
    shards = [1, 2, 3, 5][i]
    for k in range(shards):
        ang = -math.pi / 2 + (k - (shards - 1) / 2) * 0.55 + rng.randn() * 0.08
        L = (0.85 if k == shards // 2 else 0.55 + 0.2 * rng.rand()) * (0.95 if shards > 1 else 1)
        W = 0.16 + 0.06 * rng.rand()
        ox, oy = (0, 0.55) if shards > 1 else (0, 0.0)
        if shards == 1:
            ox, oy, L = 0, 0.8, 1.6
        ux, uy = math.cos(ang), math.sin(ang)
        vx, vy = -uy, ux
        u = (x - ox) * ux + (y - oy) * uy
        v = (x - ox) * vx + (y - oy) * vy
        prof = np.where(u < L * 0.25, u / (L * 0.25), (L - u) / (L * 0.75))
        hw = W * np.clip(prof, 0, 1)
        m = (np.abs(v) < hw) & (u > 0) & (u < L)
        facet = np.where(v > 0, 0.95, 0.55) - 0.25 * u / L
        edge = np.exp(-((np.abs(v) - hw) / 0.015) ** 2) * m
        ridge = np.exp(-(v / 0.012) ** 2) * m
        mm = sstep(0, 0.02, hw - np.abs(v)) * (u > 0) * (u < L)
        newl = np.clip(facet + edge * 0.5 + ridge * 0.6, 0, 1)
        lum = np.where(mm > a, newl, lum)
        a = np.maximum(a, mm)
    g = ndimage.gaussian_filter(a, w * 0.02)
    a = np.maximum(a, g * 0.35)
    return paint(rng, lum, a, levels=8, grain_amt=0.03)


def p_feather(rng, w, h, i):
    x, y = grid(w, h)
    # rotate slightly
    ang = 0.5 + i * 0.5
    c, s = math.cos(ang), math.sin(ang)
    u = x * c - y * s
    v = x * s + y * c
    t = (u + 0.85) / 1.7
    bend = 0.12 * (t - 0.5) ** 2 * (1 if i == 0 else -1)
    vv = v - bend
    width = 0.34 * np.maximum(np.sin(np.clip(t, 0, 1) * math.pi), 0) ** 0.7 * (1 - 0.3 * t)
    notch = (fbm(rng, w, h, 8, 2) - 0.5) * 0.12
    side_cut = np.sin(t * 40 + np.sign(vv) * 2) * 0.0
    m = sstep(0.02, 0.0, np.abs(vv) - width - notch + side_cut) * (t > 0.08) * (t < 0.99)
    barbs = 0.5 + 0.5 * np.cos((t * 1.0 - np.abs(vv) * 0.9) * 90)
    quill = np.exp(-(vv / 0.018) ** 2) * (t > 0.0) * (t < 0.98)
    stem = np.exp(-(vv / 0.02) ** 2) * (t > -0.02) * (t < 0.1)
    lum = 0.7 + 0.2 * barbs - 0.25 * (np.abs(vv) / np.maximum(width, 1e-3)) + 0.3 * quill
    a = np.maximum(m * (0.8 + 0.2 * barbs), np.maximum(quill, stem))
    return paint(rng, np.clip(lum, 0, 1), a, levels=10, grain_amt=0.04)


def p_mote(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    if i == 0:  # light mote
        a = np.exp(-(r / 0.22) ** 2) + np.exp(-(r / 0.5) ** 2) * 0.25
        lum = np.clip(np.exp(-(r / 0.14) ** 2) + 0.4, 0, 1)
    else:  # star twinkle, 4 rays + small diagonals
        rays = np.exp(-np.abs(x) / 0.025) * np.exp(-np.abs(y) / 0.55) + np.exp(-np.abs(y) / 0.025) * np.exp(-np.abs(x) / 0.55)
        dg = (np.exp(-np.abs(x - y) / 0.02) + np.exp(-np.abs(x + y) / 0.02)) * np.exp(-r / 0.22) * 0.6
        core = np.exp(-(r / 0.12) ** 2)
        a = np.clip(rays + dg + core + np.exp(-(r / 0.4) ** 2) * 0.2, 0, 1)
        lum = np.clip(0.55 + core + rays * 0.5, 0, 1)
    return paint(rng, lum, np.clip(a, 0, 1), levels=12, grain_amt=0.02)


RUNE_NODES = [(-0.5, -0.6), (0, -0.6), (0.5, -0.6), (-0.5, 0), (0, 0), (0.5, 0), (-0.5, 0.6), (0, 0.6), (0.5, 0.6)]


def rune_strokes(rng, n=4):
    # spine + random strokes between grid nodes, always connected to the spine
    strokes = [(1, 7)] if rng.rand() < 0.6 else [(0, 6)]
    used = {strokes[0][0], strokes[0][1], 4 if strokes[0] == (1, 7) else 3}
    while len(strokes) < n:
        a = rng.choice(sorted(used))
        b = rng.randint(0, 9)
        if b == a or (a, b) in strokes or (b, a) in strokes:
            continue
        strokes.append((a, b))
        used.add(b)
    return strokes


def rune_field(x, y, strokes, scale=1.0, cx=0.0, cy=0.0, rot=0.0, width=0.07):
    c, s = math.cos(rot), math.sin(rot)
    best = np.full(x.shape, 1e9, np.float32)
    for a, b in strokes:
        ax, ay = RUNE_NODES[a]
        bx, by = RUNE_NODES[b]
        pa = (cx + (ax * c - ay * s) * scale, cy + (ax * s + ay * c) * scale)
        pb = (cx + (bx * c - by * s) * scale, cy + (bx * s + by * c) * scale)
        d, _ = seg_dist(x, y, pa[0], pa[1], pb[0], pb[1])
        best = np.minimum(best, d)
    return best / (width * scale)


def p_glyph(rng, w, h, i):
    x, y = grid(w, h)
    d = rune_field(x, y, rune_strokes(rng, 3 + i % 3), scale=1.1)
    n = fbm(rng, w, h, 6, 3)
    core = sstep(1.0, 0.6, d + (n - 0.5) * 0.4)
    glow = np.exp(-(d / 3.0) ** 2) * 0.45
    lum = np.clip(core * 0.7 + 0.3 + np.exp(-(d / 0.5) ** 2) * 0.3, 0, 1)
    return paint(rng, lum, np.maximum(core, glow), levels=10, grain_amt=0.03)


def leaf_shape(x, y, rot, length=0.85, wide=0.36, tip=0.8):
    c, s = math.cos(rot), math.sin(rot)
    u = x * c - y * s
    v = x * s + y * c
    t = (u + length) / (2 * length)
    width = wide * np.maximum(np.sin(np.clip(t, 0, 1) * math.pi), 0) ** tip * (1 - 0.25 * t)
    return u, v, t, width


def p_leaf(rng, w, h, i):
    x, y = grid(w, h)
    u, v, t, width = leaf_shape(x, y, 0.7 + i * 0.6, wide=0.33 + 0.05 * i)
    serr = 0.02 * np.abs(np.sin(t * 30)) if i == 1 else 0
    m = sstep(0.015, 0.0, np.abs(v) - width + serr) * (t > 0) * (t < 1)
    stem = np.exp(-(v / 0.02) ** 2) * (t > -0.12) * (t < 0.05)
    rib = np.exp(-(v / 0.018) ** 2)
    vein = np.exp(-(np.abs(np.sin((t * 1.0 - np.abs(v) * 0.75) * 28)) / 0.18) ** 2) * (np.abs(v) < width * 0.85)
    n = fbm(rng, w, h, 6, 4)
    lum = 0.55 + 0.25 * n - 0.18 * np.abs(v) / np.maximum(width, 1e-3) + 0.25 * rib + 0.12 * vein
    lum = np.clip(lum - 0.15 * (v < 0), 0, 1)  # two-tone halves, painted
    a = np.maximum(m, stem)
    lum, a = paint(rng, lum, a, levels=9, grain_amt=0.04)
    if i == 2:  # intrinsic-colour variant: green blade, yellow-green veins
        col = np.stack([0.25 + 0.35 * lum, 0.45 + 0.5 * lum, 0.12 + 0.18 * lum], -1)
        col += np.stack([rib + vein * 0.6] * 3, -1) * np.array([0.35, 0.3, 0.05])
        return np.clip(col, 0, 1), a
    return lum, a


def p_petal(rng, w, h, i):
    x, y = grid(w, h)
    rot = -math.pi / 2 + i * 0.6
    u, v, t, width = leaf_shape(x, y, rot, length=0.8, wide=0.42, tip=0.55)
    notch = 0.18 * np.exp(-(v / 0.08) ** 2) * (t > 0.85)
    m = sstep(0.015, 0.0, np.abs(v) - width) * (t > 0) * (t < 1 - notch)
    n = fbm(rng, w, h, 5, 3)
    lum = 0.45 + 0.5 * t + 0.15 * (n - 0.5) - 0.15 * (np.abs(v) / np.maximum(width, 1e-3)) ** 2
    streak = 0.08 * np.cos(v * 60) * t
    return paint(rng, np.clip(lum + streak, 0, 1), m, levels=9, grain_amt=0.03)


def p_pollen(rng, w, h, i):
    x, y = grid(w, h)
    lum = np.zeros_like(x)
    a = np.zeros_like(x)
    if i == 0:
        for k in range(9):
            px, py = rng.randn() * 0.35, rng.randn() * 0.35
            s = 0.07 + 0.08 * rng.rand()
            d = np.sqrt((x - px) ** 2 + (y - py) ** 2) / s
            b = np.exp(-d * d * 1.5)
            a = np.maximum(a, b)
            lum = np.maximum(lum, np.clip(1.1 - d * 0.6, 0, 1) * b)
        lum = lum / np.maximum(a, 1e-3)
    else:  # spiky pollen grain
        r, th = polar(x, y)
        spikes = 0.06 * np.maximum(np.cos(th * 14), 0) ** 6
        rr = 0.38 + spikes + angular_noise(rng, th, 4, 0.03)
        d = r / rr
        a = sstep(1.0, 0.9, d) + np.exp(-(d ** 2) * 2) * 0.25
        dots = fbm(rng, w, h, 18, 1)
        lum = np.clip(1.0 - d * 0.5 - (dots > 0.6) * 0.25, 0, 1)
    return paint(rng, lum, np.clip(a, 0, 1), levels=10, grain_amt=0.04)


def convex_poly(rng, n, r=0.75, jitter=0.25, squash=1.0):
    angs = (np.arange(n) + rng.rand(n) * 0.6) / n * 2 * math.pi + rng.rand() * 6.283
    return [(math.cos(a) * r * (1 - jitter * rng.rand()), math.sin(a) * r * squash * (1 - jitter * rng.rand())) for a in angs]


def p_rock(rng, w, h, i):
    x, y = grid(w, h)
    pts = convex_poly(rng, 6 + i, 0.7, 0.35, 0.75 + 0.1 * i)
    m = poly_mask(w, h, pts)
    # facet shading: nearest edge normal vs light (top-left)
    cx = sum(p[0] for p in pts) / len(pts)
    cy = sum(p[1] for p in pts) / len(pts)
    shade = np.full(x.shape, 0.55, np.float32)
    bestd = np.full(x.shape, 1e9, np.float32)
    for k in range(len(pts)):
        ax, ay = pts[k]
        bx, by = pts[(k + 1) % len(pts)]
        d, _ = seg_dist(x, y, ax, ay, bx, by)
        mx, my = (ax + bx) / 2 - cx, (ay + by) / 2 - cy
        L = math.hypot(mx, my) + 1e-6
        val = 0.55 + 0.4 * (-(mx / L) * 0.7 - (my / L) * 0.7)
        sel = d < bestd
        shade = np.where(sel, val, shade)
        bestd = np.where(sel, d, bestd)
    top = sstep(0.18, 0.05, bestd)  # inner flat top face
    lum = np.where(top < 0.5, 0.62, shade) * 0.85
    n = fbm(rng, w, h, 10, 4)
    lum = np.clip(lum + (n - 0.5) * 0.35, 0, 1)
    m = ndimage.gaussian_filter(m, 0.8)
    return paint(rng, lum, m, levels=8, grain_amt=0.08)


def drop_shape(x, y, r=0.32, cy=0.35, tail=0.9):
    # round bottom at (0,cy), tapering tail upward
    d_ball = np.sqrt(x * x + (y - cy) ** 2) / r
    t = np.clip((cy - y) / tail, 0, 1)
    hw = r * (1 - t) ** 1.6
    d_tail = np.where((y < cy) & (t < 1), np.abs(x) / np.maximum(hw, 1e-3), 9)
    return np.minimum(d_ball, d_tail)


def p_lava_drip(rng, w, h, i):
    x, y = grid(w, h)
    d = drop_shape(x + 0.03 * np.sin(y * 4) * i, y, 0.3 + 0.04 * i, 0.4, 1.1)
    n = fbm(rng, w, h, 7, 4)
    body = sstep(1.0, 0.85, d)
    crust = (n > 0.58) * 0.45
    lum = np.clip(1.0 - d * 0.55 - crust + np.exp(-((x + 0.08) ** 2 + (y - 0.3) ** 2) / 0.01) * 0.5, 0, 1)
    a = np.maximum(body, np.exp(-d * d * 0.8) * 0.3)
    return paint(rng, lum, a, levels=9, grain_amt=0.05)


def p_metal_glint(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    if i == 0:
        rays = np.exp(-np.abs(y) / 0.015) * np.exp(-np.abs(x) / 0.6) + np.exp(-np.abs(x) / 0.02) * np.exp(-np.abs(y) / 0.32)
    else:
        rot = math.pi / 8
        u = x * math.cos(rot) - y * math.sin(rot)
        v = x * math.sin(rot) + y * math.cos(rot)
        rays = sum(np.exp(-np.abs(np.sin(th - k * math.pi / 3)) * r / 0.012) * np.exp(-r / (0.55 if k % 3 == 0 else 0.28)) for k in range(3))
        rays = rays + np.exp(-np.abs(u) / 0.012) * np.exp(-np.abs(v) / 0.7) * 0.6
    core = np.exp(-(r / 0.09) ** 2)
    a = np.clip(rays + core + np.exp(-(r / 0.3) ** 2) * 0.2, 0, 1)
    lum = np.clip(0.6 + core * 0.6 + rays * 0.4, 0, 1)
    return paint(rng, lum, a, levels=12, grain_amt=0.015)


def p_steel_spark(rng, w, h, i):
    x, y = grid(w, h)
    if i == 0:
        # hard thin spark with forked tail, along +x
        pts = [(0.8, 0.0), (0.2, 0.03), (-0.3, -0.02), (-0.85, 0.05)]
        d = polyline_dist(x, y, pts)
        fork = polyline_dist(x, y, [(-0.1, 0.0), (-0.45, 0.18), (-0.7, 0.2)])
        t = np.clip((x + 0.85) / 1.65, 0, 1)
        dd = np.minimum(d / (0.012 + 0.03 * t), fork / 0.012)
        a = sstep(1.2, 0.4, dd) + np.exp(-(dd / 4) ** 2) * 0.3
        lum = np.clip(0.5 + 0.5 * t + np.exp(-((x - 0.75) ** 2 + y * y) / 0.004), 0, 1)
    else:
        # burst of tiny shard sparks
        a = np.zeros_like(x)
        lum = np.zeros_like(x)
        for k in range(9):
            ang = k / 9 * 2 * math.pi + rng.rand() * 0.4
            L0, L1 = 0.15 + 0.1 * rng.rand(), 0.55 + 0.35 * rng.rand()
            d, t = seg_dist(x, y, math.cos(ang) * L0, math.sin(ang) * L0, math.cos(ang) * L1, math.sin(ang) * L1)
            s = sstep(1.0, 0.3, d / (0.006 + 0.03 * (1 - t)))
            a = np.maximum(a, s)
            lum = np.maximum(lum, s * (1 - 0.5 * t))
        r = np.sqrt(x * x + y * y)
        core = np.exp(-(r / 0.1) ** 2)
        a = np.maximum(a, core)
        lum = np.clip(np.maximum(lum, core) + 0.3, 0, 1)
    return paint(rng, lum, np.clip(a, 0, 1), levels=12, grain_amt=0.015)


def p_spore(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    rr = 0.4 * (1 + angular_noise(rng, th, 5, 0.12))
    d = r / rr
    cil = np.exp(-np.abs(np.sin(th * 18)) * 8) * sstep(0.95, 1.05, d) * sstep(1.45, 1.1, d)
    body = sstep(1.0, 0.9, d)
    rim = np.exp(-((d - 0.85) / 0.12) ** 2)
    n = fbm(rng, w, h, 8, 3)
    lum = np.clip(0.35 + 0.65 * rim + (n - 0.5) * 0.3 + np.exp(-(d / 0.3) ** 2) * 0.35 * i, 0, 1)
    a = np.maximum(body * (0.7 + 0.3 * rim), cil * 0.8) + np.exp(-(d ** 2) * 1.2) * 0.2
    if i == 1:  # cluster of three
        lum2, a2 = lum.copy(), a.copy()
        for (ox, oy, s) in [(0.35, 0.3, 0.55), (-0.38, 0.25, 0.5)]:
            xs = (x - ox) / s
            ys = (y - oy) / s
            r2, th2 = polar(xs, ys)
            d2 = r2 / 0.4
            b2 = sstep(1.0, 0.9, d2)
            rim2 = np.exp(-((d2 - 0.85) / 0.12) ** 2)
            a2 = np.maximum(a2, b2)
            lum2 = np.where(b2 > 0.5, np.clip(0.35 + 0.65 * rim2, 0, 1), lum2)
        lum, a = lum2, a2
    return paint(rng, lum, np.clip(a, 0, 1), levels=9, grain_amt=0.04)


def p_acid_drip(rng, w, h, i):
    x, y = grid(w, h)
    d = drop_shape(x, y, 0.33 if i == 0 else 0.26, 0.35, 0.9 if i == 0 else 1.2)
    body = sstep(1.0, 0.88, d)
    lum = 0.5 + 0.25 * (1 - d)
    # bubbles
    for k in range(4 + i):
        bx, by = rng.uniform(-0.18, 0.18), rng.uniform(0.25, 0.5)
        br = 0.04 + 0.05 * rng.rand()
        bd = np.sqrt((x - bx) ** 2 + (y - by) ** 2) / br
        lum = lum - 0.25 * sstep(1.0, 0.6, bd) + 0.35 * np.exp(-((bd - 0.8) / 0.25) ** 2)
    hl = np.exp(-(((x + 0.12) / 0.06) ** 2 + ((y - 0.25) / 0.09) ** 2))
    lum = np.clip(lum + hl * 0.7, 0, 1)
    a = np.maximum(body, np.exp(-d * d) * 0.25)
    return paint(rng, lum, a, levels=9, grain_amt=0.04)


def lightning_path(rng, p0, p1, depth=6, disp=0.28):
    pts = [p0, p1]
    for lv in range(depth):
        out = [pts[0]]
        for a, b in zip(pts, pts[1:]):
            mx, my = (a[0] + b[0]) / 2, (a[1] + b[1]) / 2
            dx, dy = b[0] - a[0], b[1] - a[1]
            L = math.hypot(dx, dy)
            off = rng.randn() * disp * L
            out += [(mx - dy / L * off, my + dx / L * off), b]
        pts = out
        disp *= 0.62
    return pts


def p_arc(rng, w, h, i):
    """Branching cyan-white arc segment; main bolt runs left edge -> right edge at mid height so
    segments can be chained along a ribbon (u = along bolt)."""
    x, y = grid(w, h)
    main = lightning_path(rng, (-1.0, 0.0), (1.0, 0.0), 6, 0.22 + 0.04 * (i % 3))
    paths = [(main, 1.0)]
    nb = 2 + i % 3
    for k in range(nb):
        j = rng.randint(8, len(main) - 12)
        sx, sy = main[j]
        ang = (rng.rand() - 0.5) * 1.6 + (0 if rng.rand() < 0.5 else math.pi) * 0
        ang += math.pi / 2 * (1 if rng.rand() < 0.5 else -1) * 0.6
        L = 0.35 + 0.35 * rng.rand()
        br = lightning_path(rng, (sx, sy), (sx + math.cos(ang) * L, sy + math.sin(ang) * L), 5, 0.25)
        paths.append((br, 0.55))
        if rng.rand() < 0.6:
            j2 = len(br) // 2
            tx, ty = br[j2]
            a2 = ang + (rng.rand() - 0.5) * 1.4
            br2 = lightning_path(rng, (tx, ty), (tx + math.cos(a2) * L * 0.5, ty + math.sin(a2) * L * 0.5), 4, 0.25)
            paths.append((br2, 0.35))
    core = np.zeros_like(x)
    glow = np.zeros_like(x)
    for pts, wgt in paths:
        d = polyline_dist(x, y, pts)
        core = np.maximum(core, sstep(0.026 * wgt + 0.012, 0.006, d) * wgt ** 0.3)
        glow = np.maximum(glow, np.exp(-(d / (0.075 * wgt + 0.02)) ** 1.3) * wgt ** 0.7)
    a = np.clip(np.maximum(core, glow * 0.85), 0, 1)
    lum = np.clip(core * 0.8 + glow * 0.5 + 0.12, 0, 1)
    # fade at the far vertical edges only slightly so chaining stays seamless horizontally
    return paint(rng, lum, a, levels=12, grain_amt=0.02)


def p_arc_burst(rng, w, h, i):
    """Radial branching electric burst (the original MP_ELEC star look): thick blurred strands."""
    x, y = grid(w, h)
    core = np.zeros_like(x)
    glow = np.zeros_like(x)
    arms = 5 + 2 * i
    for k in range(arms):
        ang = k / arms * 2 * math.pi + rng.randn() * 0.3
        L = 0.6 + 0.3 * rng.rand()
        pts = lightning_path(rng, (0.0, 0.0), (math.cos(ang) * L, math.sin(ang) * L), 5, 0.3)
        segs = [(pts, 1.0)]
        if rng.rand() < 0.7:
            j = len(pts) // 2 + rng.randint(-4, 4)
            a2 = ang + (0.6 if rng.rand() < 0.5 else -0.6)
            segs.append((lightning_path(rng, pts[j], (pts[j][0] + math.cos(a2) * L * 0.4, pts[j][1] + math.sin(a2) * L * 0.4), 4, 0.3), 0.6))
        for p, wg in segs:
            d = polyline_dist(x, y, p)
            core = np.maximum(core, sstep(0.03 * wg + 0.01, 0.006, d))
            glow = np.maximum(glow, np.exp(-(d / (0.08 * wg + 0.02)) ** 1.3) * wg ** 0.7)
    r = np.sqrt(x * x + y * y)
    hub = np.exp(-(r / 0.16) ** 2)
    a = np.clip(np.maximum(np.maximum(core, glow * 0.85), hub), 0, 1)
    lum = np.clip(core * 0.8 + glow * 0.5 + hub * 0.8 + 0.12, 0, 1)
    return paint(rng, lum, a, levels=12, grain_amt=0.02, soft=0.02)


def toon(rng, w, h, f, shade_mask, outline_px):
    """Flat cel fill with one shade band and a bold black outline."""
    inside = f > 0.0
    inside_f = inside.astype(np.float32)
    dist_in = ndimage.distance_transform_edt(inside)
    a = sstep(0.0, 1.5, dist_in) if False else np.clip(dist_in / 1.5, 0, 1)
    outline = dist_in < outline_px
    lum = np.where(shade_mask, 0.68, 0.97)
    lum = np.where(outline, 0.04, lum)
    # small specular tick
    return lum.astype(np.float32), np.clip(a, 0, 1) * inside_f


def p_cel_puff(rng, w, h, i):
    x, y = grid(w, h)
    f = np.full(x.shape, -1.0, np.float32)
    shade = np.zeros(x.shape, bool)
    n = [5, 7, 4][i]
    lobes = []
    for k in range(n):
        ang = k / n * 2 * math.pi + rng.rand() * 0.5
        rad = 0.38 if k else 0
        lobes.append((math.cos(ang) * rad * (1 if i != 2 else 1.2), math.sin(ang) * rad * 0.8, 0.3 + 0.08 * rng.rand()))
    lobes.append((0, 0, 0.42))
    for px, py, s in lobes:
        d = np.sqrt((x - px) ** 2 + (y - py) ** 2) / s
        f = np.maximum(f, 1 - d)
        # shade crescent on bottom-right of each lobe
        ds = np.sqrt((x - px + 0.12 * s) ** 2 + (y - py + 0.14 * s) ** 2) / s
        shade |= (d < 1) & (ds > 0.95)
    hl = np.zeros(x.shape, bool)
    for px, py, s in lobes[:2]:
        hl |= (np.sqrt((x - px + 0.4 * s) ** 2 + (y - py + 0.42 * s) ** 2) / s) < 0.18
    lum, a = toon(rng, w, h, f, shade, outline_px=w * 0.022)
    lum = np.where(hl & (lum > 0.5), 1.0, lum)
    if i == 2:  # ring puff: hollow centre
        hole = np.sqrt(x * x + y * y) < 0.2
        dist_h = ndimage.distance_transform_edt(~hole)
        a = np.where(hole, 0, a)
        lum = np.where(dist_h < w * 0.022, 0.04, lum)
    return lum, a


def star_poly(rng, n, r_out=0.9, r_in=0.45, jitter=0.25, rot=0.0):
    pts = []
    for k in range(2 * n):
        ang = rot + k * math.pi / n
        r = (r_out * (1 - jitter * rng.rand())) if k % 2 == 0 else r_in * (1 - 0.15 * rng.rand())
        pts.append((math.cos(ang) * r, math.sin(ang) * r))
    return pts


def p_comic_star(rng, w, h, i):
    pts = star_poly(rng, 12, 0.92, 0.52, 0.3)
    f = poly_mask(w, h, pts) - 0.5
    inner = poly_mask(w, h, star_poly(rng_for("cs_in"), 12, 0.6, 0.38, 0.2, 0.1)) > 0.5
    lum, a = toon(rng, w, h, f, ~inner, outline_px=w * 0.02)
    return lum, a


def p_confetti(rng, w, h, i):
    x, y = grid(w, h)
    if i == 0:  # rectangle with fold
        pts = [(-0.55, -0.3), (0.55, -0.42), (0.6, 0.3), (-0.5, 0.42)]
        m = poly_mask(w, h, pts)
        shade = (x * 0.3 + y) > 0.0
    elif i == 1:  # curled ribbon (S strip)
        t = x
        cy_ = 0.35 * np.sin(t * 3.2)
        m = ((np.abs(y - cy_) < 0.12) & (np.abs(x) < 0.85)).astype(np.float32)
        shade = np.cos(t * 3.2) < 0
    elif i == 2:  # disc seen at an angle
        m = (((x / 0.6) ** 2 + (y / 0.38) ** 2) < 1).astype(np.float32)
        shade = (x + y) > 0.3
    else:  # triangle
        m = poly_mask(w, h, [(0, -0.6), (0.6, 0.45), (-0.6, 0.45)])
        shade = x > 0.12
    m = ndimage.gaussian_filter(m.astype(np.float32), 0.8)
    lum = np.where(shade, 0.62, 0.95)
    lum = lum + 0.06 * (fbm(rng, w, h, 4, 2) - 0.5)
    return np.clip(lum, 0, 1).astype(np.float32), m


def p_ring(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    n = angular_noise(rng, th, 7, 0.06)
    if i == 0:  # shockwave: bright inner edge, soft outward trail
        R = 0.78 + n
        d = (r - R)
        inner = sstep(-0.03, 0.0, d) * sstep(0.12, 0.0, d)
        trail = sstep(-0.32, 0.0, d) * (d < 0) * 0.45
        brk = fbm(rng, w, h, 9, 3)
        a = np.clip(np.maximum(inner, trail * (0.6 + 0.6 * brk)), 0, 1)
        lum = np.clip(0.4 + 0.6 * np.exp(-((d - 0.02) / 0.05) ** 2) + (brk - 0.5) * 0.25, 0, 1)
    else:  # thin double ring
        d1 = np.abs(r - 0.82 - n * 0.5)
        d2 = np.abs(r - 0.66 - n * 0.3)
        c = np.maximum(sstep(0.035, 0.012, d1), sstep(0.022, 0.008, d2) * 0.8)
        g = np.maximum(np.exp(-d1 / 0.05), np.exp(-d2 / 0.04) * 0.7) * 0.5
        a = np.clip(np.maximum(c, g), 0, 1)
        lum = np.clip(0.35 + c * 0.7, 0, 1)
    return paint(rng, lum, a, levels=11, grain_amt=0.03)


def p_glow(rng, w, h, i):
    x, y = grid(w, h)
    r = np.sqrt(x * x + y * y)
    a = np.clip(np.exp(-(r / 0.42) ** 2) * 0.85 + np.exp(-(r / 0.62) ** 2) * 0.15, 0, 1) * sstep(1.0, 0.6, r)
    lum = np.clip(0.62 + 0.38 * np.exp(-(r / 0.3) ** 2), 0, 1)
    return grain(rng, lum, 0.01), a


def p_flame_fb(rng, w, h, f):
    """8-frame fire burst: ignite -> full lick -> split tongues -> wisps."""
    seed = rng_for("flame_fb_noise")
    t = f / 7.0
    height = [0.35, 0.6, 0.85, 0.98, 1.0, 0.95, 0.85, 0.7][f]
    spread = [0.55, 0.8, 0.95, 1.0, 0.95, 0.85, 0.7, 0.55][f]
    lum, a = flame_field(rng, w, h, phase=t * 0.9, height=height, spread=spread, seedn=seed)
    # dissipation: break the body up from the base in later frames
    brk = fbm(rng_for("flame_fb_brk"), w, h, 7, 3)
    x, y = grid(w, h)
    if f >= 4:
        k = (f - 3) / 4.0
        a = a * sstep(k * 0.55, k * 0.55 + 0.15, brk + (y + 1) * 0.05)
        lum = lum * (1 - 0.35 * k)
    if f == 0:
        lum = np.clip(lum + 0.25, 0, 1)
    return paint(rng, lum, a, soft=0.025)


def p_puff_fb(rng, w, h, f):
    """8-frame painted puff: tight hot pop -> expanding soft cloud -> breaking wisps."""
    t = f / 7.0
    r2 = rng_for("puff_fb_layout")
    size = 0.18 + 0.2 * t ** 0.6
    spread = 0.15 + 0.38 * t ** 0.7
    lum, a, fld = cloud(r2, w, h, n=7, spread=spread, size=size, base=0.42 + 0.22 * (1 - t))
    brk = fbm(rng_for("puff_fb_brk"), w, h, 6, 4)
    thr = max(0.0, (t - 0.35)) * 0.9
    a = a * sstep(thr, thr + 0.2, brk) * (1 - 0.35 * t)
    lum = np.clip(lum + (1 - t) ** 3 * 0.22, 0, 1)
    return paint(rng, lum, a, levels=7, grain_amt=0.06, soft=0.04)


# --------------------------------------------------------------------------- decal cells
# Each returns (shade R, emissive G, tintmask B, alpha A) at supersampled size.
def d_scorch(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    rr = 0.62 * (1 + angular_noise(rng, th, 6, 0.25))
    rays = np.maximum(np.cos(th * (11 + i * 4) + angular_noise(rng, th, 3, 2.0)), 0) ** 8
    d = r / rr
    n = fbm(rng, w, h, 6, 5)
    a = sstep(1.05, 0.55, d + (n - 0.5) * 0.45) + sstep(1.5, 0.9, d) * rays * 0.6
    shade = np.clip(0.05 + 0.35 * d ** 1.5 + (n - 0.5) * 0.15, 0, 1)
    em = np.zeros_like(x)
    if i == 1:  # still-hot variant: ember specks and glowing centre
        specks = (fbm(rng, w, h, 22, 2) > 0.66) * sstep(0.8, 0.2, d)
        em = np.clip(specks * 0.9 + np.exp(-(d / 0.3) ** 2) * 0.5 * (n > 0.45), 0, 1)
    tint = np.clip(em * 1.0, 0, 1)
    return shade, em, tint, np.clip(a, 0, 1)


def frost_branch(rng, x, y, acc, p, ang, L, depth, width):
    q = (p[0] + math.cos(ang) * L, p[1] + math.sin(ang) * L)
    d, _ = seg_dist(x, y, p[0], p[1], q[0], q[1])
    acc[:] = np.maximum(acc, sstep(width, width * 0.3, d))
    if depth <= 0:
        return
    nb = 3
    for k in range(1, nb + 1):
        t = k / (nb + 1)
        bp = (p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t)
        for sgn in (-1, 1):
            frost_branch(rng, x, y, acc, bp, ang + sgn * math.pi / 3, L * (1 - t) * (0.45 + 0.1 * rng.rand()), depth - 1, width * 0.7)


def d_frost(rng, w, h, i):
    x, y = grid(w, h)
    acc = np.zeros_like(x)
    rot = rng.rand()
    for k in range(6):
        frost_branch(rng, x, y, acc, (0, 0), rot + k * math.pi / 3, 0.85, 2, 0.022)
    # secondary small flakes around
    for k in range(5):
        cx, cy = rng.uniform(-0.75, 0.75), rng.uniform(-0.75, 0.75)
        for j in range(6):
            frost_branch(rng, x, y, acc, (cx, cy), j * math.pi / 3, 0.16, 1, 0.012)
    r = np.sqrt(x * x + y * y)
    frostfilm = sstep(0.95, 0.2, r) * (fbm(rng, w, h, 8, 4) * 0.5)
    a = np.clip(np.maximum(acc, frostfilm), 0, 1)
    shade = np.clip(0.7 + 0.3 * acc, 0, 1)
    em = acc * 0.25
    return shade, em, np.ones_like(x), a


def d_glyph_ring(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    ring = np.maximum(sstep(0.025, 0.012, np.abs(r - 0.9)), sstep(0.018, 0.008, np.abs(r - 0.62)))
    ring = np.maximum(ring, sstep(0.012, 0.005, np.abs(r - 0.82)))
    runes = np.full(x.shape, 1e9, np.float32)
    nr = 10
    for k in range(nr):
        ang = k / nr * 2 * math.pi
        cx, cy = math.cos(ang) * 0.72, math.sin(ang) * 0.72
        runes = np.minimum(runes, rune_field(x, y, rune_strokes(rng, 3 + k % 2), 0.11, cx, cy, ang + math.pi / 2, 0.1))
    rmask = sstep(1.0, 0.5, runes)
    # inner star (hexagram)
    star = np.full(x.shape, 1e9, np.float32)
    for k in range(3):  # single triangle (no religious emblems)
        a0 = k / 3 * 2 * math.pi - math.pi / 2
        a1 = a0 + 2 * math.pi / 3
        d, _ = seg_dist(x, y, math.cos(a0) * 0.6, math.sin(a0) * 0.6, math.cos(a1) * 0.6, math.sin(a1) * 0.6)
        star = np.minimum(star, d)
    for k in range(36):  # tick marks between the outer rings
        a0 = k / 36 * 2 * math.pi
        d, _ = seg_dist(x, y, math.cos(a0) * 0.84, math.sin(a0) * 0.84, math.cos(a0) * 0.88, math.sin(a0) * 0.88)
        star = np.minimum(star, d * 1.4)
    star = np.minimum(star, np.abs(r - 0.3) * 1.2)
    star = sstep(0.014, 0.006, star)
    lines = np.clip(ring + rmask + star, 0, 1)
    glow = ndimage.gaussian_filter(lines, w * 0.012)
    a = np.clip(np.maximum(lines, glow * 1.6), 0, 1)
    return np.clip(0.6 + 0.4 * lines, 0, 1), np.clip(lines + glow * 0.8, 0, 1), np.ones_like(x), a


def d_grass(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    shade = np.zeros_like(x)
    a = np.zeros_like(x)
    n_bl = 140
    for k in range(n_bl):
        ang = rng.rand() * 2 * math.pi
        r0 = 0.1 + 0.35 * rng.rand()
        L = 0.25 + 0.35 * rng.rand()
        curl = (rng.rand() - 0.5) * 0.6
        p0 = (math.cos(ang) * r0, math.sin(ang) * r0)
        p1 = (math.cos(ang + curl * 0.5) * (r0 + L * 0.6), math.sin(ang + curl * 0.5) * (r0 + L * 0.6))
        p2 = (math.cos(ang + curl) * (r0 + L), math.sin(ang + curl) * (r0 + L))
        d = polyline_dist(x, y, [p0, p1, p2])
        _, t = seg_dist(x, y, p0[0], p0[1], p2[0], p2[1])
        wdt = 0.016 * (1 - t * 0.8)
        bl = sstep(wdt, wdt * 0.4, d)
        val = 0.45 + 0.4 * rng.rand() + 0.15 * t
        shade = np.where(bl > a, val, shade)
        a = np.maximum(a, bl)
    # pressed centre: darker trampled patch
    n = fbm(rng, w, h, 6, 4)
    patch = sstep(0.75, 0.25, r + (n - 0.5) * 0.3)
    shade = np.where(a > 0.1, shade, 0.35 + 0.2 * n)
    a = np.clip(np.maximum(a * sstep(1.0, 0.75, r), patch * 0.6), 0, 1)
    return shade, np.zeros_like(x), np.ones_like(x), a


def crack_paths(rng, n_main=6, depth=2):
    paths = []
    for k in range(n_main):
        ang = k / n_main * 2 * math.pi + rng.randn() * 0.25
        L = 0.6 + 0.3 * rng.rand()
        p = lightning_path(rng, (0, 0), (math.cos(ang) * L, math.sin(ang) * L), 5, 0.2)
        paths.append((p, 1.0))
        if depth > 1:
            for b in range(2):
                j = rng.randint(len(p) // 4, len(p) - 4)
                a2 = ang + (rng.rand() - 0.5) * 1.8
                L2 = 0.2 + 0.25 * rng.rand()
                q = lightning_path(rng, p[j], (p[j][0] + math.cos(a2) * L2, p[j][1] + math.sin(a2) * L2), 4, 0.25)
                paths.append((q, 0.55))
    return paths


def d_cracks(rng, w, h, i):
    x, y = grid(w, h)
    paths = crack_paths(rng, 5 + 2 * i, 2)
    crack = np.zeros_like(x)
    edge = np.zeros_like(x)
    for p, wg in paths:
        d = polyline_dist(x, y, p)
        r = np.sqrt(x * x + y * y)
        width = (0.022 * wg) * (1.2 - 0.8 * np.clip(r, 0, 1))
        crack = np.maximum(crack, sstep(width, width * 0.4, d))
        edge = np.maximum(edge, sstep(width * 3.5, width, d))
    r = np.sqrt(x * x + y * y)
    centre = sstep(0.22, 0.05, r + (fbm(rng, w, h, 8, 3) - 0.5) * 0.15)
    em = np.clip(np.maximum(crack, centre) * (0.75 + 0.25 * fbm(rng, w, h, 12, 2)), 0, 1)
    em = np.maximum(em, ndimage.gaussian_filter(em, w * 0.01) * 0.6)
    shade = np.clip(0.12 + 0.4 * (1 - edge) + 0.1 * crack, 0, 1)
    a = np.clip(np.maximum(edge, em), 0, 1)
    return shade, em, np.clip(em * 1.2, 0, 1), a


def d_gouges(rng, w, h, i):
    x, y = grid(w, h)
    groove = np.zeros_like(x)
    lip = np.zeros_like(x)
    sparks = np.zeros_like(x)
    ang = -0.5
    for k in range(3):
        off = (k - 1) * 0.28 + rng.randn() * 0.03
        ux, uy = math.cos(ang), math.sin(ang)
        vx, vy = -uy, ux
        L = 0.75 + 0.1 * rng.rand()
        a = (-ux * L + vx * off, -uy * L + vy * off)
        b = (ux * L * 0.9 + vx * (off + 0.05), uy * L * 0.9 + vy * (off + 0.05))
        d, t = seg_dist(x, y, a[0], a[1], b[0], b[1])
        wdt = 0.035 * np.maximum(np.sin(np.clip(t, 0, 1) * math.pi), 0) ** 0.5 + 0.004
        groove = np.maximum(groove, sstep(wdt, wdt * 0.4, d))
        lip = np.maximum(lip, sstep(wdt * 2.2, wdt, d) * (1 - sstep(wdt, wdt * 0.4, d)))
        # spark specks at the exit end
        for s in range(6):
            sx = b[0] + ux * rng.uniform(0.0, 0.15) + vx * rng.uniform(-0.1, 0.1)
            sy = b[1] + uy * rng.uniform(0.0, 0.15) + vy * rng.uniform(-0.1, 0.1)
            sparks = np.maximum(sparks, np.exp(-((x - sx) ** 2 + (y - sy) ** 2) / 0.0004))
    n = fbm(rng, w, h, 14, 3)
    shade = np.clip(0.95 * lip + 0.1 * groove + 0.2 * (1 - lip) * (1 - groove) + (n - 0.5) * 0.1, 0, 1)
    em = np.clip(sparks + groove * 0.15, 0, 1)
    a = np.clip(np.maximum(np.maximum(groove, lip), sparks), 0, 1)
    return shade, em, np.clip(sparks + groove * 0.3, 0, 1), a


def d_acid(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    rr = 0.55 * (1 + angular_noise(rng, th, 5, 0.3))
    d = r / rr
    n = fbm(rng, w, h, 6, 4)
    pool = sstep(1.0, 0.9, d + (n - 0.5) * 0.2)
    drops = np.zeros_like(x)
    for k in range(14):
        ang = rng.rand() * 2 * math.pi
        rad = 0.65 + 0.3 * rng.rand()
        s = 0.02 + 0.05 * rng.rand()
        drops = np.maximum(drops, sstep(1.0, 0.8, np.sqrt((x - math.cos(ang) * rad) ** 2 + (y - math.sin(ang) * rad) ** 2) / s))
    bub = np.zeros_like(x)
    for k in range(12):
        bx, by = rng.uniform(-0.4, 0.4), rng.uniform(-0.4, 0.4)
        s = 0.03 + 0.05 * rng.rand()
        bd = np.sqrt((x - bx) ** 2 + (y - by) ** 2) / s
        bub = np.maximum(bub, np.exp(-((bd - 1) / 0.18) ** 2))
    cov = np.maximum(pool, drops)
    rim = sstep(0.6, 1.0, d) * pool
    shade = np.clip(0.35 + 0.3 * rim + 0.35 * bub + (n - 0.5) * 0.2, 0, 1)
    em = np.clip(0.25 * pool * (1 - rim) + bub * 0.4, 0, 1)
    return shade, em, np.ones_like(x), np.clip(cov, 0, 1)


def d_bam(rng, w, h, i):
    pts = star_poly(rng, 10, 0.95, 0.55, 0.3, 0.2)
    m = poly_mask(w, h, pts)
    inside = m > 0.5
    dist_in = ndimage.distance_transform_edt(inside)
    outline = dist_in < w * 0.025
    inner = poly_mask(w, h, star_poly(rng_for("bam_in"), 10, 0.62, 0.4, 0.25, 0.35)) > 0.5
    shade = np.where(outline, 0.03, np.where(inner, 1.0, 0.8)).astype(np.float32)
    tint = np.where(outline | inner, 0.0, 1.0).astype(np.float32)  # white centre burst, tinted body
    a = np.clip(dist_in / 1.5, 0, 1).astype(np.float32)
    return shade, np.zeros_like(shade), tint, a


def d_chip(rng, w, h, i):
    x, y = grid(w, h)
    r, th = polar(x, y)
    rr = 0.35 * (1 + angular_noise(rng, th, 4, 0.35))
    pit = sstep(1.0, 0.85, r / rr)
    paths = crack_paths(rng, 5 + i * 2, 1)
    cr = np.zeros_like(x)
    for p, wg in paths:
        cr = np.maximum(cr, sstep(0.012, 0.004, polyline_dist(x, y, p)))
    cr = cr * sstep(0.95, 0.5, r)
    debris = np.zeros_like(x)
    for k in range(18):
        ang = rng.rand() * 2 * math.pi
        rad = 0.4 + 0.5 * rng.rand()
        cx_, cy_ = math.cos(ang) * rad, math.sin(ang) * rad
        pts = [(cx_ + q[0] * 0.05, cy_ + q[1] * 0.05) for q in convex_poly(rng, 5, 1.0, 0.4)]
        debris = np.maximum(debris, poly_mask(w, h, pts))
    n = fbm(rng, w, h, 10, 3)
    # lit chipped rim (bright top-left edge, dark bottom-right)
    lit = np.clip(0.5 - (x * 0.5 + y * 0.5) / np.maximum(r, 1e-3) * 0.35, 0, 1)
    shade = np.where(pit > 0.5, 0.18 + 0.15 * n, np.where(cr > 0.5, 0.1, 0.55 * lit + 0.35 * n))
    shade = np.where((debris > 0.5) & (pit < 0.5), 0.45 + 0.3 * n, shade)
    rim = sstep(1.4, 1.0, r / rr) * (1 - pit)
    a = np.clip(np.maximum(np.maximum(pit, cr), np.maximum(debris * 0.9, rim * 0.8)), 0, 1)
    return np.clip(shade, 0, 1), np.zeros_like(x), np.zeros_like(x), a


def d_magic_ring(rng, w, h, i):
    """Element magic ring. i: 0 fire, 1 electric, 2 light, 3 acid."""
    x, y = grid(w, h)
    r, th = polar(x, y)
    base = np.maximum(sstep(0.03, 0.012, np.abs(r - 0.62)), sstep(0.015, 0.006, np.abs(r - 0.52)))
    n = fbm(rng, w, h, 8, 4)
    if i == 0:  # flame tongues licking outward
        tongues = np.maximum(np.cos(th * 13 + angular_noise(rng, th, 3, 2.5)), 0) ** 2
        reach = 0.62 + 0.28 * tongues * (0.5 + 0.8 * n) + (fbm(rng, w, h, 20, 2) - 0.5) * 0.06
        motif = sstep(0.04, 0.0, r - reach) * sstep(0.56, 0.62, r)
        lum = np.clip(1.0 - (r - 0.62) / 0.35, 0, 1)
    elif i == 1:  # electric zigzags hugging the ring
        motif = np.zeros_like(x)
        for k in range(3):
            pts = []
            seg = 64
            for s in range(seg + 1):
                a = s / seg * 2 * math.pi
                rad = 0.62 + (rng.rand() - 0.5) * 0.18 * (1 if s % 2 else 0.4)
                pts.append((math.cos(a) * rad, math.sin(a) * rad))
            d = polyline_dist(x, y, pts)
            motif = np.maximum(motif, sstep(0.012, 0.004, d) + np.exp(-d / 0.03) * 0.5)
        lum = np.ones_like(x)
    elif i == 2:  # light: star rays and orbiting dots
        rays = np.maximum(np.cos(th * 8), 0) ** 30 * sstep(0.95, 0.62, r) * sstep(0.5, 0.62, r)
        rays2 = np.maximum(np.cos(th * 8 + math.pi / 8), 0) ** 40 * sstep(0.8, 0.62, r) * sstep(0.5, 0.62, r) * 0.7
        dots = np.zeros_like(x)
        for k in range(12):
            a = k / 12 * 2 * math.pi + math.pi / 12
            dots = np.maximum(dots, sstep(0.04, 0.025, np.sqrt((x - math.cos(a) * 0.8) ** 2 + (y - math.sin(a) * 0.8) ** 2)))
        motif = np.clip(rays + rays2 + dots, 0, 1)
        lum = np.ones_like(x)
    else:  # acid: drip blobs and bubbles on the ring
        motif = np.zeros_like(x)
        for k in range(16):
            a = k / 16 * 2 * math.pi + rng.rand() * 0.2
            rad = 0.62 + rng.uniform(-0.05, 0.12)
            s = 0.03 + 0.04 * rng.rand()
            bd = np.sqrt((x - math.cos(a) * rad) ** 2 + (y - math.sin(a) * rad) ** 2) / s
            motif = np.maximum(motif, np.where(k % 3 == 0, np.exp(-((bd - 1) / 0.2) ** 2), sstep(1.0, 0.8, bd)))
        lum = np.clip(0.7 + 0.3 * n, 0, 1)
    lines = np.clip(base + motif, 0, 1)
    glow = ndimage.gaussian_filter(lines, w * 0.015)
    a = np.clip(np.maximum(lines, glow * 1.4), 0, 1)
    em = np.clip(lines * lum + glow * 0.7, 0, 1)
    return np.clip(0.5 + 0.5 * lines, 0, 1), em, np.ones_like(x), a


# --------------------------------------------------------------------------- layout tables
# (name, fn, variants|frames, cell px, blend, emissive, tint, flipbook, extra)
PARTICLES = [
    ("flame_fb", p_flame_fb, 8, 256, "additive", True, "core", True, {"fps": 24, "origin": "bottom"}),
    ("puff_fb", p_puff_fb, 8, 256, "premul", False, "smoke", True, {"fps": 18}),
    ("smoke_puff", p_smoke, 4, 256, "premul", False, "smoke", False, {}),
    ("arc", p_arc, 6, 256, "additive", True, "core", False, {"axis": "+x", "tileable_u": True}),
    ("arc_burst", p_arc_burst, 2, 256, "additive", True, "core", False, {"note": "radial electric burst, centre = source"}),
    ("cel_puff", p_cel_puff, 3, 256, "premul", False, "rim", False, {"toon": True}),
    ("comic_star", p_comic_star, 1, 256, "premul", False, "rim", False, {"toon": True}),
    ("ring", p_ring, 2, 256, "additive", True, "rim", False, {"note": "0 shockwave, 1 thin double ring"}),
    ("soft_glow", p_glow, 1, 256, "additive", True, "core", False, {}),
    ("ember", p_ember, 4, 128, "additive", True, "core", False, {}),
    ("spark_streak", p_spark_streak, 2, 128, "additive", True, "core", False, {"axis": "+x"}),
    ("flame_lick", p_flame_lick, 4, 128, "additive", True, "core", False, {"origin": "bottom"}),
    ("ice_shard", p_ice, 4, 128, "premul", False, "rim", False, {"axis": "-y"}),
    ("feather", p_feather, 2, 128, "premul", False, "rim", False, {}),
    ("light_mote", p_mote, 1, 128, "additive", True, "core", False, {}),
    ("star_twinkle", lambda r, w, h, i: p_mote(r, w, h, 1), 1, 128, "additive", True, "core", False, {}),
    ("glyph", p_glyph, 8, 128, "additive", True, "core", False, {}),
    ("leaf", p_leaf, 3, 128, "premul", False, "rim", False, {"intrinsic_colour": [2]}),
    ("petal", p_petal, 2, 128, "premul", False, "rim", False, {}),
    ("pollen", p_pollen, 2, 128, "additive", True, "core", False, {}),
    ("rock_chip", p_rock, 4, 128, "alpha", False, "smoke", False, {}),
    ("lava_drip", p_lava_drip, 2, 128, "additive", True, "core", False, {"axis": "+y"}),
    ("metal_glint", p_metal_glint, 2, 128, "additive", True, "core", False, {}),
    ("steel_spark", p_steel_spark, 2, 128, "additive", True, "core", False, {"axis": "+x"}),
    ("spore", p_spore, 2, 128, "premul", True, "rim", False, {}),
    ("acid_drip", p_acid_drip, 2, 128, "premul", True, "rim", False, {"axis": "+y"}),
    ("confetti", p_confetti, 4, 128, "premul", False, "rim", False, {}),
]

DECALS = [
    ("scorch", d_scorch, 2, "alpha", [False, True], "smoke", {"note": "1 = still-hot embers in G"}),
    ("frost_crystals", d_frost, 1, "alpha", True, "rim", {}),
    ("glyph_ring", d_glyph_ring, 1, "alpha", True, "core", {"rotate": True}),
    ("flattened_grass", d_grass, 1, "alpha", False, "rim", {}),
    ("glowing_cracks", d_cracks, 2, "alpha", True, "core", {}),
    ("metal_gouges", d_gouges, 1, "alpha", True, "core", {}),
    ("acid_stain", d_acid, 1, "alpha", True, "rim", {}),
    ("bam_star", d_bam, 1, "alpha", False, "rim", {"toon": True}),
    ("impact_chip", d_chip, 2, "alpha", False, "smoke", {}),
    ("magic_ring_fire", lambda r, w, h, i: d_magic_ring(r, w, h, 0), 1, "alpha", True, "core", {}),
    ("magic_ring_electric", lambda r, w, h, i: d_magic_ring(r, w, h, 1), 1, "alpha", True, "core", {}),
    ("magic_ring_light", lambda r, w, h, i: d_magic_ring(r, w, h, 2), 1, "alpha", True, "core", {}),
    ("magic_ring_acid", lambda r, w, h, i: d_magic_ring(r, w, h, 3), 1, "alpha", True, "core", {}),
]

PAD = 4  # transparent border kept inside every cell (atlas px) against mip/bilinear bleed


def downsample(a, s):
    if s == 1:
        return a
    h, w = a.shape[:2]
    return a.reshape(h // s, s, w // s, s, *a.shape[2:]).mean(axis=(1, 3))


def pack(items):
    """Row-shelf packer over an ATLAS x ATLAS canvas; items already sorted by size."""
    x = y = shelf = 0
    out = []
    for key, size in items:
        if x + size > ATLAS:
            x, y = 0, y + shelf
            shelf = 0
        if y + size > ATLAS:
            raise SystemExit("atlas overflow at %s" % key)
        out.append((key, x, y))
        x += size
        shelf = max(shelf, size)
    return out


def edge_fade(a, px):
    """Force exact zero alpha in the PAD border so neighbouring cells never bleed."""
    h, w = a.shape[:2]
    m = np.ones((h, w), np.float32)
    ramp = np.clip((np.arange(w) - px + 0.5) / max(px, 1), 0, 1)
    m *= np.minimum(ramp, ramp[::-1])[None, :]
    ramp = np.clip((np.arange(h) - px + 0.5) / max(px, 1), 0, 1)
    m *= np.minimum(ramp, ramp[::-1])[:, None]
    return m


def build_particles():
    canvas = np.zeros((ATLAS, ATLAS, 4), np.float32)
    items = []
    for name, fn, n, size, *_ in PARTICLES:
        for k in range(n):
            items.append(((name, k), size))
    placed = pack(items)
    cells = {}
    meta = {p[0]: p for p in PARTICLES}
    for (name, k), x0, y0 in placed:
        _, fn, n, size, blend, emis, tint, fb, extra = meta[name]
        inner = size - 2 * PAD
        W = inner * SS
        rng = rng_for("%s_%d" % (name, k))
        lum, a = fn(rng, W, W, k)
        lum = downsample(lum.astype(np.float32), SS)
        a = downsample(a.astype(np.float32), SS)
        a = np.clip(a, 0, 1)
        if lum.ndim == 2:
            lum = np.repeat(lum[..., None], 3, -1)
        tile = np.zeros((size, size, 4), np.float32)
        tile[PAD:PAD + inner, PAD:PAD + inner, :3] = np.clip(lum, 0, 1) * a[..., None]  # premultiplied
        tile[PAD:PAD + inner, PAD:PAD + inner, 3] = a
        tile *= edge_fade(tile, PAD + 2)[..., None]
        canvas[y0:y0 + size, x0:x0 + size] = tile
        cells.setdefault(name, []).append((x0, y0, size))
    return canvas, cells


def build_decals():
    canvas = np.zeros((ATLAS, ATLAS, 4), np.float32)
    size = 512
    items = []
    for name, fn, n, *_ in DECALS:
        for k in range(n):
            items.append(((name, k), size))
    placed = pack(items)
    meta = {d[0]: d for d in DECALS}
    cells = {}
    for (name, k), x0, y0 in placed:
        fn = meta[name][1]
        inner = size - 2 * PAD
        W = inner * SS
        rng = rng_for("decal_%s_%d" % (name, k))
        chans = [downsample(np.asarray(c, np.float32), SS) for c in fn(rng, W, W, k)]
        tile = np.zeros((size, size, 4), np.float32)
        for c in range(4):
            tile[PAD:PAD + inner, PAD:PAD + inner, c] = np.clip(chans[c], 0, 1)
        tile[..., 3] *= edge_fade(tile, PAD + 2)
        tile[..., 1] *= tile[..., 3] > 0  # emissive only where covered
        canvas[y0:y0 + size, x0:x0 + size] = tile
        cells.setdefault(name, []).append((x0, y0, size))
    return canvas, cells


def to_png(canvas, path):
    img = Image.fromarray((np.clip(np.nan_to_num(canvas), 0, 1) * 255 + 0.5).astype(np.uint8), "RGBA")
    img.save(path, optimize=True, compress_level=9)


def uv(x0, y0, s):
    return [round(x0 / ATLAS, 6), round(y0 / ATLAS, 6), round((x0 + s) / ATLAS, 6), round((y0 + s) / ATLAS, 6)]


def write_json(path, pcells, dcells):
    doc = {
        "version": 1,
        "generator": "tools/fx/make_atlases.py (procedural, deterministic, project-owned art)",
        "particles": {
            "file": "particles.png", "size": [ATLAS, ATLAS], "pad_px": PAD,
            "encoding": "premultiplied: rgb = lum*alpha (greyscale unless intrinsic_colour), a = coverage. "
                        "lum = rgb/a; colour = ramp(lum) with ramp black->rim_dark->rim->core->white, out = colour*a",
            "uv_origin": "top-left, rect = [u0, v0, u1, v1]",
            "blends": {"additive": "dst += out*intensity (ignore a)", "premul": "dst = out + (1-a)*dst",
                       "alpha": "opaque-ish debris; premultiplied over, lit by scene"},
            "cells": [],
        },
        "decals": {
            "file": "decals.png", "size": [ATLAS, ATLAS], "pad_px": PAD,
            "encoding": "straight packed masks: R = shade (albedo multiplier, 0 soot .. 1 bright), "
                        "G = emissive mask (add tint*G*intensity, unlit), B = tint mask (1 palette colour, "
                        "0 neutral: lerp(grey(R), tint*R, B)), A = coverage",
            "cells": [],
        },
    }
    pm = {p[0]: p for p in PARTICLES}
    for name, rects in pcells.items():
        _, _, n, size, blend, emis, tint, fb, extra = pm[name]
        e = {"name": name, "blend": blend, "emissive": emis, "tint": tint, "cell_px": size}
        if fb:
            e["frames"] = [uv(*r) for r in rects]
            e["flipbook"] = True
        else:
            e["variants"] = [uv(*r) for r in rects]
            e["frames"] = 1
        e.update(extra)
        doc["particles"]["cells"].append(e)
    dm = {d[0]: d for d in DECALS}
    for name, rects in dcells.items():
        _, _, n, blend, emis, tint, extra = dm[name]
        e = {"name": name, "blend": blend, "emissive": emis, "tint": tint, "cell_px": 512,
             "variants": [uv(*r) for r in rects], "frames": 1}
        e.update(extra)
        doc["decals"]["cells"].append(e)
    with open(path, "w", newline="\n") as f:
        json.dump(doc, f, indent=1)
        f.write("\n")


def main():
    ap = argparse.ArgumentParser()
    root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    ap.add_argument("--out", default=os.path.join(root, "assets", "fx"))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    pc, pcells = build_particles()
    to_png(pc, os.path.join(args.out, "particles.png"))
    dc, dcells = build_decals()
    to_png(dc, os.path.join(args.out, "decals.png"))
    write_json(os.path.join(args.out, "atlas.json"), pcells, dcells)
    for f in ("particles.png", "decals.png", "atlas.json"):
        print(f, os.path.getsize(os.path.join(args.out, f)))


if __name__ == "__main__":
    main()
