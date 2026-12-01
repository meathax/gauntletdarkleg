#!/usr/bin/env python3
"""Painted pass for the gold progress art (runtime/ui/gold_hud.*), in the HD HUD pack's way (hd_hud_tally.py,
hd_select_sdxl.py): the drawn emblems of make_gold_art.py (--bases) are the layout, and SDXL RealVisXL V5 img2img with
xinsir ControlNet-Union promax (Canny + Tile) repaints them as worn, tarnished, riveted metal with glowing gems. The
drawn piece's alpha keeps the silhouette exact; nothing from the game or anyone else's art is used.

Needs the SDXL venv (torch, diffusers) and the local HF cache; holds the shared GPU lock (tools/textures/gpu_lock.py).
    <venv>/python -I tools/ui_art/make_gold_art_sd.py gen BASE_DIR OUT_DIR [--only rank3,coin] [--seeds 1,2,3]
    python -I tools/ui_art/make_gold_art_sd.py atlas OUT_DIR assets/ui/gold_art.webp [--preview P.png]   (PICKS below)
"""
import os
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault("HF_HOME", "D:/Arcade/AI/hf_cache")
sys.path.insert(0, str(ROOT / "tools/textures"))

STYLE = "dark fantasy game icon, hand painted worn metal, fine engraving, rim light, sharp focus, black background"
NEG = ("blurry, soft, lowres, jpeg artifacts, text, letters, watermark, cartoon, flat vector, clipart, plastic, toy, melted, "
       "smeared, deformed, extra objects, scenery")
# name: (subject prompt, strength, canny scale, tile scale); prompts stay under CLIP's 77 tokens with STYLE.
PIECES = {
    "rank0": ("pitted rusty iron ring medallion with rivets and a broken notch, cracked black slate, one worn green-tarnished "
              "copper coin with a square hole", 0.8, 0.5, 0.25),
    "rank1": ("aged bronze medallion with riveted lugs, stitched dark leather coin purse tied with gold cord, gold coins "
              "below, brown leather", 0.8, 0.5, 0.25),
    "rank2": ("tarnished engraved silver gothic medallion with pointed fleurs, gold skeleton key across a bronze compass "
              "star, glowing cyan gem, teal enamel", 0.8, 0.5, 0.25),
    "rank3": ("heavy worn gold gothic medallion with pointed fleurs and a gold skull, jewelled royal crown with glowing ruby, "
              "stacked gold coins, crimson enamel", 0.8, 0.5, 0.25),
    "rank4": ("red gold gothic medallion with dragon horns, pointed fleurs and a skull with glowing eyes, dragon wings over a "
              "heap of gold, huge glowing ruby, ember glow", 0.8, 0.5, 0.25),
    "rank5": ("radiant gold gothic medallion with golden angel wings, pointed fleurs and a skull, laurel wreath around a gold "
              "star with glowing amethyst, purple enamel, light rays", 0.8, 0.5, 0.25),
    "coin": ("two ancient hammered gold coins, beaded rim, a skull stamped on the front coin, struck worn gold, scratches",
             0.75, 0.55, 0.3),
    "chest": ("small treasure chest, lid ajar with gold coins glowing inside, dark weathered oak planks, gold bands and "
              "corner guards, skull lock plate", 0.75, 0.55, 0.3),
}
# Chosen seeds (after review) for the atlas.
PICKS = {"rank0": 3, "rank1": 3, "rank2": 3, "rank3": 3, "rank4": 2, "rank5": 4, "coin": 2, "chest": 2}   # round 3 (strength 0.8)
BACK = (16, 12, 16)


def edges(im, blur=1.4, lo=0.12):
    """A Canny-like edge map (no OpenCV): Sobel magnitude of the blurred luminance, thresholded and thinned a little."""
    g = np.asarray(im.convert("L").filter(ImageFilter.GaussianBlur(blur)), np.float32) / 255.0
    gx = np.zeros_like(g); gy = np.zeros_like(g)
    gx[:, 1:-1] = g[:, 2:] - g[:, :-2]
    gy[1:-1, :] = g[2:, :] - g[:-2, :]
    m = np.hypot(gx, gy)
    # keep local maxima along the dominant axis (thin lines, as Canny gives)
    hor = np.abs(gx) >= np.abs(gy)
    left = np.roll(m, 1, 1); right = np.roll(m, -1, 1); up = np.roll(m, 1, 0); down = np.roll(m, -1, 0)
    peak = np.where(hor, (m >= left) & (m >= right), (m >= up) & (m >= down))
    e = ((m > lo) & peak).astype(np.uint8) * 255
    return Image.fromarray(np.dstack([e] * 3))


