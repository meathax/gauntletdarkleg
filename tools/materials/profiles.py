"""Material profiles and the classifier of tools/materials/build_materials.py.

Every texture of the game gets one profile. Order of decision: overrides.json (hash -> profile, reviewed by hand), the
texture name when the game gives one, then colour / structure statistics of the texels. The maps are derived from the
game's own texels only (no generated imagery): band-pass structure, thin valleys and ridges for height (large smooth
shading is painted light and is removed), colour classes for roughness, metal and emission.
"""
import numpy as np

# name -> profile id, longest match wins (names the game gives; most world textures have none)
NAME_RULES = [
    ("WATERFALL", "water"), ("WHITECAPS", "water"), ("ICE_WATER", "water"), ("WATER", "water"), ("RIVER", "water"),
    ("MARSH", "water"), ("SEA", "water"), ("LAKE", "water"), ("MURKY", "water"),
    ("LAVA", "lava"), ("LAVRIV", "lava"), ("FIRECLOUD", "lava"),
    ("TORCH", "fire"), ("FIRE", "fire"), ("GLOWPYR", "fire"), ("BOMB", "fire"),
    ("STAIN_GLASS", "glass"), ("GLASS", "glass"),
    # FENCE / GATE / SPIKE say nothing about the material: the siege, slat, picket and spiked fences are timber and took metal
    # highlights (matcheck 2026-12-03); IRON_FENCE / IRON_GATE stay metal through IRON, the rest falls to the texel features
    ("IRON", "metal"), ("CHAIN", "metal"), ("KEY", "gold"),
    ("METAL", "metal"), ("STEEL", "metal"), ("ARMOR", "metal"),
    ("MARBLE", "marble"), ("BRICK", "brick"), ("COBBLE", "brick"), ("COBSTEP", "brick"), ("TILE", "tile"), ("ROCK", "stone"),
    ("STONE", "stone"), ("CLIFF", "stone"), ("CREVASSE", "stone"), ("BUTTRESS", "stone"), ("WALL", "stone"), ("CHECKER", "tile"),
    ("BARK", "bark"), ("WOOD", "wood"), ("PLANK", "wood"), ("TIMBER", "wood"), ("DEADTREE", "bark"), ("TREE", "bark"),
    ("VINE", "foliage"), ("OVERGRO", "foliage"), ("MOSS", "foliage"), ("GRASS", "foliage"), ("LEAF", "foliage"),
    ("SNOW", "snow"), ("MNTSNOW", "snow"), ("DIRT", "soil"), ("MUD", "soil"), ("SAND", "soil"), ("GROUND", "soil"),
    ("FLAG", "cloth"), ("BANNER", "cloth"), ("TENT", "cloth"), ("SAIL", "cloth"), ("AWNING", "cloth"), ("ROPE", "cloth"),
    ("WEB", "cloth"),
]
# never shaded by maps: skies, vapour, light sprites, particles (the renderer keeps its arcade look for them)
SKIP_WORDS = ("CLOUD", "FOG", "MIST", "MYST", "HAZE", "RAIN", "SMOKE", "PARTICLE", "BEAM", "LIGHTRAY", "SPLASH", "HORIZON",
              "SKY", "FADE", "DRIP", "STEAM", "GLOW", "LIGHT", "STREAK", "AIM", "COLORS", "DTH_", "SLITHER", "RACERLIGHT", "PIXIE")

