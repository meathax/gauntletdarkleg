"""Paints the material maps of a generated pickup model from its raw bake (tools/props3d/trellis_post.py).

    python tools/props3d/prop_recipes.py DIR RECIPE[:key=value,...] [--out DIR2]

Reads DIR/raw.png (the generator's colour, levels lifted), ao.png, curv.png (0.5 flat, brighter = outward edge),
pos.png (x across, y up, z depth; 0..1 of the model's bounds). Writes albedo.png, rough.png, metal.png, emis.png into
DIR (or DIR2, with the mesh and the other maps copied, for a recoloured copy of one model: silver coin, blue potion).

The generator gives colour only and bakes its own lighting in. A recipe says what each part of this item is made of
(by where it is on the model first, by hue second) and writes that material: metals get a clean tint ramp driven by
the baked brightness (not the muddy generated colour), bright rubbed edges and dark rough cavities; glass and liquid
get a painted depth gradient with the generator's highlights taken out; gems glow a little.
"""
import pathlib, shutil, sys
import numpy as np
from PIL import Image


def hsv(rgb):
    mx, mn = rgb.max(-1), rgb.min(-1)
    d = mx - mn
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    m = d > 1e-6
    dd = np.where(m, d, 1)
    h = np.where(mx == r, ((g - b) / dd) % 6, np.where(mx == g, (b - r) / dd + 2, (r - g) / dd + 4)) / 6.0
    return np.where(m, h, 0.0), np.where(mx > 1e-6, d / np.maximum(mx, 1e-6), 0.0), mx


def from_hsv(h, s, v):
    i = np.floor(h * 6).astype(int) % 6; f = h * 6 - np.floor(h * 6)
    p, q, t = v * (1 - s), v * (1 - f * s), v * (1 - (1 - f) * s)
    r = np.choose(i, [v, q, p, p, t, v]); g = np.choose(i, [t, v, v, q, p, p]); b = np.choose(i, [p, p, t, v, v, q])
    return np.stack([r, g, b], -1)


def smooth(lo, hi, x):
    t = np.clip((x - lo) / max(hi - lo, 1e-6), 0, 1)
    return t * t * (3 - 2 * t)


def hue_in(h, lo, hi):
    return ((h >= lo) & (h <= hi)).astype(np.float32) if lo <= hi else ((h >= lo) | (h <= hi)).astype(np.float32)


def mix(a, b, t):
    t = t[..., None] if (np.ndim(a) == 3 or np.ndim(b) == 3) and np.ndim(t) == 2 else t
    return a * (1 - t) + b * t


def noise3(pos, freq, seed=1, octaves=3):
    """Value noise in the model's own space (0..1), so it has no seams where the texture islands meet."""
    rng = np.random.default_rng(seed); out = np.zeros(pos.shape[:2], np.float32); amp = 1.0; tot = 0.0
    for o in range(octaves):
        g = rng.random((34, 34, 34), dtype=np.float32)
        q = (pos * freq * (2 ** o)) % 32.0
        i = np.floor(q).astype(int); f = q - i; f = f * f * (3 - 2 * f)
        x0, y0, z0 = i[..., 0], i[..., 1], i[..., 2]; fx, fy, fz = f[..., 0], f[..., 1], f[..., 2]
        c = lambda a, b, d: g[x0 + a, y0 + b, z0 + d]
        v = (((c(0, 0, 0) * (1 - fx) + c(1, 0, 0) * fx) * (1 - fy) + (c(0, 1, 0) * (1 - fx) + c(1, 1, 0) * fx) * fy) * (1 - fz) +
             ((c(0, 0, 1) * (1 - fx) + c(1, 0, 1) * fx) * (1 - fy) + (c(0, 1, 1) * (1 - fx) + c(1, 1, 1) * fx) * fy) * fz)
        out += v * amp; tot += amp; amp *= 0.5
    return out / tot


