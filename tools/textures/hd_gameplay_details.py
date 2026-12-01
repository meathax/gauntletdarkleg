"""Matched frames, lettering and materials for gameplay HUD alerts."""

from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

import hd_hud_metal
import hd_hud_text
import hd_gameplay_boss

ART = Path(__file__).resolve().parents[2] / "assets/hud_custom/gameplay"
CARDS = {
    "ac14c27c5d109d97": ("food", ("Food",), (164, 58, 50)),
    "9e85875766c13198": ("poison", ("Poison", "Food"), (91, 163, 65)),
    "c5eb98f4c7c80155": ("gold", ("Gold",), (182, 124, 43)),
    "0317f096f3795595": ("key", ("Key",), (49, 146, 140)),
    "8686411a612e65c9": ("magic", ("Magic",), (61, 112, 185)),
    "9d30f8ec60ca1af8": ("special", ("Special", "Items"), (129, 77, 171)),
}
PARCHMENTS = ("09d7aa2f998b5f85", "777f86fe48d422c1", "5704b73635979cb7",
              "2a07f3e7d4c967e1", "feb2f0457d062afe")
EXIT_METER_FRAME = "10b8a2496853cbd2"
EXIT_METER_FILL = "7c1503e7b5233e79"
SAND_STREAM = ("005557139b9c6e2e", "f8bd1cd0b00bcd89")
TREASURE_BADGES = (
    "d72a394f5528c646", "22482227d1d55efc", "73a26c37d3f3518e",
    "044ec46568239ae0", "d1a5cd89e6c1b648",
)
ICON_LAYOUT = {
    "food": (33, 71, 61),
    "poison": (29, 60, 63),
    "gold": (32, 69, 62),
    "key": (31, 65, 62),
    "magic": (31, 67, 62),
    "special": (32, 68, 62),
}


@lru_cache(maxsize=1)
def parchment_art():
    with Image.open(ART / "parchment.webp") as image:
        return image.convert("RGBA")


@lru_cache(maxsize=1)
def card_relief():
    with Image.open(ART / "pickup_relief.webp") as image:
        return image.convert("L")


@lru_cache(maxsize=1)
def manuscript_relief():
    with Image.open(ART / "event_parchment_relief.webp") as image:
        return image.convert("L")


@lru_cache(maxsize=2)
def treasure_art(name):
    with Image.open(ART / name) as image:
        return image.convert("RGBA")


