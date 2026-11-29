"""HUD metalwork rendered at 8x from the master design (hd_hud_frames, docs/HD_HUD_TEXTURES.md).

shade()      the master mask shaded once as forged steel: bevel from a blurred height field, key light from the upper
             left, a sky / ground ramp, a specular edge, a dark rim, and the contact shadow it casts.
background() a texture's 4x image taken to 8x with its old painted metal removed (filled from its surroundings).
piece()      one texture: its background, the master's shadow and metal cropped under the texture's rectangle.
Deterministic: no generated detail. Every piece is cut from the same sheet, so joins are continuous.
"""
import numpy as np
from PIL import Image
import hd_hud_frames as F

S = 8


def gauss(a, r):
    if a.ndim == 2:
        return gauss(a[..., None], r)[..., 0]
    k = np.exp(-0.5 * (np.arange(-3 * int(np.ceil(r)), 3 * int(np.ceil(r)) + 1) / r) ** 2); k /= k.sum(); n = len(k) // 2
    p = np.pad(a.astype(np.float32), ((n, n), (n, n), (0, 0)), mode='edge')
    p = sum(k[i] * p[i:i + a.shape[0]] for i in range(len(k)))
    return sum(k[i] * p[:, i:i + a.shape[1]] for i in range(len(k)))


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def metal_mask(rgb):
    """Soft 0..1 mask of the painted silver metal in an image: bright and nearly colourless."""
    mx, mn = rgb.max(2), rgb.min(2)
    lum = rgb @ np.float32([0.299, 0.587, 0.114])
    sat = (mx - mn) / np.maximum(mx, 1.0)
    return smoothstep(52, 92, lum) * (1 - smoothstep(0.26, 0.42, sat))


def lighting(m, bevel=3.2, crown=7.0):
    """(shade 0..1, specular 0..1) of a 0..1 mask lit from the upper left, as shade() lights the master."""
    hgt = gauss(smoothstep(0.45, 0.95, gauss(m, bevel)), 1.4) + 0.35 * gauss(m, crown)
    gy, gx = np.gradient(hgt)
    nx, ny, nz = -gx * 30.0, -gy * 30.0, np.ones_like(hgt)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz); nx, ny, nz = nx / ln, ny / ln, nz / ln
    L = np.float32([-0.45, -0.70, 0.55]); L /= np.linalg.norm(L)
    diff = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1)
    Hv = L + np.float32([0, 0, 1]); Hv /= np.linalg.norm(Hv)
    spec = np.clip(nx * Hv[0] + ny * Hv[1] + nz * Hv[2], 0, 1) ** 48
    return 0.16 + 0.50 * diff + 0.34 * smoothstep(0.35, 0.75, 0.5 - 0.5 * ny), spec


_MASTER = {}


def shade(variant=''):
    """(mask, metal RGB, shadow, margin): the master sheet at 8x with a margin of `margin` pixels on every side."""
    if variant not in _MASTER:
        m, margin = F.master_mask(F.SELECT_TOP, F.BAND_SLOT) if variant == 'select' else F.master_mask()
        hgt = gauss(smoothstep(0.45, 0.95, gauss(m, 3.2)), 1.4) + 0.35 * gauss(m, 7.0)   # flat top, defined bevel, slight crown
        gy, gx = np.gradient(hgt)
        k = 30.0
        nx, ny, nz = -gx * k, -gy * k, np.ones_like(hgt)
        ln = np.sqrt(nx * nx + ny * ny + nz * nz); nx, ny, nz = nx / ln, ny / ln, nz / ln
        L = np.float32([-0.45, -0.70, 0.55]); L /= np.linalg.norm(L)
        diff = np.clip(nx * L[0] + ny * L[1] + nz * L[2], 0, 1)
        Hv = L + np.float32([0, 0, 1]); Hv /= np.linalg.norm(Hv)
        spec = np.clip(nx * Hv[0] + ny * Hv[1] + nz * Hv[2], 0, 1) ** 48
        sky = 0.5 - 0.5 * ny
        shd = 0.16 + 0.50 * diff + 0.34 * smoothstep(0.35, 0.75, sky)
        steel_d, steel_l = np.float32([20, 24, 36]), np.float32([206, 214, 230])
        metal = steel_d + (steel_l - steel_d) * np.clip(shd, 0, 1)[..., None] + 255.0 * 0.85 * spec[..., None]
        metal *= (0.45 + 0.55 * smoothstep(0.50, 0.95, m))[..., None]                    # dark rim inside the silhouette
        shadow = np.clip(np.roll(np.roll(gauss(m, 5.0), 5, 0), 4, 1), 0, 1)              # cast down and to the right
        _MASTER[variant] = (m, metal, shadow, margin)
    return _MASTER[variant]


def enlarge(rgba4):
    """The 4x image at 8x as premultiplied RGB + alpha, floats 0..255."""
    h, w = rgba4.shape[0] * 2, rgba4.shape[1] * 2
    big = lambda a: np.asarray(Image.fromarray(a.astype(np.float32), 'F').resize((w, h), Image.BICUBIC), np.float32)
    a8 = np.clip(big(rgba4[..., 3]), 0, 255)
    rgb8 = np.clip(np.dstack([big(rgba4[..., c]) for c in range(3)]), 0, 255)
    old = smoothstep(0.40, 0.60, gauss(big(metal_mask(rgba4[..., :3].astype(np.float32))), 1.3)) * (a8 > 8)
    return np.dstack([rgb8 * a8[..., None] / 255.0, a8]), old


