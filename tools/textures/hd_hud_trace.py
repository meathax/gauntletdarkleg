"""Traced vector redraw for GUI art at 8x (docs/HD_HUD_TEXTURES.md, 2026-11-26 GUI overhaul).

The select columns and the shop share one silver frame across every texture of a family (same directory set and size;
only the art inside changes). Their metal is redrawn instead of upscaled:
  1. consensus  the painted-metal mask of every member (hd_hud_metal.metal_mask on the 4x model image); a texel is frame
                where at least FRAME_SHARE of the members agree and the part touches the texture border (the art in the
                middle differs between members and drops out, so do lone highlights inside the art).
  2. contours   the consensus at 8x is traced (OpenCV, every contour and hole), resampled by arc length and smoothed with
                a periodic gaussian; sharp corners (claw tips, notches) keep their position. Filled anti-aliased at 32x.
  3. shading    the same forged steel as the bottom HUD (hd_hud_metal.lighting): bevel, key light from the upper left,
                sky ramp, specular, dark rim, contact shadow.
  4. per member the frame is drawn only where this texture really shows metal (art in front of the frame stays), the old
                painted metal under it is filled from its surroundings first.
Cut-out art (two-level alpha) gets a traced silhouette instead of the model's soft alpha (crisp_alpha).
Deterministic: no generated detail.
"""
import numpy as np
import cv2
from PIL import Image
import hd_hud_metal as M

S = 8
FRAME_SHARE = 0.8


def up(a, f):
    h, w = a.shape[:2]
    return cv2.resize(a.astype(np.float32), (w * f, h * f), interpolation=cv2.INTER_CUBIC)


def soft_metal(rgba4):
    """0..1 painted-metal mask of a 4x RGBA image."""
    return M.metal_mask(rgba4[..., :3].astype(np.float32)) * (rgba4[..., 3].astype(np.float32) / 255.0)


