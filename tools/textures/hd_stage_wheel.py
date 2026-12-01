"""Install the painted wheel faces and derive matching lit faces."""

from pathlib import Path

import numpy as np
from PIL import Image


ART = Path(__file__).resolve().parents[2] / "assets/scene_custom/stage_wheel.webp"
REWARD_ART = ART.with_name("stage_keys.webp")
# Worldsel texture indices in painting order, each followed by its lit variant.
RUNES = ((16, 17), (18, 19), (20, 21), (43, 44), (45, 46), (47, 48),
         (66, 67), (68, 69), (70, 71), (263, 264), (265, 266), (267, 268))
REWARD_KEYS = (37, 55, 60, 63, 65, 294, 312, 440)


def worldsel_keys(rows):
    prefix = "/worldsel#"
    return {int(use[len(prefix):]): row["key"] for row in rows
            for use in row["uses"] if use.startswith(prefix)}


def textures(catalog, rows):
    keys = worldsel_keys(rows)
    with Image.open(ART) as atlas:
        assert atlas.size == (1024, 768)
        for i, (unlit, lit) in enumerate(RUNES):
            x, y = (i % 4) * 256, (i // 4) * 256
            face = atlas.crop((x, y, x + 256, y + 256)).convert("RGBA")
            off_key, on_key = keys[unlit], keys[lit]
            yield off_key, face
            game_states = []
            for key in (off_key, on_key):
                with Image.open(catalog / "originals" / f"{key}.png") as source:
                    original = source.convert("RGBA").resize(face.size, Image.Resampling.BICUBIC)
                    game_states.append(np.asarray(original, dtype=np.int16))
            off, on = game_states
            rgb = np.asarray(face, dtype=np.int16)[..., :3] + on[..., :3] - off[..., :3]
            glow = np.dstack((np.clip(rgb, 0, 255), on[..., 3])).astype(np.uint8)
            yield on_key, Image.fromarray(glow)


def rewards(rows):
    keys = worldsel_keys(rows)
    with Image.open(REWARD_ART) as atlas:
        assert atlas.size == (1024, 1024)
        for i, number in enumerate(REWARD_KEYS):
            x, y = (i % 4) * 256, (i // 4) * 512
            yield keys[number], atlas.crop((x, y, x + 256, y + 512)).convert("RGBA")