def scratches(n, count=900, seed=3):
    """Fine random scratches (0..1), short enough that the island borders do not matter."""
    from PIL import ImageDraw, ImageFilter
    rng = np.random.default_rng(seed); im = Image.new('L', (n, n), 0); d = ImageDraw.Draw(im)
    for _ in range(count):
        x, y = rng.random(2) * n; a = rng.random() * 6.283; l = (0.01 + 0.05 * rng.random() ** 2) * n
        d.line((x, y, x + np.cos(a) * l, y + np.sin(a) * l), fill=int(90 + 165 * rng.random()), width=1)
    return np.asarray(im.filter(ImageFilter.GaussianBlur(0.6)), np.float32) / 255.0


class Maps:
    def __init__(self, d, delight=0.85):
        ld = lambda n, m: np.asarray(Image.open(d / n).convert(m), np.float32) / 255.0
        self.raw = ld('raw.png', 'RGB'); self.ao = ld('ao.png', 'L'); self.pos = ld('pos.png', 'RGB')
        self.curv = ld('curv.png', 'L') if (d / 'curv.png').exists() else np.full_like(self.ao, 0.5)
        # The generator bakes the concept picture's lighting in and leaves the side the picture did not show dark (an
        # apple came out red in front and black behind). Take the large-scale brightness out: value / its blurred value
        # (blur inside the used texels only), pulled to the median, hue and saturation kept.
        v0 = self.raw.max(-1); used0 = (v0 > 0.03) | (self.pos.max(-1) > 0.02)       # texels of the model (the position map covers every island)
        self.used = used0
        self.v0 = v0; self.detail = np.zeros_like(v0)
        if delight > 0 and used0.any():
            from scipy import ndimage
            w = ndimage.gaussian_filter(used0.astype(np.float32), 20) + 1e-4
            lp = ndimage.gaussian_filter(v0 * used0, 20) / w
            gain = np.clip(max(float(np.median(v0[used0])), 0.62) / np.maximum(lp, 0.02), 0.6, 3.5)
            self.detail = np.where(v0 > 0.22, np.clip((v0 - lp) / np.maximum(lp, 0.05), -0.4, 0.4), 0.0)   # fine detail of the lit parts; the dark side has only noise
            self.raw = np.clip(self.raw * (1 + delight * (gain - 1))[..., None], 0, 1)
        self.h, self.s, self.v = hsv(self.raw)
        self.lum = self.raw @ np.array([0.30, 0.59, 0.11], np.float32)
        used = self.used
        # brightness of the generated colour as a 0..1 form shade (2nd..98th percentile), for the tint ramps
        lo, hi = np.percentile(self.lum[used], (3, 97)) if used.any() else (0, 1)
        self.shade = np.clip((self.lum - lo) / max(hi - lo, 1e-3), 0, 1)
        self.edge = smooth(0.53, 0.62, self.curv)                 # rubbed outward edges
        self.cav = np.clip((1.0 - self.ao) * 1.3, 0, 1) * (1 - self.edge)
        self.x, self.y, self.z = self.pos[..., 0], self.pos[..., 1], self.pos[..., 2]
        self.r = np.hypot(self.x - 0.5, self.z - 0.5) * 2         # 0 on the turning axis .. about 1 at the widest
        # micro detail shared by the recipes: grain (fine), mottling (coarse), scratches; bump = height for the normal map
        self.fine = noise3(self.pos, 28, 1, 3); self.coarse = noise3(self.pos, 5, 2, 3); self.scratch = scratches(self.raw.shape[0])
        self.bump = np.zeros_like(self.v)


METALS = {   # dark, mid, bright display colours of the ramp
    'gold':   ((0.42, 0.24, 0.05), (0.86, 0.60, 0.16), (1.00, 0.86, 0.42)),
    'silver': ((0.30, 0.32, 0.36), (0.66, 0.69, 0.74), (0.95, 0.96, 0.98)),
    'bronze': ((0.30, 0.15, 0.07), (0.66, 0.38, 0.20), (0.92, 0.66, 0.44)),
    'steel':  ((0.20, 0.21, 0.24), (0.50, 0.52, 0.56), (0.84, 0.86, 0.90)),
    'iron':   ((0.12, 0.12, 0.13), (0.32, 0.32, 0.34), (0.62, 0.63, 0.66)),
}


