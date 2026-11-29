"""Main-menu / attract logo (LOGO_B, 128 x 64, ARGB4444 with 16-level soft alpha) for the HD HUD pack, 8x.

Same model as the rest of the pack (hd_hud_pack.Upscaler, UltraSharpV2), no redrawing: the player's own texture is
upscaled twice (4x, colour-locked, then 4x again = 16x), colour-locked to a Lanczos 16x of the original, and the alpha
plane goes through the same two passes. The 16x image is then supersampled (premultiplied Lanczos) down to 8x, which
removes the model's ringing and stair edges. Finally the colour is bled into fully transparent texels so a bilinear
filter at the edge never pulls in black (the menu draws this image filtered at any size up to 8x).
Tiled (96-texel tiles, 16-texel replicate margin): a single 512 x 256 DAT pass does not fit beside other GPU work.
"""
from pathlib import Path
import numpy as np
from PIL import Image

LOGO = {'fb09ba54597046e1'}   # LOGO_B, /static
# Player-supplied replacement art (assets/hud_custom/<key>_source.png, any size): when present it is used instead of
# the model upscale, cropped to its visible content, fitted (aspect kept, centred) into the exact 8x slot.
CUSTOM_DIR = Path(__file__).resolve().parents[2] / 'assets/hud_custom'


def custom(k, shape, bleed):
    p = CUSTOM_DIR / f'{k}_source.png'
    if not p.exists():
        return None
    im = np.asarray(Image.open(p).convert('RGBA')).astype(np.float32)
    ys, xs = np.nonzero(im[..., 3] > 8)                  # visible content; faint haze ignored
    im = im[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    W, H = shape[1] * 8, shape[0] * 8
    f = min(W / im.shape[1], H / im.shape[0])
    w, h = max(1, round(im.shape[1] * f)), max(1, round(im.shape[0] * f))
    im[..., :3] *= im[..., 3:] / 255.0                       # premultiplied resize: no dark or coloured fringes
    im = np.asarray(Image.fromarray(_u8(im)).resize((w, h), Image.LANCZOS)).astype(np.float32)
    canvas = np.zeros((H, W, 4), np.float32)
    canvas[(H - h) // 2:(H - h) // 2 + h, (W - w) // 2:(W - w) // 2 + w] = im
    al = canvas[..., 3:]
    col = np.where(al > 0, canvas[..., :3] * 255.0 / np.maximum(al, 1.0), 0.0)
    out = np.dstack([_u8(col), _u8(al)])
    return np.dstack([_u8(bleed(out)), out[..., 3]])


def _tiled(up, rgb, pad=16, tile=96):
    t = up.torch
    h, w = rgb.shape[:2]
    out = np.zeros((h * 4, w * 4, 3), np.float32)
    full = np.pad(rgb, ((pad, pad), (pad, pad), (0, 0)), mode='edge')
    with t.inference_mode():
        for y0 in range(0, h, tile):
            for x0 in range(0, w, tile):
                th, tw = min(tile, h - y0), min(tile, w - x0)
                x = t.from_numpy(np.ascontiguousarray(full[y0:y0 + th + 2 * pad, x0:x0 + tw + 2 * pad]))
                x = x.permute(2, 0, 1)[None].float().div(255).to('cuda')
                y = up.m(x).clamp(0, 1)[0, :, pad * 4:pad * 4 + th * 4, pad * 4:pad * 4 + tw * 4]
                out[y0 * 4:(y0 + th) * 4, x0 * 4:(x0 + tw) * 4] = y.permute(1, 2, 0).float().cpu().numpy() * 255.0
    return out


def _u8(a):
    return np.clip(a, 0, 255).round().astype(np.uint8)


def logo(up, src, bleed, gauss):
    """src: H x W x 4 uint8. Returns the 8x RGBA uint8 image."""
    h, w = src.shape[:2]
    rgb = _u8(bleed(src))

    def lock(img, k, sigma):
        base = np.asarray(Image.fromarray(rgb).resize((w * k, h * k), Image.LANCZOS)).astype(np.float32)
        return img + gauss(base, sigma) - gauss(img, sigma)

    c16 = lock(_tiled(up, _u8(lock(_tiled(up, rgb), 4, 4.0))), 16, 12.0)
    a = np.repeat(src[..., 3:4], 3, 2)
    a16 = _tiled(up, _u8(_tiled(up, a).mean(2, keepdims=True).repeat(3, 2))).mean(2)
    pm = np.dstack([_u8(c16), _u8(a16)]).astype(np.float32)
    pm[..., :3] *= pm[..., 3:] / 255.0
    pm = np.asarray(Image.fromarray(_u8(pm)).resize((w * 8, h * 8), Image.LANCZOS)).astype(np.float32)
    al = pm[..., 3:]
    col = np.where(al > 0, pm[..., :3] * 255.0 / np.maximum(al, 1.0), 0.0)
    out = np.dstack([_u8(col), _u8(al)])
    return np.dstack([_u8(bleed(out)), out[..., 3]])