def on_back(rgba):
    a = np.asarray(rgba, np.float32)
    k = a[..., 3:4] / 255.0
    rgb = a[..., :3] * k + np.float32(BACK) * (1 - k)
    return Image.fromarray(rgb.clip(0, 255).astype(np.uint8))


def gen(base_dir, out_dir, only, seeds):
    import torch
    from gpu_lock import gpu_lock
    from hd_select_sdxl import pipe_load
    out_dir.mkdir(parents=True, exist_ok=True)
    with gpu_lock():
        p = pipe_load()
        for name, (subject, strength, cn, tile) in PIECES.items():
            if only and name not in only:
                continue
            img = on_back(Image.open(base_dir / f"{name}.png").convert("RGBA"))
            ed = edges(img)
            for s in seeds:
                r = p(prompt=f"{subject}, {STYLE}", negative_prompt=NEG, image=img, control_image=[ed, img], control_mode=[3, 6],
                      controlnet_conditioning_scale=[cn, tile], strength=strength, num_inference_steps=40, guidance_scale=6.0,
                      width=img.width, height=img.height, generator=torch.Generator("cuda").manual_seed(s)).images[0]
                r.save(out_dir / f"{name}_s{s}.png")
                print(name, s, flush=True)
        del p
        torch.cuda.empty_cache()


def painted(out_dir, base_dir, name, seed):
    """The painted RGB with the drawn piece's alpha (the edge is the drawing's, the inside the painting's)."""
    rgb = Image.open(out_dir / f"{name}_s{seed}.png").convert("RGB")
    alpha = Image.open(base_dir / f"{name}.png").getchannel("A")
    rgb = rgb.resize(alpha.size, Image.LANCZOS)
    return Image.merge("RGBA", (*rgb.split(), alpha))


def reduce(im, size, sharpen=0.0):
    """Lanczos in premultiplied space (no dark fringes); optional unsharp for the small copies."""
    a = np.asarray(im, np.float32)
    a[..., :3] *= a[..., 3:4] / 255.0
    ch = [np.asarray(Image.fromarray(a[..., c]).resize((size, size), Image.LANCZOS)) for c in range(4)]
    s = np.dstack(ch)
    al = np.clip(s[..., 3], 0, 255)
    rgb = np.where(al[..., None] > 0.5, s[..., :3] * 255.0 / np.maximum(al[..., None], 1e-3), 0)
    out = Image.fromarray(np.dstack([np.clip(rgb, 0, 255), al]).astype(np.uint8), "RGBA")
    if sharpen > 0:
        r, g, b, alpha = out.split()
        rgb_s = Image.merge("RGB", (r, g, b)).filter(ImageFilter.UnsharpMask(radius=0.8, percent=int(sharpen * 100), threshold=1))
        out = Image.merge("RGBA", (*rgb_s.split(), alpha))
    return out


def atlas(out_dir, base_dir, dest, preview=None, picks=PICKS):
    at = Image.new("RGBA", (1152, 960), (0, 0, 0, 0))
    for r in range(6):
        im = painted(out_dir, base_dir, f"rank{r}", picks[f"rank{r}"])
        at.alpha_composite(reduce(im, 384), (384 * (r % 3), 384 * (r // 3)))
        at.alpha_composite(reduce(im, 96, 0.6), (384 + 96 * r, 768))
    for name, x, xs in (("coin", 0, 960), ("chest", 192, 1056)):
        im = painted(out_dir, base_dir, name, picks[name])
        at.alpha_composite(reduce(im, 192), (x, 768))
        at.alpha_composite(reduce(im, 96, 0.6), (xs, 768))
    dest.parent.mkdir(parents=True, exist_ok=True)
    at.save(dest, "WEBP", lossless=True, quality=100, method=6, exact=False)
    print(dest, dest.stat().st_size, "bytes")
    if preview:
        bg = Image.new("RGBA", at.size, (22, 16, 20, 255))
        bg.alpha_composite(at)
        bg.convert("RGB").save(preview)


def arg(flag, default=None):
    return sys.argv[sys.argv.index(flag) + 1] if flag in sys.argv else default


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "gen":
        only = set(arg("--only", "").split(",")) - {""}
        seeds = [int(x) for x in arg("--seeds", "1,2,3").split(",")]
        gen(Path(sys.argv[2]), Path(sys.argv[3]), only, seeds)
    elif cmd == "atlas":
        out_dir = Path(sys.argv[2])
        picks = dict(PICKS)
        if arg("--picks"):
            picks.update({k: int(v) for k, v in (kv.split("=") for kv in arg("--picks").split(","))})
        atlas(out_dir, Path(arg("--bases", str(out_dir / "base"))), Path(sys.argv[3]),
              Path(arg("--preview")) if arg("--preview") else None, picks)