def metal(m, kind, polish=0.0):
    """(albedo, roughness) of a worn metal: tint ramp from the form shade, bright edges, dark rough cavities."""
    d, c, b = (np.array(x, np.float32) for x in METALS[kind])
    t = np.clip(0.18 + 0.64 * m.shade + 0.30 * m.edge - 0.30 * m.cav, 0, 1)[..., None]
    alb = np.where(t < 0.5, d + (c - d) * (t * 2), c + (b - c) * (t * 2 - 1))
    rough = np.clip(0.34 - polish + 0.42 * m.cav - 0.14 * m.edge + 0.10 * (1 - m.shade), 0.10, 0.9)
    # handled metal: cloudy tarnish, grain, fine bright scratches that are rougher than the polish around them
    alb = alb * (0.90 + 0.20 * m.coarse)[..., None] * (0.96 + 0.08 * m.fine)[..., None] + (0.10 * m.scratch * (1 - m.cav))[..., None]
    rough = np.clip(rough + 0.16 * (m.coarse - 0.5) + 0.10 * (m.fine - 0.5) + 0.22 * m.scratch, 0.08, 0.92)
    m.bump = m.bump + 0.5 * (m.fine - 0.5) - 0.8 * m.scratch
    return np.clip(alb, 0, 1), rough


def gems(m, exclude_gold=True, hue=None):
    """Mask of cut stones: strongly saturated, not gold-yellow; optional recolour to one hue."""
    g = smooth(0.50, 0.72, m.s) * smooth(0.22, 0.4, m.v)
    if exclude_gold: g = g * (1 - hue_in(m.h, 0.055, 0.19))
    alb = from_hsv(m.h if hue is None else np.full_like(m.h, hue), np.clip(m.s * 1.1, 0, 0.95), np.clip(0.35 + 0.65 * m.shade, 0, 1))
    return g, alb


def clean(m, sat=1.0, lift=0.0):
    """The generated colour with its darkest baked shading eased (the game lights the model itself)."""
    v = np.maximum(m.v, 1e-4)
    v2 = np.clip(v * (1 - lift) + lift * np.sqrt(v), 0, 1)
    return from_hsv(m.h, 1 - np.power(1 - np.clip(m.s, 0, 1), sat), v2)       # sat > 1 deepens the colour (the game's own art is strongly coloured, and its sunlit shade clips pale albedo to white)


# ---- recipes: Maps, params -> albedo, rough, metal, emission -------------------------------------------------------
def r_gold(m, p):
    """One metal throughout (key, coin, medal) with optional stones. tint=gold|silver|bronze, gem=<hue 0..1> recolours the stones."""
    alb, rough = metal(m, p.get('tint', 'gold'), float(p.get('polish', 0.04)))
    g, galb = gems(m, hue=float(p['gem']) if 'gem' in p else None)
    if p.get('gems', '1') == '0': g = g * 0
    return mix(alb, galb, g), mix(rough, 0.07, g), 1 - g, g * float(p.get('glow', 0.7)) * (0.4 + 0.6 * m.shade)


def r_keyring(m, p):
    """Gold keys on an iron ring: yellow texels are gold, the grey rest iron."""
    gold = smooth(0.22, 0.42, m.s) * hue_in(m.h, 0.04, 0.2)
    a1, r1 = metal(m, 'gold', 0.04); a2, r2 = metal(m, 'steel')
    return mix(a2, a1, gold), mix(r2, r1, gold), np.ones_like(gold), np.zeros_like(gold)


