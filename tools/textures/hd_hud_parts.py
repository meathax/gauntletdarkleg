"""Bottom-HUD parts redrawn at 8x to sit in the master frame (docs/HD_HUD_TEXTURES.md): the health bar arch (its
colours per section come from the original texture, so every health state keeps its meaning), the magic glow over it,
the potion flasks and the gold key. Shapes are vector strokes and discs; shading uses hd_hud_metal.lighting.
"""
import numpy as np
from PIL import Image, ImageDraw
import hd_hud_frames as F
import hd_hud_metal as M

S, SS = 8, 4
BARS = {'28699dc09698ece2', 'e3204f4bb8731b1d', 'a57352166807daa2', 'a6f8813a229d2a53'}
GLOW = {'7de7b4de962038ac'}
POTIONS = {'496c0c3c2cd83b5e', '1a76de3055a222c9', '5dd635524d7ff1dc', '2f3a3a50d4714385'}
KEYS = {'377701ab04c325ae'}
GEM_KEYS = {'d72a394f5528c646', '22482227d1d55efc', '73a26c37d3f3518e', '044ec46568239ae0'}   # blue, green, red, amber
# The bar's centre line in its own 128 x 32 texture (it is drawn at master R = 2): up the corner channel between the
# frame's fillet and hook, then flat between the crest rail and the lip. Mirrored about x = 56.
BAR_PATH = [([(5.5, 31.6), (5.8, 22.5), (8.6, 15.4), (17.5, 13.9)], 3.6, 4.2), ([(17.5, 13.9), (56, 13.9)], 4.2, 4.2)]


def canvas(w, h):
    return Image.new('L', (w * S * SS, h * S * SS), 0)


def down(im, w, h):
    return np.asarray(im.resize((w * S, h * S), Image.LANCZOS), np.float32) / 255.0


def path_mask(w, h, strokes, mirror, grow=0.0):
    im = canvas(w, h); d = ImageDraw.Draw(im); k = S * SS
    for pts, w0, w1 in strokes:
        for pp in (pts, [(2 * mirror - x, y) for x, y in pts]):
            c = F.bez(pp)
            for i, (x, y) in enumerate(c):
                r = max(0.05, (w0 + (w1 - w0) * i / (len(c) - 1)) / 2 + grow) * k
                d.ellipse([x * k - r, y * k - r, x * k + r, y * k + r], fill=255)
    return down(im, w, h)


def out_rgba(rgb, a):
    return np.dstack([np.clip(rgb, 0, 255), np.clip(a, 0, 255)]).round().astype(np.uint8)


def bar(src):
    """src: the original 128 x 32 RGBA. One colour per column (the section colours), on the clean arch."""
    h, w = src.shape[:2]
    a = src[..., 3] > 0
    col = np.zeros((w, 3), np.float32); have = a.any(0)
    xs = np.nonzero(have)[0]
    for x in xs:
        col[x] = np.median(src[a[:, x], x, :3].astype(np.float32), axis=0)
    for c in range(3):
        col[:, c] = np.interp(np.arange(w), xs, col[xs, c])
    # the sections are flat colours with sharp joins: a 9-texel median along x removes the grain, keeps the joins
    pad = np.pad(col, ((4, 4), (0, 0)), mode="edge")
    col = np.median(np.stack([pad[i:i + w] for i in range(9)]), axis=0)
    col8 = np.repeat(col, S, axis=0)
    col8 = M.gauss(np.repeat(col8[None], 3, 0), 1.5)[1]                  # one-pixel anti-aliased joins
    # glossy glass tube (2026-11-28, HUD upgrade): saturated section colour, an emissive core that brightens toward the
    # tube's centre line, a crisp specular streak along its upper side and a thin dark iron rim round it
    grey = col8.mean(-1, keepdims=True)
    col8 = np.clip(grey + (col8 - grey) * 1.25, 0, 255)
    m = path_mask(w, h, BAR_PATH, 56.0)
    core = M.gauss(path_mask(w, h, BAR_PATH, 56.0, grow=-1.3), 1.6)
    shd, spec = M.lighting(m, bevel=4.0, crown=9.0)
    rgb = col8[None] * (0.30 + 0.55 * shd + 0.55 * core)[..., None]
    lit = np.clip(col8.max(-1) / 200.0, 0, 1)[None]                     # depleted (dark) sections stay dark glass
    rgb += (255.0 - rgb) * (0.22 * core ** 2 * lit)[..., None]           # hot core
    hl = M.gauss(np.clip(path_mask(w, h, BAR_PATH, 56.0, grow=-1.5) - np.roll(path_mask(w, h, BAR_PATH, 56.0, grow=-1.5), -S, 0), 0, 1), 0.9)
    rgb += (255.0 - rgb) * (0.75 * hl * (0.25 + 0.75 * lit))[..., None]  # glass streak on the upper side
    rgb += 255.0 * 0.35 * (spec * (0.4 + 0.6 * lit))[..., None]
    rgb *= (0.35 + 0.65 * M.smoothstep(0.5, 0.97, m))[..., None]         # dark rim
    ring = np.clip(path_mask(w, h, BAR_PATH, 56.0, grow=0.7) - m, 0, 1)
    rgb = rgb * (1 - ring[..., None]) + np.float32([22, 18, 26]) * ring[..., None]
    m = np.maximum(m, ring)
    return out_rgba(rgb, m * 255.0)


