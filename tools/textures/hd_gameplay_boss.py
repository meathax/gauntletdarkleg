"""Assemble painted bosses and a continuous gold rail into the two HUD pages."""

from functools import lru_cache

import numpy as np
from PIL import Image


# Atlas order, first page in the monster bank, and the shared rail's native UV rows.
LAYOUT = {
    "dragon": (226, 11, 30),
    "garm": (251, 14, 32),
    "skorne1": (467, 14, 31),
    "skorne2": (748, 11, 30),
    "yeti": (2, 12, 30),
    "chimera": (67, 11, 36),
    "djinn": (88, 10, 27),
    "drider": (127, 13, 32),
    "lich": (255, 13, 32),
    "pboss": (66, 11, 26),
    "wraith": (3, 14, 32),
}


@lru_cache(maxsize=12)
def endcap(path, cell):
    with Image.open(path) as atlas:
        column, row = cell % 4, cell // 4
        sprite = atlas.crop((
            round(atlas.width * column / 4),
            round(atlas.height * row / 3),
            round(atlas.width * (column + 1) / 4),
            round(atlas.height * (row + 1) / 3),
        )).convert("RGBA")
    x0, y0, x1, y1 = sprite.getchannel("A").point(lambda a: 255 if a > 96 else 0).getbbox()
    return sprite.crop((max(0, x0 - 2), max(0, y0 - 2), min(sprite.width, x1 + 2), min(sprite.height, y1 + 2)))


@lru_cache(maxsize=8)
def rail(path, height):
    with Image.open(path) as image:
        width = round(image.width * height / image.height)
        tile = np.asarray(image.convert("RGB").resize((width, height), Image.Resampling.LANCZOS), dtype=np.float32)
    # Retain the painted bevel and a little patina. Keep busy scratches below
    # the contrast of the fill and avoid a repeated glint along the rail.
    profile = np.median(tile, axis=1, keepdims=True)
    tile = np.clip(profile * 0.66 + tile * 0.25, 0, 255).round().astype(np.uint8)
    alpha = np.full((height, width), 255, dtype=np.uint8)
    alpha[0] = alpha[-1] = 120
    tile = np.dstack((tile, alpha))
    return np.concatenate((tile, tile[:, ::-1]), axis=1)


def page(row):
    for use in row["uses"]:
        if not use.startswith("/monsters/"):
            continue
        path, number = use.split("#")
        name = path.rsplit("/", 1)[-1]
        if name in LAYOUT:
            start, top, bottom = LAYOUT[name]
            side = int(number) - start
            if side in (0, 1):
                return list(LAYOUT).index(name), side, top, bottom
    raise ValueError(f"No painted boss frame for {row['uses']}")


def frame(rgba, src, row, art):
    cell, side, top, bottom = page(row)
    scale = rgba.shape[0] // src.shape[0]
    width, height = rgba.shape[1], rgba.shape[0]
    sprite = endcap(art / "boss_crests.webp", cell if side else 11)
    bounds = Image.fromarray(src[..., 3]).getbbox()
    max_width = (121 if side else 77) * scale
    max_height = (height - 2 * scale) if side else (bounds[3] - bounds[1]) * scale
    factor = min(max_width / sprite.width, max_height / sprite.height)
    sprite = sprite.resize((round(sprite.width * factor), round(sprite.height * factor)), Image.Resampling.LANCZOS)
    x = min(width, bounds[2] * scale) - sprite.width if side else bounds[0] * scale

    # The socket meets the rail at its original centerline. The creature and
    # lance each use one scale on both axes. Only the rail extends lengthwise.
    edge = 0 if side else sprite.width - 1
    sample = sprite.getchannel("A").crop((max(0, edge - scale), 0, min(sprite.width, edge + scale + 1), sprite.height))
    contour = sample.point(lambda a: 255 if a > 96 else 0).getbbox()
    anchor = (contour[1] + contour[3]) / 2 if contour else sprite.height * 0.40
    y = min(max(0, round((top + bottom) * scale / 2 - anchor)), height - sprite.height)
    join = x if side else x + sprite.width
    start, end = (0, min(width, join + 15 * scale)) if side else (max(0, join - 15 * scale), width)
    strip = rail(art / "boss_rail.webp", (bottom - top) * scale)
    columns = (np.arange(start, end) + side * width) % strip.shape[1]
    face = strip[:, columns].copy()
    edge_distance = np.arange(start, end) if side else width - 1 - np.arange(start, end)
    texture_weight = np.clip(edge_distance / (10 * scale), 0, 1)[None, :, None]
    profile = np.median(strip[..., :3], axis=1, keepdims=True)
    face[..., :3] = (profile + (face[..., :3] - profile) * texture_weight).round()
    socket_depth = (np.arange(start, end) - join) * (1 if side else -1)
    face[..., 3] = (face[..., 3] * np.clip((15 * scale - socket_depth) / (7 * scale), 0, 1)).round()
    canvas = Image.new("RGBA", (width, height))
    canvas.alpha_composite(Image.fromarray(face), (start, top * scale))

    # Feather just the connector at the join. The rest of the new painting
    # replaces the old crest cleanly, including the silhouette.
    a = np.asarray(sprite.getchannel("A"), dtype=np.float32)
    t = np.clip(np.arange(sprite.width) / (8 * scale), 0, 1)
    sprite.putalpha(Image.fromarray((a * (t if side else t[::-1])).round().astype(np.uint8)))
    canvas.alpha_composite(sprite, (x, y))
    return np.asarray(canvas)