def r_fruit(m, p):
    """Waxy fruit skin, matt leaves, rough stem."""
    leaf = hue_in(m.h, 0.19, 0.46) * smooth(0.25, 0.45, m.s) if p.get('leaf', '1') == '1' else np.zeros_like(m.v)
    stem = hue_in(m.h, 0.03, 0.13) * smooth(0.15, 0.3, 0.6 - m.v)
    rough = float(p.get('rough', 0.26)) + 0.30 * leaf + 0.45 * stem + 0.25 * m.cav
    alb = clean(m, float(p.get('sat', 1.5)), 0.3)
    if p.get('skin', '0') == '1':
        # one-coloured skin (apple): the whole body takes the skin's own colour (median of its well-lit, strongly coloured
        # texels) with the generator's fine detail on top and a little top-to-bottom shading; its white highlights, grey
        # patches and the black unseen side are gone. Leaves and stem keep the generated colour.
        leaf = leaf * smooth(0.18, 0.3, m.v0); stem = stem * smooth(0.18, 0.3, m.v0)
        body = (1 - leaf) * (1 - stem)
        sel = (body > 0.5) & (m.s > 0.5) & (m.v0 > 0.35)
        if sel.any():
            hh = m.h[sel]
            hm = float(np.median(hh)) if np.ptp(hh) < 0.5 else (float(np.median((hh + 0.5) % 1.0)) - 0.5) % 1.0
            sm = float(np.median(m.s[sel]))
            val = float(p.get('val', 0.8)) * (0.88 + 0.16 * m.y) * (1 + 0.35 * m.detail)
            streak = noise3(m.pos * np.array([1, 0.12, 1], np.float32), 26, 11, 2)          # streaks running stem to base, as on a real apple
            speck = smooth(0.80, 0.88, noise3(m.pos, 55, 5, 1))                             # pale lenticels
            val = val * (0.86 + 0.28 * streak)
            fill = from_hsv(np.full_like(m.h, hm), np.full_like(m.s, min(max(sm * 1.08, float(p.get('minsat', 0.86))), 0.95)), np.clip(val, 0, 1))
            lit = smooth(0.3, 0.5, m.v0)                               # where the generator saw the surface: a little of its own colour play stays
            fill = mix(fill, np.clip(fill * 1.25 + np.array([0.10, 0.09, 0.02], np.float32), 0, 1), speck * 0.7)
            alb = mix(alb, fill, body * (1 - 0.22 * lit))
        rough = float(p.get('rough', 0.26)) + 0.30 * leaf + 0.45 * stem + 0.25 * m.cav
        return alb, np.clip(rough, 0.15, 0.9), np.zeros_like(rough), np.zeros_like(rough)
    if 'hue' in p or 'val' in p:                       # the body's colour set outright (a banana must be banana yellow), leaves and stem kept
        body = ((1 - leaf) * (1 - stem))[..., None]
        bh, bs, bv = hsv(alb)
        if 'hue' in p: bh = np.full_like(bh, float(p['hue'])); bs = np.maximum(bs, float(p.get('minsat', 0.8)))
        alb = mix(alb, from_hsv(bh, bs, np.clip(bv * float(p.get('val', 1.0)), 0, 1)), body[..., 0])
    return alb, np.clip(rough, 0.15, 0.9), np.zeros_like(rough), np.zeros_like(rough)


def r_meat(m, p):
    """Roast or raw meat with bone: pale unsaturated texels are bone / fat (dry), the rest glazed meat."""
    bone = (1 - smooth(0.18, 0.34, m.s)) * smooth(0.5, 0.7, m.v)
    rough = mix(float(p.get('rough', 0.36)) + 0.3 * m.cav, 0.55 + 0.2 * m.cav, bone)
    alb = mix(clean(m, float(p.get('sat', 1.5)), 0.35), np.clip(clean(m, 0.6, 0.5) * 1.05, 0, 1), bone)
    return alb, np.clip(rough, 0.2, 0.9), np.zeros_like(rough), np.zeros_like(rough)