def smooth_contours(binary, sigma, corner_deg=60.0):
    cs, _ = cv2.findContours(binary.astype(np.uint8), cv2.RETR_CCOMP, cv2.CHAIN_APPROX_NONE)
    out = []
    k = int(np.ceil(3 * sigma))
    g = np.exp(-0.5 * (np.arange(-k, k + 1) / sigma) ** 2); g /= g.sum()
    for c in cs:
        p = c[:, 0, :].astype(np.float64)
        if len(p) < 6:
            continue
        pp = np.vstack([p, p[:1]])
        d = np.r_[0, np.cumsum(np.hypot(*np.diff(pp, axis=0).T))]
        n = max(8, int(d[-1]))
        t = np.linspace(0, d[-1], n, endpoint=False)
        x, y = np.interp(t, d, pp[:, 0]), np.interp(t, d, pp[:, 1])
        kk = min(k, n // 2 - 1)
        if kk < 1:
            continue
        gg = g[k - kk:k + kk + 1] / g[k - kk:k + kk + 1].sum()
        per = lambda v, w: np.convolve(np.r_[v[-kk:], v, v[:kk]], w, 'valid')
        sx, sy = per(x, gg), per(y, gg)
        # corners: turning angle over +-r samples on the smoothed curve
        r = max(2, int(round(sigma)))
        v1 = np.stack([sx - np.roll(sx, r), sy - np.roll(sy, r)], 1)
        v2 = np.stack([np.roll(sx, -r) - sx, np.roll(sy, -r) - sy], 1)
        cosang = (v1 * v2).sum(1) / np.maximum(np.linalg.norm(v1, axis=1) * np.linalg.norm(v2, axis=1), 1e-9)
        corner = (np.degrees(np.arccos(np.clip(cosang, -1, 1))) > corner_deg).astype(np.float64)
        wt = np.clip(per(corner, gg) * 3.0, 0, 1)                  # 1 at a corner, fading over about sigma
        out.append(np.stack([sx * (1 - wt) + x * wt, sy * (1 - wt) + y * wt], 1))
    return out


def render(contours, h, w, ss=4):
    im = np.zeros((h * ss, w * ss), np.uint8)
    pts = [np.round((c + 0.5) * ss - 0.5).astype(np.int32) for c in contours]
    if pts:
        cv2.fillPoly(im, pts, 255, lineType=cv2.LINE_8)
    return cv2.resize(im, (w, h), interpolation=cv2.INTER_AREA).astype(np.float32) / 255.0


def trace(soft8, sigma=0.55 * S, level=0.5):
    """A soft 0..1 mask at 8x redrawn as smooth anti-aliased contours."""
    h, w = soft8.shape
    return render(smooth_contours(soft8 >= level, sigma), h, w)


def border_parts(b):
    n, lab = cv2.connectedComponents(b.astype(np.uint8), connectivity=8)
    edge = set(np.unique(np.r_[lab[0], lab[-1], lab[:, 0], lab[:, -1]])) - {0}
    return np.isin(lab, list(edge)) & b


def family_frame(rgba4s):
    """The family's shared frame at 8x (0..1), or None when the family is too small to tell frame from art."""
    if len(rgba4s) < 3:
        return None
    share = np.mean([soft_metal(a) > 0.5 for a in rgba4s], 0)
    core = border_parts(share >= FRAME_SHARE)
    if core.mean() < 0.01:
        return None
    # soft field for contouring: the members' mean metal level, restricted to (a little around) the shared parts
    mean = np.mean([soft_metal(a) for a in rgba4s], 0)
    near = cv2.dilate(core.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(bool)
    field = np.where(near, mean, 0) * np.where(core, 1.0, 0.85)
    return trace(np.clip(up(field, 2), 0, 1))


def steel(m):
    shd, spec = M.lighting(m)
    steel_d, steel_l = np.float32([20, 24, 36]), np.float32([206, 214, 230])
    metal = steel_d + (steel_l - steel_d) * np.clip(shd, 0, 1)[..., None] + 255.0 * 0.85 * spec[..., None]
    metal *= (0.45 + 0.55 * M.smoothstep(0.50, 0.95, m))[..., None]
    return np.clip(metal, 0, 255)


def framed(rgba4, frame8):
    """One family member at 8x: its own art, the shared frame redrawn where this texture shows metal."""
    pm, _ = M.enlarge(rgba4)
    own = np.clip(up(soft_metal(rgba4), 2), 0, 1)
    vis = M.smoothstep(0.15, 0.45, M.gauss(cv2.dilate(own, np.ones((S + 1, S + 1), np.uint8)), S / 2))
    fm = frame8 * vis
    old = M.smoothstep(0.02, 0.3, M.gauss(cv2.dilate(frame8, np.ones((2 * S + 1, 2 * S + 1), np.uint8)), 2.0)) * vis
    keep = 1 - old
    fill = M.gauss(pm * keep[..., None], 9.0) / np.maximum(M.gauss(keep, 9.0), 1e-3)[..., None]
    pm = np.where((keep > 0.5)[..., None], pm, fill)
    shadow = np.clip(np.roll(np.roll(M.gauss(fm, 5.0), 5, 0), 4, 1), 0, 1)
    pm[..., :3] *= (1 - 0.55 * shadow * (1 - fm))[..., None]
    metal = steel(frame8)
    out = pm * (1 - fm[..., None]) + np.dstack([metal * fm[..., None], fm * 255.0])
    return M.straight(out)


# The character-select band over each tab's top edge (128 x 16, cut-out metal): re-shaded as the bottom HUD's forged
# steel so it reads as the same metal as the vector tabs under it.
# Tried 2026-11-26 and left off: the procedural steel read greyer and flatter than the model-upscaled grille pieces
# directly above the band, which made a new seam; the band keeps its upscaled original metal.
STEEL_BANDS = set()


def steel_band(src, rgba4):
    """Exact traced silhouette of the cut-out; relief from the original's brightness (bright = raised, dark = recess),
    lit and coloured with the master's steel (steel(): bevel, key light upper left, sky ramp, specular, dark rim)."""
    pm, _ = M.enlarge(rgba4)
    model = M.straight(pm).astype(np.float32)
    f = S
    a = src[..., 3].astype(np.float32) / 255.0
    soft = np.clip(cv2.resize(a, (a.shape[1] * f, a.shape[0] * f), interpolation=cv2.INTER_CUBIC), 0, 1)
    p = 4 * f
    sil = trace(np.pad(soft, p, mode='edge'), sigma=0.45 * f)[p:-p, p:-p]
    lum = M.gauss((model[..., :3] @ np.float32([0.299, 0.587, 0.114])) / 255.0, 1.5)
    relief = M.smoothstep(0.12, 0.75, lum)
    hm = sil * (0.35 + 0.65 * relief)
    metal = steel(hm) * (0.55 + 0.45 * relief)[..., None]
    return np.dstack([metal, sil * 255.0]).clip(0, 255).round().astype(np.uint8)


# The in-game hint banner (64 x 32, one per player trim colour; the game stretches it about 10:1 across the screen).
SCROLLS = {'5704b73635979cb7', 'feb2f0457d062afe', '2a07f3e7d4c967e1', '09d7aa2f998b5f85', '777f86fe48d422c1'}


def scroll(src, rgba4):
    """The hint banner at 8x: the parchment body redrawn as clean paper (the original's own low-pass colour, horizontal
    fibres, soft mottling, burnt edge), the rolled trims, curls and outline kept from the model image, a traced
    silhouette. Deterministic (fixed noise seed)."""
    h, w = src.shape[0] * S, src.shape[1] * S
    pm, _ = M.enlarge(rgba4)
    model = M.straight(pm).astype(np.float32)
    s = src.astype(np.float32)
    r, g, b = s[..., 0], s[..., 1], s[..., 2]
    lum = s[..., :3] @ np.float32([0.299, 0.587, 0.114])
    paper = (s[..., 3] > 0) & (r > g) & (g > b) & (g / np.maximum(r, 1) > 0.42) & (g / np.maximum(r, 1) < 0.86) \
        & (b / np.maximum(r, 1) < 0.3) & (lum > 70)
    pmask = np.clip(up(paper.astype(np.float32), S), 0, 1)
    pmask = M.smoothstep(0.35, 0.65, M.gauss(pmask, S * 0.6))
    # paper colour: the original's body colours, low-passed (no texel noise), extended under the trims
    body = np.where(paper[..., None], s[..., :3], 0)
    wsum = M.gauss(paper.astype(np.float32), 2.0)
    base1 = M.gauss(body, 2.0) / np.maximum(wsum, 1e-3)[..., None]
    base = np.clip(np.dstack([up(base1[..., c], S) for c in range(3)]), 0, 255)
    rng = np.random.default_rng(1729)
    n = rng.standard_normal((h, w)).astype(np.float32)
    fibres = cv2.GaussianBlur(n, (0, 0), sigmaX=10.0, sigmaY=1.2); fibres /= fibres.std() + 1e-6
    mottle = cv2.GaussianBlur(rng.standard_normal((h, w)).astype(np.float32), (0, 0), 14.0); mottle /= mottle.std() + 1e-6
    fine = cv2.GaussianBlur(rng.standard_normal((h, w)).astype(np.float32), (0, 0), 1.0); fine /= fine.std() + 1e-6
    shade = 1 + 0.035 * fibres + 0.05 * mottle + 0.015 * fine
    # burnt edge: darker and redder within about 1.5 texels of the paper's outline
    inside = cv2.distanceTransform((pmask > 0.5).astype(np.uint8), cv2.DIST_L2, 5)
    burn = np.exp(-inside / (1.6 * S))
    paper_rgb = base * shade[..., None]
    paper_rgb = paper_rgb * (1 - 0.42 * burn[..., None]) + np.float32([96, 40, 6]) * (0.42 * burn[..., None])
    rgb = model[..., :3] * (1 - pmask[..., None]) + np.clip(paper_rgb, 0, 255) * pmask[..., None]
    out = np.dstack([rgb, model[..., 3]]).clip(0, 255).round().astype(np.uint8)
    return crisp_alpha(src, out)


def crisp_alpha(src, rgba8):
    """Two-level cut-out art: replace the alpha with the traced silhouette of the original alpha (colours kept)."""
    a = src[..., 3]
    if not set(np.unique(a)) <= {0, 255} or a.min() == 255:
        return rgba8
    f = rgba8.shape[0] // a.shape[0]
    soft = np.clip(cv2.resize(a.astype(np.float32) / 255.0, (a.shape[1] * f, a.shape[0] * f), interpolation=cv2.INTER_CUBIC), 0, 1)
    # trace on an edge-replicated copy: an opaque edge must stay opaque (tiles meet there), not become a rounded contour
    p = 4 * f
    sil = trace(np.pad(soft, p, mode='edge'), sigma=0.45 * f)[p:-p, p:-p]
    out = rgba8.copy()
    out[..., 3] = np.clip(sil * 255.0, 0, 255).round().astype(np.uint8)
    return out