def background(rgba4):
    """enlarge() with the old painted metal filled in from around it and the remaining smoke smoothed."""
    pm, old = enlarge(rgba4)
    keep = 1 - smoothstep(0.02, 0.3, gauss(old, 3.0))                 # 1 where the image is trusted, 0 on and beside old metal
    fill = gauss(pm * keep[..., None], 9.0) / np.maximum(gauss(keep, 9.0), 1e-3)[..., None]
    return gauss(np.where((keep > 0.5)[..., None], pm, fill), 2.5)    # smoke and gradients only: no dither streaks


def straight(pm):
    a = np.clip(pm[..., 3], 0, 255)
    rgb = np.where(a[..., None] > 0.5, pm[..., :3] * 255.0 / np.maximum(a, 0.5)[..., None], 0)
    return np.dstack([np.clip(rgb, 0, 255), a]).round().astype(np.uint8)


def piece(key, rgba4, grille4=None):
    """One texture of the bottom HUD at 8x (uint8 RGBA). grille4: the empty-slot band's 4x image (skull plate fill)."""
    kind, X, R, used = F.PIECES[key]
    m, metal, shadow, margin = shade('select' if kind in ('selpanel', 'band') else '')
    h, w = rgba4.shape[0] * 2, rgba4.shape[1] * 2
    def crop(a):
        out = np.zeros((h, w) + a.shape[2:], np.float32)
        ch, cw = min(h, a.shape[0] - margin - R * S), min(w, a.shape[1] - margin - X * S)
        out[:ch, :cw] = a[margin + R * S:margin + R * S + ch, margin + X * S:margin + X * S + cw]
        return out
    cm, cmetal, csh = crop(m), crop(metal), crop(shadow)
    cm[:, used * S:] = 0; csh[:, used * S:] = 0                       # the columns the next piece covers
    frame = np.dstack([cmetal * cm[..., None], cm * 255.0])           # premultiplied metal
    if kind == 'skull':
        # the skull itself stays the upscaled art inside an ellipse; the rail and finials come from the master
        orig, _ = enlarge(rgba4)
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        e = ((xx / S - 32.0) / 19.5) ** 2 + ((yy / S - 8.5) / 10.5) ** 2
        from PIL import ImageDraw
        im = Image.new('L', (w * 4, h * 4), 0)                       # the grille plate under the skull (no hard box)
        ImageDraw.Draw(im).polygon([(x * S * 4, (r - R) * S * 4) for x, r in F.CENTRE_PLATE], fill=255)
        plate = gauss(np.asarray(im.resize((w, h), Image.LANCZOS), np.float32) / 255.0, 0.8)
        # skull art: the ellipse above the plate edge, and only the face column (jaw) inside the plate
        face = np.where(yy / S < 9.6 + R, 1.0, 1 - smoothstep(10.0, 11.5, np.abs(xx / S - 32.0)))
        keep = ((1 - smoothstep(0.80, 1.0, e)) * face)[..., None]
        skull = orig * keep
        if grille4 is not None:                                       # plate: the centre of the band's grille, so
            g, _ = enlarge(grille4)                                   # both grille plates match
            gx0 = (g.shape[1] - w) // 2; g = g[R * S:R * S + h, gx0:gx0 + w]
            gp = np.dstack([g[..., :3], np.full((h, w), 255.0, np.float32)]) * plate[..., None]
            gp[..., :3] *= (1 - 0.45 * csh)[..., None]
            under = frame + gp * (1 - cm[..., None])                     # grille, then its frame
            return straight(skull + under * (1 - skull[..., 3:] / 255.0))   # the whole skull (jaw too) on top
        return straight(skull + frame * (1 - skull[..., 3:] / 255.0))
    if kind == 'band':
        # the grille stays the upscaled art (it is ornament, not frame), clipped to the plate the master frames
        from PIL import ImageDraw
        k = S * 4
        im = Image.new('L', (w * 4, h * 4), 0)
        ImageDraw.Draw(im).polygon([((x + 112 - X) * k, (r - R) * k) for x, r in F.band_interior()], fill=255)
        plate = gauss(np.asarray(im.resize((w, h), Image.LANCZOS), np.float32) / 255.0, 0.8)
        orig, _ = enlarge(rgba4)
        # the grille's dark top outline (art rows ~5..7.6) tucks under the plate rim: rows 7.6..16 fill the plate from R 5.6
        y_src, y_dst = int(7.6 * S), int(5.6 * S)
        sub = orig[y_src:16 * S]
        sub = np.dstack([np.asarray(Image.fromarray(sub[..., c]).resize((w, 16 * S - y_dst), Image.BICUBIC), np.float32) for c in range(4)])
        orig = orig.copy(); orig[y_dst:16 * S] = sub
        orig = np.dstack([orig[..., :3] * plate[..., None], np.full((h, w), 255.0, np.float32) * plate])   # opaque plate
        orig[..., :3] *= (1 - 0.45 * csh)[..., None]
        out = straight(orig * (1 - cm[..., None]) + frame)
        out[:, used * S:] = 0
        return out
    pm = background(rgba4)
    pm[..., :3] *= (1 - 0.55 * csh)[..., None]                        # the frame's shadow on what lies behind
    if kind in ('panel', 'selpanel'):                                               # opaque wherever the original was
        solid = (pm[..., 3] > 127)[..., None]
        pm = np.where(solid, np.dstack([pm[..., :3] * 255.0 / np.maximum(pm[..., 3:], 1.0)[..., 0][..., None], np.full((h, w), 255.0, np.float32)]), 0)
    out = straight(pm * (1 - cm[..., None]) + frame)
    out[:, used * S:] = 0
    return out