def r_egg(m, p):
    alb = np.clip(np.array([0.93, 0.90, 0.80], np.float32) * (0.72 + 0.28 * m.shade)[..., None] * (1 - 0.25 * hue_in(m.h, 0.05, 0.17) * smooth(0.25, 0.5, m.s))[..., None], 0, 1)
    return alb, np.clip(0.30 + 0.2 * m.cav, 0, 1), np.zeros_like(m.v), np.zeros_like(m.v)


LIQUID = {  # deep, body, rim colours; emission
    'red':    ((0.38, 0.00, 0.02), (0.90, 0.07, 0.06), (1.00, 0.42, 0.30), 0.55),
    'blue':   ((0.02, 0.06, 0.42), (0.10, 0.34, 0.95), (0.45, 0.75, 1.00), 0.60),
    'yellow': ((0.62, 0.36, 0.00), (1.00, 0.80, 0.08), (1.00, 0.96, 0.55), 0.85),
    'green':  ((0.02, 0.26, 0.02), (0.16, 0.80, 0.10), (0.60, 1.00, 0.40), 0.60),
    'pink':   ((0.42, 0.02, 0.30), (0.98, 0.25, 0.72), (1.00, 0.66, 0.90), 0.60),
    'silver': ((0.30, 0.34, 0.46), (0.74, 0.80, 0.92), (1.00, 1.00, 1.00), 0.55),
}


def r_potion(m, p):
    """Glass flask of glowing liquid with a gold stopper. The body is painted, not taken from the generated colour:
    deep colour low and towards the middle of the outline, bright towards the rim and the top of the liquid (how a
    lit sphere of coloured liquid reads), no baked highlight. neck=<y> overrides the height where the stopper starts."""
    deep, body, rim, glow = LIQUID[p.get('color', 'red')]
    deep, body, rim = (np.array(c, np.float32) for c in (deep, body, rim))
    # the stopper: above the shoulder, and not coloured like the liquid in the generated picture
    wide = np.array([m.r[(m.y > a) & (m.y <= a + 0.04) & (m.v > 0.03)].max(initial=0) for a in np.arange(0, 1, 0.04)])
    top = int(np.argmax(wide)); neck = 1.0
    for i in range(top, len(wide)):
        if wide[i] < 0.55 * wide[top]: neck = i * 0.04; break
    neck = float(p.get('neck', neck))
    liquid_hue = smooth(0.45, 0.65, m.s) * (1 - hue_in(m.h, 0.06, 0.18))
    stopper = smooth(neck + 0.04, neck + 0.10, m.y) * (1 - liquid_hue * (1 - smooth(neck + 0.12, neck + 0.2, m.y)))
    yb = np.clip(m.y / max(neck, 0.2), 0, 1)
    rimf = smooth(0.55, 1.0, m.r / max(wide[top], 0.2))
    t = np.clip(0.25 + 0.55 * yb + 0.25 * (m.shade - 0.5), 0, 1)[..., None]
    liq = np.where(t < 0.5, deep + (body - deep) * (t * 2), body + (rim - body) * (t * 2 - 1) * 0.6)
    liq = liq + (rim - liq) * (0.35 * rimf * smooth(0.3, 0.9, yb))[..., None]
    swirl = noise3(m.pos, 3.5, 7, 3)                                           # slow clouds in the liquid
    liq = liq * (0.80 + 0.40 * swirl)[..., None]
    galb, grough = metal(m, 'gold', 0.06)
    alb = mix(liq, galb, stopper)
    rough = mix(np.full_like(m.v, 0.06), grough, stopper)
    emis = (1 - stopper) * glow * (0.55 + 0.45 * yb) * (0.7 + 0.6 * swirl)
    return np.clip(alb, 0, 1), rough, stopper, emis