# Profile table. dog = (small sigma, big sigma) of the structure band in texels; valley / ridge / band weights; gain of the
# tanh compression; slope = normal slope scale; rough = (base, structure gain, valley gain); metal = amount (mask below);
# emit = ("none"|"hot"|"peak", gain, rt gain); cls = renderer class override; hscale = height range in texture tiles.
PROFILES = {
    "stone":   dict(id=1,  dog=(0.8, 2.6), valley=2.6, ridge=0.9, band=2.0, gain=2.2, slope=3.4, rough=(0.78, 0.30, 0.22), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.035),
    "brick":   dict(id=2,  dog=(0.8, 3.0), valley=3.4, ridge=0.7, band=1.6, gain=2.4, slope=3.8, rough=(0.82, 0.26, 0.24), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.045),
    "tile":    dict(id=3,  dog=(0.7, 2.4), valley=3.0, ridge=0.9, band=1.2, gain=2.2, slope=3.0, rough=(0.50, 0.26, 0.30), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.025),
    "wood":    dict(id=4,  dog=(0.7, 3.2), valley=2.0, ridge=1.2, band=2.4, gain=2.0, slope=2.8, rough=(0.70, 0.26, 0.18), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.03),
    "bark":    dict(id=5,  dog=(0.9, 3.4), valley=3.0, ridge=1.0, band=2.2, gain=2.2, slope=4.2, rough=(0.88, 0.2, 0.15), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.05),
    "foliage": dict(id=6,  dog=(0.8, 2.8), valley=1.6, ridge=1.4, band=1.8, gain=1.8, slope=2.2, rough=(0.76, 0.25, 0.1),  metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.02),
    "soil":    dict(id=7,  dog=(0.9, 3.0), valley=1.8, ridge=1.4, band=2.4, gain=2.0, slope=2.6, rough=(0.92, 0.15, 0.08), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.03),
    "snow":    dict(id=8,  dog=(1.2, 4.0), valley=1.0, ridge=1.0, band=1.4, gain=1.6, slope=1.5, rough=(0.84, 0.12, 0.06), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.02),
    "ice":     dict(id=9,  dog=(1.4, 4.2), valley=1.2, ridge=0.8, band=1.2, gain=1.6, slope=1.4, rough=(0.18, 0.24, 0.18), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.02),
    "marble":  dict(id=23, dog=(1.4, 5.0), valley=1.2, ridge=0.4, band=0.5, gain=1.2, slope=0.9, rough=(0.36, 0.14, 0.14), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.008),
    "metal":   dict(id=10, dog=(0.7, 2.2), valley=2.4, ridge=1.6, band=1.6, gain=2.2, slope=2.6, rough=(0.34, 0.30, 0.28), metal=0.90, emit=("none", 0, 0), cls="metal", hscale=0.02),
    "gold":    dict(id=11, dog=(0.7, 2.4), valley=2.0, ridge=1.8, band=1.6, gain=2.2, slope=2.4, rough=(0.24, 0.26, 0.22), metal=0.96, emit=("none", 0, 0), cls="metal", hscale=0.02),
    "leather": dict(id=12, dog=(0.8, 2.6), valley=1.8, ridge=1.2, band=2.0, gain=1.8, slope=2.2, rough=(0.50, 0.24, 0.18), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.02),
    "cloth":   dict(id=13, dog=(0.7, 2.0), valley=1.2, ridge=1.0, band=1.6, gain=1.6, slope=1.8, rough=(0.92, 0.15, 0.05), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.015),
    "char":    dict(id=14, dog=(0.8, 2.6), valley=1.8, ridge=1.2, band=1.8, gain=1.8, slope=2.0, rough=(0.66, 0.25, 0.15), metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.02),
    "skin":    dict(id=15, dog=(1.0, 3.0), valley=1.0, ridge=0.8, band=1.2, gain=1.4, slope=1.4, rough=(0.56, 0.2, 0.1),  metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.012),
    "water":   dict(id=16, dog=(1.0, 3.5), valley=0.8, ridge=1.2, band=2.0, gain=1.6, slope=2.0, rough=(0.10, 0.2, 0.05), metal=0.0, emit=("none", 0, 0), cls="water", hscale=0.03),
    "glass":   dict(id=17, dog=(1.0, 3.5), valley=0.8, ridge=0.8, band=1.0, gain=1.4, slope=1.0, rough=(0.10, 0.15, 0.05), metal=0.0, emit=("peak", 0.5, 0.2), cls="glass", hscale=0.01),
    "lava":    dict(id=18, dog=(0.9, 3.0), valley=2.4, ridge=1.6, band=2.2, gain=2.0, slope=3.0, rough=(0.55, 0.3, 0.2),  metal=0.0, emit=("hot", 1.7, 2.2), cls="none", hscale=0.04),
    "fire":    dict(id=19, dog=(1.0, 3.0), valley=0.5, ridge=0.5, band=1.0, gain=1.0, slope=0.6, rough=(0.60, 0.1, 0.0),  metal=0.0, emit=("hot", 1.6, 2.6), cls="none", hscale=0.0),
    "gem":     dict(id=20, dog=(1.0, 3.0), valley=0.6, ridge=1.6, band=1.2, gain=1.6, slope=1.8, rough=(0.14, 0.2, 0.05), metal=0.0, emit=("peak", 1.4, 1.8), cls="none", hscale=0.02),
    "rune":    dict(id=21, dog=(0.8, 2.4), valley=1.6, ridge=1.2, band=1.6, gain=1.8, slope=2.2, rough=(0.70, 0.2, 0.1),  metal=0.0, emit=("rune", 1.3, 1.6), cls="none", hscale=0.02),
    "generic": dict(id=22, dog=(0.8, 2.8), valley=1.4, ridge=1.0, band=1.4, gain=1.6, slope=1.8, rough=(0.78, 0.2, 0.1),  metal=0.0, emit=("none", 0, 0), cls="none", hscale=0.015),
}
SLOPE_SCALE = 2.4                                       # profile slope -> normal slope per unit of height gradient
PROFILE_BY_ID = {v["id"]: k for k, v in PROFILES.items()}