def glow(src):
    h, w = src.shape[:2]
    a = src[..., 3].astype(np.float32)
    colour = (src[..., :3].astype(np.float32) * a[..., None]).sum((0, 1)) / max(1.0, a.sum())
    core = path_mask(w, h, BAR_PATH, 56.0, grow=-0.9)
    halo = M.gauss(path_mask(w, h, BAR_PATH, 56.0, grow=0.6), 9.0)
    t = M.gauss(core, 2.5)
    rgb = colour * (1 - t[..., None]) + np.float32([255, 240, 255]) * t[..., None]
    alpha = np.clip(np.maximum(t, 1.25 * halo), 0, 1) * a.max()
    return out_rgba(rgb, alpha)


def shapes(items):
    """A 16 x 16 icon mask from ('c', x, y, r) discs and ('r', x0, y0, x1, y1, radius) rounded boxes."""
    k = S * SS
    im = canvas(16, 16); d = ImageDraw.Draw(im)
    for kind, *v in items:
        if kind == 'c':
            x, y, r = v; d.ellipse([(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=255)
        else:
            x0, y0, x1, y1, r = v; d.rounded_rectangle([x0 * k, y0 * k, x1 * k, y1 * k], radius=r * k, fill=255)
    return down(im, 16, 16)


def potion(src):
    """A round flask in the liquid colour of the original, with a gold stopper."""
    a = src[..., 3] > 0
    body = src[7:, :, :3][a[7:]].astype(np.float32)
    lum = body @ np.float32([0.3, 0.6, 0.1])
    base = body[lum <= np.percentile(lum, 70)].mean(0)                   # the liquid, without the highlight
    base = base * 255.0 / max(1.0, base.max())
    glass = shapes([('c', 8, 10.4, 5.1), ('r', 6.2, 3.2, 9.8, 8.0, 0.6)])
    liquid = shapes([('c', 8, 10.4, 4.3), ('r', 6.9, 4.4, 9.1, 8.0, 0.3)])
    cork = shapes([('r', 5.8, 0.5, 10.2, 3.5, 0.8)])
    shine = M.gauss(shapes([('c', 9.8, 8.9, 1.1)]), 1.2)
    rim = M.gauss(shapes([('c', 5.7, 11.9, 1.6)]), 4.0)
    yy, xx = np.mgrid[0:16 * S, 0:16 * S].astype(np.float32) / S
    shade = np.clip(1.08 - 0.15 * ((xx - 6.6) ** 2 + (yy - 8.4) ** 2) ** 0.5, 0.35, 1.15)
    rgb = (base * 0.30) * glass[..., None]                               # glass wall / outline
    rgb = rgb * (1 - liquid[..., None]) + (base * shade[..., None]) * liquid[..., None]
    rgb += (255.0 - rgb) * (0.85 * shine * liquid)[..., None]
    rgb += base * (0.35 * rim * liquid)[..., None]
    cs, cspec = M.lighting(cork, bevel=2.0, crown=4.0)
    gd, gl = np.float32([120, 52, 0]), np.float32([255, 205, 60])
    gold = gd + (gl - gd) * np.clip(cs * 1.25, 0, 1)[..., None] + 200.0 * cspec[..., None]
    gold *= (0.4 + 0.6 * M.smoothstep(0.5, 0.95, cork))[..., None]
    rgb = rgb * (1 - cork[..., None]) + gold * cork[..., None]
    return out_rgba(rgb, np.maximum(glass, cork) * 255.0)


def key(src):
    """The gold key: ring at the upper left, shaft down to a two-toothed bit at the lower right."""
    k = S * SS
    im = canvas(16, 16); d = ImageDraw.Draw(im)
    def disc(x, y, r, v=255):
        d.ellipse([(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=v)
    disc(3.9, 3.9, 3.5); disc(3.9, 3.9, 1.75, 0)
    for t in np.linspace(0, 1, 120):
        disc(6.1 + 6.5 * t, 6.1 + 6.8 * t, 0.85)
    for bx, by in ((10.2, 10.4), (12.3, 12.6)):                          # teeth, at right angles to the shaft
        for t in np.linspace(0, 1, 40):
            disc(bx - 1.9 * t, by + 1.8 * t, 0.7)
    m = down(im, 16, 16)
    shd, spec = M.lighting(m, bevel=2.2, crown=5.0)
    gd, gl = np.float32([105, 50, 0]), np.float32([255, 214, 70])
    rgb = gd + (gl - gd) * np.clip(shd * 1.2, 0, 1)[..., None] + 230.0 * spec[..., None]
    rgb *= (0.35 + 0.65 * M.smoothstep(0.5, 0.95, m))[..., None]
    return out_rgba(rgb, m * 255.0)


def gem_key(src):
    """A gem key: square gold bow with a cut gem (colour from the original's 2 x 2 gem) at the upper right, shaft down
    to a two-toothed bit at the lower left, as the 16 x 16 arcade icon."""
    k = S * SS
    im = canvas(16, 16); d = ImageDraw.Draw(im)
    def disc(x, y, r, v=255):
        d.ellipse([(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=v)
    cx, cy, hw = 8.0, 7.0, 2.25
    d.rounded_rectangle([(cx - hw) * k, (cy - hw) * k, (cx + hw) * k, (cy + hw) * k], radius=1.0 * k, fill=255)
    for t in np.linspace(0, 1, 120):                                     # shaft, from the bow's lower left corner
        disc(6.3 - 4.9 * t, 8.7 + 4.6 * t, 0.8)
    for (x0, y0), (x1, y1) in (((2.6, 12.2), (3.7, 14.3)), ((1.3, 13.5), (2.4, 15.4))):   # teeth
        for t in np.linspace(0, 1, 40):
            disc(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, 0.62)
    m = down(im, 16, 16)
    gm_im = canvas(16, 16); disc_g = ImageDraw.Draw(gm_im)
    disc_g.regular_polygon(((cx + 0.05) * k, (cy + 0.05) * k, 1.45 * k), 8, rotation=22.5, fill=255)
    g = down(gm_im, 16, 16)
    shd, spec = M.lighting(m, bevel=2.2, crown=5.0)
    gd, gl = np.float32([105, 50, 0]), np.float32([255, 214, 70])
    rgb = gd + (gl - gd) * np.clip(shd * 1.2, 0, 1)[..., None] + 230.0 * spec[..., None]
    rgb *= (0.35 + 0.65 * M.smoothstep(0.5, 0.95, m))[..., None]
    gem = src[6:8, 7:9, :3].reshape(-1, 3).astype(np.float32).max(0)    # brightest gem texel: the gem's colour
    gs, gsp = M.lighting(g, bevel=1.2, crown=2.5)
    h, w = g.shape
    yy, xx = np.mgrid[0:h, 0:w] / (S * 1.0)
    facet = 0.55 + 0.45 * np.clip(1.2 - np.hypot(xx - (cx - 0.5), yy - (cy - 0.5)) / 1.6, 0, 1)   # glow toward upper left
    grgb = gem * np.clip(0.45 + 0.85 * gs * facet, 0, 1.2)[..., None] + 255.0 * np.clip(gsp * 1.4, 0, 1)[..., None]
    rim = M.smoothstep(0.15, 0.6, g) - M.smoothstep(0.6, 0.95, g)       # dark setting round the stone
    rgb = rgb * (1 - 0.6 * rim[..., None])
    rgb = rgb * (1 - M.smoothstep(0.55, 0.95, g)[..., None]) + grgb * M.smoothstep(0.55, 0.95, g)[..., None]
    return out_rgba(rgb, m * 255.0)


def part(key_, src):
    """8x RGBA for a HUD part this module redraws, or None. src: the ORIGINAL texture (uint8 RGBA)."""
    if key_ in BARS:
        return bar(src)
    if key_ in GLOW:
        return glow(src)
    if key_ in POTIONS:
        return potion(src)
    if key_ in KEYS:
        return key(src)
    if key_ in GEM_KEYS:
        return gem_key(src)
    return None