def r_treasure(m, p):
    """Heaps: gold-hued texels are gold metal, other strong colours cut stones, dull browns wood, greys steel."""
    gold = hue_in(m.h, 0.05, 0.2) * smooth(0.28, 0.5, m.s) * smooth(0.25, 0.45, m.v)
    g, galb = gems(m)
    g = g * (1 - gold)
    grey = (1 - smooth(0.12, 0.25, m.s)) * (1 - gold) * (1 - g) * (1 if p.get('steel', '1') == '1' else 0)
    ag, rg = metal(m, 'gold', 0.06); asl, rs = metal(m, p.get('grey', 'steel'))
    rest = clean(m, 1.3, 0.3)
    alb = mix(mix(mix(rest, asl, grey), ag, gold), galb, g)
    rough = mix(mix(mix(0.62 + 0.2 * m.cav, rs, grey), rg, gold), 0.07, g)
    return alb, np.clip(rough, 0.05, 0.95), np.clip(gold + grey, 0, 1) * (1 - g), g * float(p.get('glow', 0.6)) * (0.4 + 0.6 * m.shade)


def r_hourglass(m, p):
    """Gold frame, glass bulbs (pale texels), sand."""
    gold = hue_in(m.h, 0.05, 0.2) * smooth(0.35, 0.55, m.s) * (1 - smooth(0.25, 0.4, np.abs(m.y - 0.5)) * 0)
    frame = np.maximum(smooth(0.86, 0.92, m.y), 1 - smooth(0.08, 0.14, m.y))          # the two end plates
    gold = np.maximum(gold * smooth(0.5, 0.75, m.r), frame)
    ag, rg = metal(m, 'gold', 0.05)
    glass = (1 - gold)
    galb = np.clip(mix(np.array([0.55, 0.78, 0.85], np.float32) * (0.6 + 0.4 * m.shade)[..., None], np.array([1.0, 0.82, 0.30], np.float32) * (0.7 + 0.3 * m.shade)[..., None],
                       hue_in(m.h, 0.05, 0.2) * smooth(0.3, 0.5, m.s)), 0, 1)
    return mix(galb, ag, gold), mix(np.full_like(m.v, 0.07), rg, gold), gold, glass * 0.25 * hue_in(m.h, 0.05, 0.2) * smooth(0.3, 0.5, m.s)


def r_gear(m, p):
    """Wood, leather and steel things (crossbow, boot): greys are steel, yellows gold trim, pale = feathers / cloth, the rest matt."""
    grey = (1 - smooth(0.10, 0.22, m.s)) * (1 - smooth(0.72, 0.85, m.v)) * (1 if p.get('steel', '1') == '1' else 0)
    gold = hue_in(m.h, 0.08, 0.19) * smooth(0.45, 0.65, m.s) * smooth(0.45, 0.6, m.v) * (1 if p.get('gold', '1') == '1' else 0)
    asl, rs = metal(m, 'steel'); ag, rg = metal(m, 'gold')
    alb = mix(mix(clean(m, 1.3, 0.35), asl, grey), ag, gold)
    rough = mix(mix(float(p.get('rough', 0.58)) + 0.25 * m.cav - 0.1 * m.edge, rs, grey), rg, gold)
    return alb, np.clip(rough, 0.1, 0.95), np.clip(grey + gold, 0, 1), np.zeros_like(m.v)


def r_phoenix(m, p):
    """Gold figure with fiery parts (phoenix): yellow / pale texels are worn gold, orange and red texels are flame enamel that
    glows (strongest towards the reds and the feather tips, i.e. the model's outer parts)."""
    fire = hue_in(m.h, 0.96, float(p.get('fire', 0.05))) * smooth(0.45, 0.65, m.s)
    ag, rg = metal(m, 'gold', float(p.get('polish', 0.06)))
    hot = np.clip(0.55 + 0.45 * m.shade, 0, 1)[..., None]
    falb = np.clip(np.stack([np.ones_like(m.v), 0.30 + 0.45 * m.shade, 0.05 + 0.10 * m.shade], -1) * hot, 0, 1)
    glow = fire * float(p.get('glow', 0.9)) * (0.45 + 0.55 * np.clip(m.r, 0, 1))
    return mix(ag, falb, fire), mix(rg, 0.22, fire), 1 - fire, glow