def _blur_wrap(a, sigma):
    """Gaussian blur of (H, W) with wrap-around (textures tile), via FFT."""
    h, w = a.shape
    fy = np.fft.fftfreq(h)[:, None]
    fx = np.fft.fftfreq(w)[None, :]
    k = np.exp(-2.0 * (np.pi * sigma) ** 2 * (fx * fx + fy * fy))
    return np.real(np.fft.ifft2(np.fft.fft2(a) * k))


def _morph(a, r, op):
    """Wrap-around min/max filter with a (2r+1)^2 window."""
    out = a
    for axis in (0, 1):
        stack = np.stack([np.roll(out, s, axis=axis) for s in range(-r, r + 1)])
        out = stack.min(axis=0) if op == "min" else stack.max(axis=0)
    return out


def features(rgba):
    """rgba: uint8 (H, W, 4) -> dict of colour / structure statistics used by classify()."""
    f = rgba.astype(np.float32) / 255.0
    rgb, alpha = f[:, :, :3], f[:, :, 3]
    peak, low = rgb.max(2), rgb.min(2)
    sat = (peak - low) / np.maximum(peak, 1e-3)
    lum = rgb @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    r, g, b = rgb[:, :, 0], rgb[:, :, 1], rgb[:, :, 2]
    hf = float((lum - _blur_wrap(lum, 1.5)).std())
    gx = np.abs(np.roll(lum, -1, 1) - np.roll(lum, 1, 1)).mean()
    gy = np.abs(np.roll(lum, -1, 0) - np.roll(lum, 1, 0)).mean()
    warm = (r > g * 1.1) & (g > b * 0.9) & (peak > 0.6) & (sat > 0.45)
    hue = np.degrees(np.arctan2(np.sqrt(3.0) * (g - b), 2.0 * r - g - b)) % 360.0
    # Require incandescent orange/yellow cores (not dark red rock walls like mount-b5)
    hot = (sat > 0.74) & (peak > 0.84) & (lum > 0.42) & (hue >= 10.0) & (hue < 48.0)
    goldish = (sat > 0.55) & (peak > 0.62) & (hue >= 40.0) & (hue < 64.0)
    brown = (sat > 0.28) & (peak < 0.74) & (hue >= 8.0) & (hue < 44.0)
    return dict(
        mean=rgb.reshape(-1, 3).mean(0), lum=float(lum.mean()), lum_std=float(lum.std()), sat=float(sat.mean()),
        alpha=float(alpha.mean()), hf=hf, aniso=float(gx / max(gy, 1e-4)), warm=float(warm.mean()),
        hot=float(hot.mean()), gold=float(goldish.mean()), brown=float(brown.mean()),
        blue=float(((b > r * 1.2) & (b > g * 1.02) & (b > 0.22)).mean()), green=float(((g > r * 1.08) & (g > b * 1.1)).mean()),
        bright_sat=float(((peak > 0.8) & (sat > 0.5)).mean()), grey=float(((sat < 0.18) & (lum > 0.25)).mean()),
        pale=float(((lum > 0.7) & (sat < 0.22)).mean()), dark=float((lum < 0.18).mean()))


