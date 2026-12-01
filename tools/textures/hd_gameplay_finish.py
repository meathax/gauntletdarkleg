"""Slate, inlaid magic, and transition-safe trim for the gameplay HUD."""

from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image

import hd_hud_panel_bg
import hd_hud_parts


MATERIAL = Path(__file__).resolve().parents[2] / "assets/hud_custom/gameplay_slate.webp"
PANELS = {
    "67c7fbca011e4310": ((45, 35, 23), (142, 100, 24)),
    "8131802f3627339b": ((27, 36, 52), (32, 78, 140)),
    "25f21b25f70810c9": ((47, 27, 36), (141, 43, 49)),
    "b2d924f9ebc36fbb": ((26, 41, 36), (29, 114, 76)),
    "5fd01590a5effa36": ((36, 25, 47), (115, 51, 147)),
}
STRIP = "2ed05ef72506d427"
CREST = "a7f2f3a0693961ac"
GLOW = hd_hud_parts.GLOW
BARS = hd_hud_parts.BARS


@lru_cache(maxsize=1)
def slate():
    with Image.open(MATERIAL) as image:
        return image.convert("L")


def panel(key, rgba):
    height, width = rgba.shape[:2]
    stone, magic = (np.array(c, dtype=np.float32) for c in PANELS[key])
    grain = np.asarray(slate().resize((width, height), Image.Resampling.LANCZOS), dtype=np.float32)
    low, mid, high = np.percentile(grain, (8, 50, 92))
    texture = np.clip((grain - mid) * 35 / max(16.0, high - low), -18, 30)
    y = np.linspace(0, 1, height, dtype=np.float32)[:, None]
    x = np.linspace(-1, 1, width, dtype=np.float32)[None, :]
    light = np.clip(1 - 0.22 * x * x - 0.26 * (1 - y), 0, 1)
    source = rgba[..., :3].astype(np.float32)
    # Keep the shapes of the original colored wisps as low inlays in the stone.
    chroma = (source.max(axis=2) - source.min(axis=2)) / 255.0
    rim = np.clip(0.30 * np.abs(x) + 1.1 * y - 0.49, 0, 0.9)
    inlay = (0.11 + 0.58 * chroma) * rim
    paint = stone * light[..., None] + texture[..., None] + magic * inlay[..., None]
    keep = hd_hud_panel_bg.keep_mask(key, height, width)[..., None]
    mixed = source * keep + paint * (1.0 - keep)
    result = rgba.copy()
    result[..., :3] = np.clip(mixed, 0, 255).round()
    return result


def trim(key, rgba):
    height, width = rgba.shape[:2]
    source = rgba[..., :3].astype(np.float32)
    # Muted steel shares a palette with the select frames. Leave skull and
    # magical highlights alone, and preserve coverage for independent slides.
    mean = source.mean(axis=2, keepdims=True)
    steel = mean + (source - mean) * 0.64
    if key == CREST:
        x = np.linspace(-1, 1, width, dtype=np.float32)
        protect = np.clip((0.72 - np.abs(x)) / 0.26, 0, 1)[None, :, None]
        steel = steel * (1 - protect) + source * protect
    result = rgba.copy()
    result[..., :3] = np.clip(steel, 0, 255).round()
    if key == STRIP:
        keep = hd_hud_panel_bg.keep_mask(key, height, width)
        rows = (np.arange(height, dtype=np.float32) + 0.5)[:, None] / (height / 16)
        tail = np.clip((15.9 - rows) / 4.0, 0, 1)
        cap = np.maximum(keep, tail)
        result[..., 3] = np.minimum(rgba[..., 3], (255 * cap).round())
    return result


def apply(key, rgba):
    if key in PANELS:
        return panel(key, rgba)
    if key in (STRIP, CREST):
        return trim(key, rgba)
    if key in BARS | GLOW:
        # The hue, geometry and complete alpha channel encode game state.
        result = rgba.copy()
        value = rgba[..., :3].astype(np.float32)
        ceiling = 0.94 if key in BARS else 0.84
        result[..., :3] = np.clip(value * ceiling, 0, 255).round()
        return result
    return rgba
