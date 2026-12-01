"""Share one slate material across the four character-select tabs."""

from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image

import hd_hud_panel_bg
import hd_hud_skull_jaw


MATERIAL = Path(__file__).resolve().parents[2] / "assets/hud_custom/select_slate.webp"
PLAYER_BAND = "2d6b8a5406834e28"
CENTER_BAND = hd_hud_skull_jaw.BAND
GRILLE_SHADOW = np.array((16.0, 17.0, 23.0), dtype=np.float32)
TAB_PALETTE = {
    "bfcff1ccf4a07447": (0, (49, 39, 26)),
    "66edf2033042f4a1": (1, (28, 39, 59)),
    "41601bacc2738092": (2, (52, 30, 39)),
    "2039448215a5405d": (3, (28, 45, 40)),
}


@lru_cache(maxsize=1)
def slate():
    with Image.open(MATERIAL) as image:
        return image.convert("L")


def grille_backing(rgba):
    """Continue the dark slate behind the grille's cut-out steel."""
    height, width = rgba.shape[:2]
    scale = height // 16
    rows = (np.arange(height, dtype=np.float32) + 0.5) / scale
    alpha = np.clip((rows - 4.0) / 4.5, 0, 1)[:, None]
    # The final 16 columns are hidden by the next card.
    alpha = alpha * (np.arange(width)[None, :] < 112 * scale)
    grain = np.asarray(slate().resize((width, height), Image.Resampling.LANCZOS), dtype=np.float32)
    grain = np.clip((grain - np.median(grain)) * 0.06, -2.0, 2.0)
    underlay = GRILLE_SHADOW + grain[..., None]
    result = rgba.copy()
    result[..., :3] = np.maximum(rgba[..., :3], np.where(alpha[..., None] > 0, underlay, 0)).round()
    result[..., 3] = np.maximum(rgba[..., 3], (alpha * 255).round())
    return result


def portrait_base_join(rgba, grille):
    """Feather the portrait's lower shadow into the matching grille backing."""
    height, width = rgba.shape[:2]
    scale = height // 64
    used = 112 * scale
    start = 50 * scale
    source = rgba[start:, :used]
    row = (np.arange(height - start, dtype=np.float32) + 0.5) / scale + 50
    t = np.clip((row - 50.0) / 6.0, 0, 1)
    t = (t * t * (3.0 - 2.0 * t))[:, None, None]
    old_alpha = source[..., 3:4] / 255.0
    # Preserve the bright steel while softening the hard cutoff in its shadow.
    steel = np.clip((source[..., :3].max(axis=2, keepdims=True) - 70.0) / 55.0, 0, 1)
    result = rgba.copy()
    keep = old_alpha * (1 - t * (1 - steel))
    backing = Image.fromarray(grille).resize((width, 16 * scale), Image.Resampling.LANCZOS)
    backing = np.asarray(backing, dtype=np.float32)[2 * scale:, :used]
    opacity = backing[..., 3:4] / 255.0 * t * (1 - keep)
    alpha = keep + opacity
    rgb = (source[..., :3] * keep + backing[..., :3] * opacity) / np.maximum(alpha, 1e-5)
    # Don't double a translucent part of the underlying grille. The portion
    # carrying the join is opaque once the feather reaches its full weight.
    pixels = np.concatenate((rgb, alpha * 255.0), axis=-1)
    result[start:, :used] = np.where(alpha > 0, pixels, source).round().astype(np.uint8)
    return result


def center_join(rgba, jaw, upper):
    """Match the crest's painted edge to the adjoining pieces without changing the shared jaw."""
    height, width = rgba.shape[:2]
    scale = height // 16
    result = rgba.copy()
    lower = np.asarray(Image.fromarray(jaw).resize((width, width), Image.Resampling.LANCZOS))
    upper = np.asarray(Image.fromarray(upper).resize((width, width), Image.Resampling.LANCZOS))
    # The approved crest painting spans base rows 26 through 47.
    lip = upper[48 * scale - 1].astype(np.float32)
    x = (np.arange(width, dtype=np.float32) + 0.5) / scale
    mouth = np.clip((11.0 - np.abs(x - 32.0)) / 3.0, 0, 1)
    for row in range(2 * scale):
        weight = (1.0 - row / (2 * scale)) * lip[:, 3:4] / 255.0
        result[row, :, :3] = (result[row, :, :3] * (1 - weight) + lip[:, :3] * weight).round()
        weight = ((1.0 - row / (2 * scale)) * mouth * lower[0, :, 3] / 255.0)[:, None]
        target = height - 1 - row
        result[target, :, :3] = (result[target, :, :3] * (1 - weight) + lower[0, :, :3] * weight).round()
    return result


def finish_center(rgba, pack):
    """Use the existing tall-skull painting when that pass is available."""
    jaw = pack / f"{hd_hud_skull_jaw.CENTRE}.png"
    upper = hd_hud_skull_jaw.OUT / f"{hd_hud_skull_jaw.SEL_BASE}.png"
    if not (jaw.is_file() and upper.is_file()):
        return rgba
    with Image.open(jaw) as lower, Image.open(upper) as crest:
        return center_join(rgba, np.asarray(lower.convert("RGBA")), np.asarray(crest.convert("RGBA")))


def portrait_grade(rgba, *, base=False):
    """Hold the arcade display's bright mids without losing the portrait blacks."""
    source = rgba[..., :3].astype(np.float32)
    value = source.max(axis=2, keepdims=True) / 255.0
    saturation = (source.max(axis=2, keepdims=True) - source.min(axis=2, keepdims=True)) / 255.0
    rolloff = np.clip((value - 0.08) * 2.4, 0, 1)
    # Neutral plate steel retains its peaks while chromatic light is reined in.
    strength = 0.16 + np.minimum(saturation, 0.40) * 0.22
    if base:
        height, width = rgba.shape[:2]
        end = 43 if height == width else 50
        rows = np.arange(height, dtype=np.float32) * 64 / height
        strength *= np.clip((end - rows) / 8.0, 0, 1)[:, None, None]
    result = rgba.copy()
    result[..., :3] = (source * (1 - rolloff * strength)).round()
    return result


def apply(key, rgba):
    style = TAB_PALETTE.get(key)
    if style is None:
        return rgba

    slot, color = style
    height, width = rgba.shape[:2]
    material = slate()
    crop_width = round(material.width * 0.62)
    left = (material.width - crop_width) * slot // 3
    grain = np.asarray(
        material.crop((left, 0, left + crop_width, material.height))
        .resize((width, height), Image.Resampling.LANCZOS),
        dtype=np.float32,
    )
    dark, middle, bright = np.percentile(grain, (8, 50, 92))
    contrast = 38.0 / max(12.0, bright - dark)
    grain = np.clip((grain - middle) * contrast, -23, 38)
    x = np.linspace(-1, 1, width, dtype=np.float32)[None, :]
    y = np.linspace(-1, 1, height, dtype=np.float32)[:, None]
    light = np.maximum(0, 1 - x * x - y * y * 0.7)
    background = np.array(color, dtype=np.float32) * (0.62 + 0.38 * light[..., None]) + grain[..., None]

    keep = hd_hud_panel_bg.keep_mask(key, height, width)[..., None]
    result = rgba.copy()
    result[..., :3] = np.clip(rgba[..., :3] * keep + background * (1 - keep), 0, 255).round()
    return result