def classify(name, model, w, h, feat, override=None):
    """-> profile name, or None for textures that keep the renderer's arcade look (skies, vapour, sprites)."""
    if override:
        return None if override == "skip" else override
    n = (name or "").upper()
    if n and n != "?":
        if any(word in n for word in SKIP_WORDS):
            return None
        best = max((len(k), v) for k, v in NAME_RULES if k in n) if any(k in n for k, _ in NAME_RULES) else None
        if best:
            return best[1]
    if feat["alpha"] < 0.85 and feat["lum_std"] < 0.15:
        return None                                     # translucent and smooth: vapour, light shafts, fades
    if feat["lum_std"] < 0.012 and feat["hf"] < 0.006:
        return None                                     # flat colour: nothing to derive structure from
    if feat["hot"] > 0.35:
        return "lava"
    if feat["gold"] > 0.30 and model == 9 and feat["sat"] > 0.68 and feat["lum"] > 0.45:
        return "gold"                                   # bright saturated yellow structure in the world (trim, treasure)
    if feat["blue"] > 0.55 and 0.012 < feat["hf"] < 0.05 and feat["sat"] > 0.25 and feat["lum_std"] > 0.05:
        return "water"                                  # textured blue; smooth gradients are skies
    if feat["pale"] > 0.55 and feat["blue"] > 0.1 and feat["alpha"] >= 0.85:
        return "snow"                                   # opaque only: cut-out sprites (blue rocks on white) read pale
    if model == 9 and feat["lum"] > 0.52 and feat["sat"] < 0.22 and feat["hf"] < 0.06:
        return "marble"                                 # pale polished stone: the veins are painted, so almost no relief
    if feat["green"] > 0.45:
        return "foliage"
    if feat["brown"] > 0.5:
        return "wood" if (feat["aniso"] > 1.25 or feat["aniso"] < 0.8) else ("bark" if feat["hf"] > 0.06 else "soil")
    if model != 9:                                      # characters, props and effects live outside the world model
        # bright saturated colour on a character is paint, not light: gems and runes are named in overrides.json
        if feat["grey"] > 0.55 and feat["hf"] > 0.05 and feat["lum"] < 0.78 and feat["pale"] < 0.4:
            return "metal"
        return "char"
    if feat["aniso"] > 1.5 or feat["aniso"] < 0.67:
        return "wood" if feat["sat"] > 0.2 else "stone"
    if feat["hf"] > 0.04:
        return "stone"
    # smooth, unnamed world art: sand, earth, painted backdrops and star fields as often as tiles; polished tile (0.6) made them
    # glossy under the traced highlights, so the fallback is the neutral generic profile (named TILE / CHECKER stay tile)
    return "generic"


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def derive(rgba, profile):
    """rgba uint8 (H, W, 4) -> dict of float arrays: nx, ny (unit-normal xy), rough, metal, height, emis, plus stats."""
    p = PROFILES[profile]
    f = rgba.astype(np.float32) / 255.0
    rgb = f[:, :, :3]
    peak, low = rgb.max(2), rgb.min(2)
    sat = (peak - low) / np.maximum(peak, 1e-3)
    lum = rgb @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    l1 = _blur_wrap(lum, p["dog"][0] + 0.35)       # a little wider than the texel noise of the 16-bit art
    l2 = _blur_wrap(lum, p["dog"][1])
    band = l1 - l2                                      # structure; the broad painted light (low frequencies) is gone
    # Multi-scale crevices & ridges: fine (r=1) captures grain/micro-cracks, medium (r=2) captures mortar/seams
    valley_f = np.clip(_morph(_morph(l1, 1, "max"), 1, "min") - l1, 0, 1)
    ridge_f = np.clip(l1 - _morph(_morph(l1, 1, "min"), 1, "max"), 0, 1)
    valley = 0.65 * np.clip(_morph(_morph(l1, 2, "max"), 2, "min") - l1, 0, 1) + 0.35 * valley_f
    ridge = 0.65 * np.clip(l1 - _morph(_morph(l1, 2, "min"), 2, "max"), 0, 1) + 0.35 * ridge_f
    raw = p["band"] * band + p["ridge"] * ridge - p["valley"] * valley
    height = 0.5 + 0.5 * np.tanh(raw * p["gain"] * 4.0)
    emis_kind, emis_gain, rt_gain = p["emit"]
    emis = np.zeros_like(lum)
    if emis_kind == "hot":
        warm = (rgb[:, :, 0] >= rgb[:, :, 1]) & (rgb[:, :, 1] >= rgb[:, :, 2] * 0.8)
        emis = smoothstep(0.52, 0.9, peak) * smoothstep(0.30, 0.65, sat) * warm
    elif emis_kind == "peak":
        emis = smoothstep(0.70, 0.95, peak) * smoothstep(0.35, 0.70, sat)
    elif emis_kind == "rune":
        # rune glyphs are pale (white / yellow-green swirls, sat 0.2-0.3) on dark stone: brightness alone, plus coloured inlays
        emis = np.maximum(smoothstep(0.68, 0.92, peak), smoothstep(0.45, 0.75, peak) * smoothstep(0.45, 0.80, sat))
    if emis_kind != "none":
        emis = _blur_wrap(emis.astype(np.float32), 0.6)
        height = np.where(emis > 0.5, height * 0.85 + 0.0, height)      # glowing parts sit slightly lower (crust / cavity)
        if profile in ("gem", "rune"):
            height = np.clip(height + 0.25 * emis, 0, 1)                 # a gem is a dome
    # slopes: x = -dh/du, y = -dh/dv (v down the rows), unit normal xy
    gx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * 0.5
    gy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * 0.5
    sx, sy = -gx * p["slope"] * SLOPE_SCALE, -gy * p["slope"] * SLOPE_SCALE
    # roughness: base, structure (local contrast) and dirt in the crevices; smooth glossy areas stay low
    rb, rs, rv = p["rough"]
    local = np.clip(np.abs(lum - l2) * 4.0, 0, 1)
    rough = np.clip(rb + rs * (local - 0.25) + rv * valley * 4.0, 0.06, 1.0)
    if profile in ("metal", "gold"):
        # dark worn metal is duller; raised edges/ridges are burnished smoother
        rough = np.clip(rough + 0.25 * (1.0 - smoothstep(0.15, 0.6, l1)) - 0.14 * np.clip(ridge * 5.0, 0, 1), 0.10, 1.0)
    metal = np.zeros_like(lum)
    if p["metal"] > 0:
        shine = smoothstep(0.12, 0.45, l1) * (1.0 - 0.8 * np.clip(valley * 6.0, 0, 1))
        if profile == "gold":
            shine *= 0.45 + 0.55 * smoothstep(0.15, 0.5, sat)
        metal = np.clip(p["metal"] * shine, 0, 1)
    return dict(sx=sx.astype(np.float32), sy=sy.astype(np.float32), rough=rough.astype(np.float32), metal=metal.astype(np.float32),
                height=height.astype(np.float32), emis=np.clip(emis, 0, 1).astype(np.float32),
                emis_gain=emis_gain, rt_gain=rt_gain)