def r_mask(m, p):
    """Gold mask with darkened bronze recesses: gold throughout, the darkest baked texels become dark bronze; red eyes glow."""
    ag, rg = metal(m, 'gold', float(p.get('polish', 0.05)))
    ab, rb = metal(m, 'bronze')
    dark = 1 - smooth(0.18, 0.38, m.shade)
    eyes = hue_in(m.h, 0.95, 0.06) * smooth(0.55, 0.75, m.s) * smooth(0.35, 0.55, m.v)
    alb = mix(mix(ag, ab * 0.55, dark), np.array([1.0, 0.25, 0.08], np.float32), eyes)
    return alb, mix(mix(rg, rb + 0.1, dark), 0.2, eyes), 1 - eyes, eyes * 1.2


RECIPES = {'gold': r_gold, 'keyring': r_keyring, 'fruit': r_fruit, 'meat': r_meat, 'egg': r_egg, 'potion': r_potion,
           'treasure': r_treasure, 'hourglass': r_hourglass, 'gear': r_gear, 'phoenix': r_phoenix, 'mask': r_mask}


def main():
    a = sys.argv[1:]
    d = pathlib.Path(a[0]); spec = a[1]
    out = pathlib.Path(a[a.index('--out') + 1]) if '--out' in a else d
    name, _, rest = spec.partition(':')
    params = dict(kv.split('=', 1) for kv in rest.split(',') if kv)
    m = Maps(d, float(params.get('delight', 0.85)))
    alb, rough, metal_, emis = RECIPES[name](m, params)
    k = float(params.get('micro', 1.0))
    if k > 0:
        # every surface gets some life (a flat colour on a clean shape reads as a toy): mottled colour, uneven gloss, grain
        soft = (1 - np.clip(metal_, 0, 1)) * k
        alb = alb * (1 + soft * (0.16 * (m.coarse - 0.5) + 0.07 * (m.fine - 0.5)))[..., None]
        rough = rough + soft * (0.14 * (m.coarse - 0.5) + 0.10 * (m.fine - 0.5))
        m.bump = m.bump + soft * 0.6 * (m.fine - 0.5)
    # the bump height goes into the baked tangent normal (the islands' tangent frame follows the texture axes)
    base = d / 'normal_base.png'
    if not base.exists(): shutil.copyfile(d / 'normal.png', base)
    nrm = np.asarray(Image.open(base).convert('RGB'), np.float32) / 255.0 * 2 - 1
    gy, gx = np.gradient(m.bump)
    s_ = float(params.get('bump', 6.0))
    nrm[..., 0] -= s_ * gx; nrm[..., 1] -= s_ * gy
    nrm /= np.maximum(np.linalg.norm(nrm, axis=-1, keepdims=True), 1e-4)
    if out != d:
        out.mkdir(parents=True, exist_ok=True)
        for f in ('mesh.bin', 'ao.png'): shutil.copyfile(d / f, out / f)
    sv = lambda arr, n: Image.fromarray((np.clip(arr, 0, 1) * 255 + 0.5).astype(np.uint8)).save(out / n)
    used = m.used
    alb = np.where(used[..., None], alb, 0.0)
    sv(alb, 'albedo.png'); sv(rough, 'rough.png'); sv(metal_, 'metal.png'); sv(emis, 'emis.png')
    sv(nrm * 0.5 + 0.5, 'normal.png')
    print(f'recipe {spec} -> {out.name}: albedo mean {alb[used].mean(0).round(2).tolist()}, rough {rough[used].mean():.2f}, metal {metal_[used].mean():.2f}, emis max {emis[used].max():.2f}')


if __name__ == '__main__':
    main()