def treasure_badge(key, rgba):
    cell = TREASURE_BADGES.index(key)
    if cell == 4:
        icon = treasure_art("event_rune.webp")
    else:
        art = treasure_art("treasure_badges.webp")
        icon = art.crop((round(art.width * cell / 4), 0, round(art.width * (cell + 1) / 4), art.height))
    ink = icon.getchannel("A").point(lambda a: 255 if a > 96 else 0).getbbox()
    icon = icon.crop(ink)
    base = Image.fromarray(rgba)
    x0, y0, x1, y1 = base.getchannel("A").getbbox()
    fit = min((x1 - x0) / icon.width, (y1 - y0) / icon.height)
    icon = icon.resize((round(icon.width * fit), round(icon.height * fit)), Image.Resampling.LANCZOS)
    result = Image.new("RGBA", base.size)
    result.alpha_composite(icon, (x0 + (x1 - x0 - icon.width) // 2, y0 + (y1 - y0 - icon.height) // 2))
    return np.asarray(result)


def pickup_background(width, height, scale, accent):
    used = 112 * scale
    source = card_relief().resize((used, height), Image.Resampling.LANCZOS)
    relief = np.pad(np.asarray(source, dtype=np.float32), ((0, 0), (0, width - used)), mode="edge")
    low, high = np.percentile(relief[:, :used], (8, 96))
    relief = np.clip((relief - low) / max(18.0, high - low), 0, 1)
    y, x = np.ogrid[:height, :width]
    core = np.exp(-((x / scale - 84) / 24) ** 2 - ((y / scale - 32) / 22) ** 2)
    tint = np.asarray(accent, dtype=np.float32)
    base = np.float32((11, 10, 15)) + tint * 0.15
    base = base + relief[..., None] * (0.34 + 0.66 * (1 - core[..., None])) * (18 + tint * 0.27)
    return Image.fromarray(np.clip(base, 0, 255).round().astype(np.uint8)).convert("RGBA")


def pickup_lettering(canvas, lines, accent, scale):
    font = ImageFont.truetype(str(hd_hud_text.FONTS / hd_hud_text.GOTHIC), (21 if len(lines) == 1 else 17) * scale)
    bounds = [font.getbbox(line) for line in lines]
    width_ratio = min(1.0, 46 * scale / max(box[2] - box[0] for box in bounds))
    warm = np.float32((246, 229, 197))
    bottom = warm * 0.62 + np.asarray(accent, dtype=np.float32) * 0.38
    for i, (line, box) in enumerate(zip(lines, bounds)):
        ink = Image.new("L", (box[2] - box[0], box[3] - box[1]))
        ImageDraw.Draw(ink).text((-box[0], -box[1]), line, font=font, fill=255)
        if width_ratio < 1.0:
            ink = ink.resize((round(ink.width * width_ratio), ink.height), Image.Resampling.LANCZOS)
        stroke = Image.new("L", (ink.width + 12, ink.height + 12))
        stroke.paste(ink, (6, 6))
        shadow = stroke.filter(ImageFilter.MaxFilter(11))
        x = 85 * scale - stroke.width // 2
        y = round((32 + (i - (len(lines) - 1) / 2) * 18) * scale) - stroke.height // 2
        canvas.paste((14, 10, 15, 255), (x, y + 2, x + stroke.width, y + stroke.height + 2), shadow)
        ramp = np.linspace(0, 1, stroke.height, dtype=np.float32)[:, None, None]
        rgb = np.broadcast_to((warm * (1 - ramp) + bottom * ramp).round().astype(np.uint8),
                              (stroke.height, stroke.width, 3))
        canvas.paste(Image.fromarray(rgb).convert("RGBA"), (x, y), stroke)


def parchment(key, rgba, src):
    height, width = rgba.shape[:2]
    # The original texels own the silhouette, pigments and broad shading.
    base = Image.fromarray(src).resize((width, height), Image.Resampling.BICUBIC)
    art = parchment_art().resize((width, height), Image.Resampling.LANCZOS)
    gray = np.asarray(art.convert("L"), dtype=np.float32)
    coverage = np.asarray(art.getchannel("A"), dtype=np.float32) / 255
    radius = width / 42
    shade = Image.fromarray((gray * coverage).round().astype(np.uint8)).filter(ImageFilter.GaussianBlur(radius))
    mask = art.getchannel("A").filter(ImageFilter.GaussianBlur(radius))
    local = np.asarray(shade, dtype=np.float32) * 255 / np.maximum(10.0, np.asarray(mask, dtype=np.float32))
    detail = np.clip(gray - local, -32, 32) * coverage
    result = np.array(base)
    result[..., :3] = np.clip(result[..., :3].astype(np.float32) + detail[..., None] * 1.07, 0, 255).round()
    if key == "09d7aa2f998b5f85":
        x0, y0 = int(width * 0.79), int(height * 0.60)
        with Image.open(ART / "parchment_corner.webp") as image:
            corner = image.convert("RGBA").resize((width - x0, height - y0), Image.Resampling.LANCZOS)
        x = np.clip((np.arange(corner.width) / width) / 0.10, 0, 1)
        y = np.clip((np.arange(corner.height) / height) / 0.17, 0, 1)
        weight = (x * x * (3 - 2 * x))[None, :] * (y * y * (3 - 2 * y))[:, None]
        original = Image.fromarray(result)
        crop = original.crop((x0, y0, width, height)).convert("RGBa")
        blended = Image.composite(corner.convert("RGBa"), crop, Image.fromarray((weight * 255).round().astype(np.uint8)))
        result[y0:, x0:] = np.asarray(blended.convert("RGBA"))
    # Emboss the new engraving into the existing five pigments and silhouettes.
    # The text area keeps its original, quiet contrast.
    relief = manuscript_relief().resize((width, height), Image.Resampling.LANCZOS)
    fine = np.asarray(relief, dtype=np.float32)
    coarse = np.asarray(relief.filter(ImageFilter.GaussianBlur(height / 15)), dtype=np.float32)
    x = np.abs((np.arange(width, dtype=np.float32) + 0.5) / width * 2 - 1)
    y = np.abs((np.arange(height, dtype=np.float32) + 0.5) / height * 2 - 1)
    border = np.clip((np.maximum(x[None, :], y[:, None]) - 0.55) * 3, 0, 1)
    # Replace some of the arcade raster grain with the engraved paper grain.
    grain = fine - coarse
    shade = 1 + np.clip(grain, -44, 38) * (0.002 + border * 0.008)
    paper = Image.fromarray(result[..., :3]).filter(ImageFilter.GaussianBlur(height / 70))
    rgb = np.asarray(paper, dtype=np.float32) * 0.65 + result[..., :3] * 0.35
    result[..., :3] = np.clip(rgb * shade[..., None], 0, 255).round()
    return result


def pickup(key, rgba):
    icon_name, lines, accent = CARDS[key]
    scale = 8
    width, height = 128 * scale, 64 * scale
    used = 112 * scale
    source = Image.fromarray(rgba).resize((width, height), Image.Resampling.LANCZOS)
    canvas = pickup_background(width, height, scale, accent)
    with Image.open(ART / f"{icon_name}.webp") as original:
        icon = original.convert("RGBA")
    icon_x, icon_width, icon_height = ICON_LAYOUT[icon_name]
    box = icon.getchannel("A").getbbox()
    if box:
        icon = icon.crop(box)
        fit = min(icon_width * scale / icon.width, icon_height * scale / icon.height)
        if icon_name == "key":
            fit = min(1.0, fit)
        else:
            fit *= 1.30
        icon = icon.resize((round(icon.width * fit), round(icon.height * fit)), Image.Resampling.LANCZOS)
        canvas.alpha_composite(icon, (icon_x * scale - icon.width // 2, 32 * scale - icon.height // 2))

    pickup_lettering(canvas, lines, accent, scale)

    master, metal, _, pad = hd_hud_metal.shade("select")
    start_x, start_y = pad + 112 * scale, pad + 16 * scale
    crop = np.s_[start_y:start_y + height, start_x:start_x + width]
    frame = master[crop][..., None]
    art = np.asarray(canvas, dtype=np.float32)
    rgb = art[..., :3] * (1 - frame) + metal[crop] * frame
    alpha = np.maximum(np.asarray(source.getchannel("A")), frame[..., 0] * 255)
    alpha[:, used:] = 0
    return np.dstack((np.clip(rgb, 0, 255), alpha)).round().astype(np.uint8)


def meter_metal(rgba, src, *, fill, vertical=False):
    """Give clipped meters a continuous bevel while retaining the authored alpha."""
    source = rgba[..., :3].astype(np.float32)
    value = source.max(axis=2, keepdims=True)
    luminance = source.mean(axis=2, keepdims=True)
    if fill:
        # Measure across the fill. Along its length the material is constant,
        # including where the boss's two texture pages meet or a meter is clipped.
        # The thermometer has labels to the right of its glass column.
        coverage = src[..., 3] > 96
        if vertical:
            coverage[:, 68:] = False
        support = np.count_nonzero(coverage, axis=int(not vertical))
        edges = np.flatnonzero(support >= max(1, support.max() * 0.25))
        if len(edges) < 2:
            return rgba
        size = rgba.shape[int(vertical)]
        position = (np.arange(size, dtype=np.float32) + 0.5) * len(support) / size
        across = np.clip((position - edges[0]) / (edges[-1] + 1 - edges[0]), 0, 1)
        if vertical:
            across = across[None, :, None]
        else:
            across = across[:, None, None]
        bevel = 0.68 + 0.46 * np.sin(np.pi * across)
        shine = 0.23 * np.exp(-((across - 0.24) / 0.095) ** 2)
        saturated = luminance + (source - luminance) * 1.14
        result_rgb = saturated * bevel + (255 - value) * shine * (0.63, 0.70, 0.77)
        if vertical:
            label_start = round(size * 68 / len(support))
            result_rgb[:, label_start:] = source[:, label_start:]
    else:
        # The source relief contains the boss emblems and engraving. Remap
        # their highlights into pewter and retain the warm metal underneath.
        dark = luminance * (0.81, 0.87, 0.99)
        bright = luminance * (1.15, 1.19, 1.23)
        polish = np.clip((luminance - 72) / 148, 0, 1)
        steel = dark + (bright - dark) * polish
        result_rgb = steel * 0.72 + source * 0.28
    result = rgba.copy()
    result[..., :3] = np.clip(result_rgb, 0, 255).round()
    return result


def sand_stream(key, src):
    """Two looping phases of gold grains inside a violet glass reflection."""
    scale = 8
    h, w = src.shape[:2]
    size = (w * scale, h * scale)
    x = (np.arange(size[0], dtype=np.float32) + 0.5) / size[0]
    y = (np.arange(size[1], dtype=np.float32) + 0.5) / size[1]
    phase = SAND_STREAM.index(key) * 0.5
    grains = (0.5 + 0.5 * np.cos(2 * np.pi * (y * 7 + phase))) ** 3
    core = np.exp(-((x - 0.51) / 0.23) ** 2)
    rgb = np.full((size[1], size[0], 3), (44, 24, 61), dtype=np.float32)
    rgb += core[None, :, None] * (36, 28, 55)
    rgb += (grains[:, None] * core[None, :])[..., None] * (163, 139, 65)
    alpha = Image.fromarray(src[..., 3]).resize(size, Image.Resampling.BILINEAR)
    return np.dstack((rgb, np.asarray(alpha))).round().astype(np.uint8)


def apply(key, rgba, src, row):
    if key in CARDS:
        return pickup(key, rgba)
    if key in PARCHMENTS:
        return parchment(key, rgba, src)
    if key in TREASURE_BADGES:
        return treasure_badge(key, rgba)
    if key in SAND_STREAM:
        return sand_stream(key, src)
    if key in (EXIT_METER_FRAME, EXIT_METER_FILL):
        return meter_metal(rgba, src, fill=key == EXIT_METER_FILL, vertical=True)
    if row["fmt"] == 9 and (row["width"], row["height"]) == (256, 64) and any(
        path.startswith("/monsters/") for path in row["dirs"]
    ):
        rows = np.flatnonzero(np.count_nonzero(src[..., 3], axis=1) > 7)
        if len(rows) and rows[-1] - rows[0] < 14:
            return meter_metal(rgba, src, fill=True)
        return hd_gameplay_boss.frame(rgba, src, row, ART)
    return rgba
