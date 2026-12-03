"""HD HUD pack (docs/HD_HUD_TEXTURES.md): 4x UltraSharpV2 images of the 2D-layer textures (HUD frames, panels,
icons, lettering), keyed like the world pack by the FNV-1a identity of the decoded arcade texture.

Per texture (offline, NVIDIA GPU, torch + spandrel; the venv of tools/textures/hd_world_batch.py works):
  colour  transparent texels are filled with nearby opaque colour first (no dark fringes), replicate-padded,
          upscaled 4x, then colour-locked: the low band (gaussian, about one source texel) comes from a Lanczos 4x
          of the original, the detail from the model.
  alpha   the alpha plane goes through the same model; a two-level (cut-out) alpha is firmed up around its edge,
          soft alpha (glows, shadows) is kept as the model returns it; texels transparent in a bilinear 4x of the
          original stay fully transparent.
Output: <out>/<key>.png at exactly 4x, <out>/index.txt, <out>/manifest.json, <out>/ATTRIBUTION.md.

  python -I tools/textures/hd_hud_pack.py --catalog build/hdtex_full --models <folder with 4x-UltraSharpV2.safetensors>
         --out build/hdhud/pack [--keys keys.txt]
Without --keys every HUD record of the catalogue is processed (hud_record: the /static UI set at least 8 x 8 except the
Japanese glyph sheets the English game never draws, the player panel backgrounds and nameplates, the boss health bars).
Images already in --out are kept (resumable).
"""
import argparse, json, hashlib
from pathlib import Path
import sys
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_text, hd_hud_cards, hd_hud_skull_jaw, hd_hud_panel_bg, hd_hud_tally, hd_hud_metal, hd_hud_frames, hd_hud_parts, hd_hud_trace, hd_hud_maps, hd_hud_logo

MODEL = '4x-UltraSharpV2.safetensors'
PORTRAIT_DIR = Path(__file__).resolve().parents[2] / 'build/hdhud/portraits'
SELECT_DIR = Path(__file__).resolve().parents[2] / 'build/hdhud/select_art'   # select heroes + icons: SDXL realistic (hd_select_sdxl.py, hd_select_art.py compose)
BIO_DIR = Path(__file__).resolve().parents[2] / 'build/hdhud/bio'   # bio screens: refined cards + reset lettering (hd_hud_bio.py)
MODEL_SHA256 = '2b5db674aa8f3864a696dccd1d07d7cc0500fbf220f35044cd30eee9a7f971a7'
# bottom-HUD metalwork: the four player panels, the centre panel, the frame strips
METAL = {'25f21b25f70810c9', '67c7fbca011e4310', '8131802f3627339b', 'b2d924f9ebc36fbb', '5fd01590a5effa36',
         '2d6b8a5406834e28', 'cc4d54b481eb0e47', '2ed05ef72506d427', 'c2f60c678eab561f', 'a7f2f3a0693961ac'}
# Family frame tracing (hd_hud_trace.family_frame / framed): tried 2026-11-26 on the select columns; the colour-classified
# metal mask is too noisy and the traced frame looked melted next to the plain UltraSharpV2 image, so it stays off.
TRACE_FAMILY_FRAMES = False
GUI_DIRS = {'select', 'shop', 'shop_lr', 'hiscore', 'bosstats', 'charbuild', 'bioscreens', 'credits', 'warning',
            'group1', 'group2', 'maps'}
POWERUP_HUD = {'fefba4de8f742132', '1d95555c1f613d45', '005557139b9c6e2e', 'f8bd1cd0b00bcd89'}
JAPANESE = {'7172972fe480155d', '91accbbd7616175d', '4aae4f129e58da5d', 'e01901a594e316b5', '8f1f510c5b86c1dd'}


def hud_record(r):
    """The 2D-layer textures: the static UI set, the player panel backgrounds and nameplates of each character set,
    and the boss health bars of the monster sets."""
    dirs, size = set(r['dirs']), (r['width'], r['height'])
    if {'/static', '/static_lr'} & dirs:
        return r['width'] >= 8 and r['height'] >= 8
    # GUI screens drawn on the 2D layer (2026-11-26 overhaul, measured with GDL_HUD_TEXTURE_TRACE on the coin ->
    # initials -> character sheet replay): the character-select tabs, select columns, shop, hiscore tables, boss stats,
    # character build, bios, credits, warning. Not the 3D scene sets (maps, worldsel, lvladv, retire, contest).
    if any(d.startswith('/players/sel/') or d.startswith('/players/sel_lr/') for d in dirs):
        return True
    if {d.split('/')[1] for d in dirs} & GUI_DIRS:
        return r['width'] >= 8 and r['height'] >= 8
    if any(d.startswith('/players/') for d in dirs):
        return r['fmt'] == 11 and size in ((128, 64), (128, 16))
    if r['key'] in POWERUP_HUD:                   # timed-level hourglass, sand and both stream frames
        return True
    if any(d.startswith('/monsters/') for d in dirs):
        return r['fmt'] == 9 and size == (256, 64)
    return False


def gui_record(r):
    """The 2026-11-26 GUI additions and the boss bars (cut-out silhouettes are traced for these)."""
    dirs = r['dirs']
    return (any(d.startswith('/players/sel') for d in dirs) or bool({d.split('/')[1] for d in dirs} & GUI_DIRS)
            or (any(d.startswith('/monsters/') for d in dirs) and r['fmt'] == 9 and (r['width'], r['height']) == (256, 64)))


def family(r):
    """Textures sharing one painted frame: the select columns and the shop, grouped by directory set and size."""
    tops = tuple(sorted({d.split('/')[1] for d in r['dirs']}))
    if not set(tops) & {'select', 'shop', 'shop_lr'}:
        return None
    return (tops, r['width'], r['height'])


def feather_join(img, row, reach=3):
    """The column art's lighter backdrop stops dead at the join with the darker grille piece (a hard line on the arcade
    too). Cross-fade the art over `reach` texels either side of `row` with a vertical gaussian, leaving the painted metal
    (the pillars run straight through) untouched."""
    f = img.astype(np.float32)
    k = np.exp(-0.5 * (np.arange(-6, 7) / 2.0) ** 2); k /= k.sum()
    p = np.pad(f, ((6, 6), (0, 0), (0, 0)), mode='edge')
    blur = sum(k[i] * p[i:i + f.shape[0]] for i in range(len(k)))
    out = f.copy()
    metal = hd_hud_metal.metal_mask(f[..., :3])
    for y in range(max(0, row - reach), min(f.shape[0], row + reach)):
        w = (1 - abs(y + 0.5 - row) / (reach + 0.5)) * (1 - metal[y])
        out[y, :, :3] = f[y, :, :3] * (1 - w[:, None]) + blur[y, :, :3] * w[:, None]
    return out.round().astype(np.uint8)


def map_layouts(rows, src_of):
    """[[(key, x, y) x 4], ...]: each level map (/maps/levelXN) as the game draws it, a 512 x 384 sheet of two 256 x 256
    tiles over two 256 x 128 tiles (measured on the Sky map with a colour-coded pack). A level stores up to three of each
    size (the extra ones are other sheets); the placement whose four seams continue best wins (mean absolute RGB step)."""
    import itertools
    out = []
    levels = sorted({d for r in rows.values() for d in r['dirs'] if d.startswith('/maps/level')})
    for lv in levels:
        opaque = lambda k: (src_of(k)[..., 3] > 0).mean() > 0.97     # the spare sheets are cut-out text, not map art
        big = [k for k, r in rows.items() if lv in r['dirs'] and (r['width'], r['height']) == (256, 256) and opaque(k)]
        low = [k for k, r in rows.items() if lv in r['dirs'] and (r['width'], r['height']) == (256, 128) and opaque(k)]
        if len(big) < 2 or len(low) < 2:
            continue
        im = {k: src_of(k)[..., :3].astype(np.float32) for k in big + low}
        step = lambda a, b: float(np.abs(a - b).mean())
        best = None
        for tl, tr in itertools.permutations(big, 2):
            for bl, br in itertools.permutations(low, 2):
                c = (step(im[tl][:, -1], im[tr][:, 0]) + step(im[bl][:, -1], im[br][:, 0])
                     + step(im[tl][-1], im[bl][0]) + step(im[tr][-1], im[br][0]))
                if best is None or c < best[0]:
                    best = (c, [(tl, 0, 0), (tr, 256, 0), (bl, 0, 256), (br, 256, 256)])
        if best[0] < 60:                          # the Sky map's true layout scores 31 (painted content crosses the seams)
            out.append(best[1])
    return out


def stacked_pairs(rows, src_of, limit=25.0):
    """{key: (top, bottom)} for the select columns: each tall column image (W x 256) and the grille piece (W x 64) drawn
    right under it, matched 1:1 by how well the top's last row continues into the bottom's first row (greedy on the
    mean absolute RGB difference over the used columns). Upscaling each pair as one image keeps the join seamless."""
    out = {}
    for w in (128, 64):
        tops = [k for k, r in rows.items() if '/select' in r['dirs'] and (r['width'], r['height']) == (w, 256)]
        bots = [k for k, r in rows.items() if '/select' in r['dirs'] and (r['width'], r['height']) == (w, 64)]
        used = 112 if w == 128 else 64
        last = {k: src_of(k)[-1, :used, :3].astype(np.float32) for k in tops}
        first = {k: src_of(k)[0, :used, :3].astype(np.float32) for k in bots}
        cand = sorted((float(np.abs(last[t] - first[b]).mean()), t, b) for t in tops for b in bots)
        for d, t, b in cand:
            if d > limit:
                break
            if t not in out and b not in out:
                out[t] = out[b] = (t, b)
    return out


def bleed(rgba):
    a = rgba[..., 3] > 0
    rgb = rgba[..., :3].astype(np.float32)
    if a.all() or not a.any():
        return rgb
    out = rgb.copy(); filled = a.copy()
    ring = lambda x: sum(np.roll(np.roll(x, dy, 0), dx, 1) for dy in (-1, 0, 1) for dx in (-1, 0, 1))
    for _ in range(256):
        if filled.all():
            break
        s = ring(out * filled[..., None]); n = ring(filled.astype(np.float32))
        new = (~filled) & (n > 0)
        out[new] = s[new] / n[new][:, None]
        filled |= new
    return out


def gauss(a, r):
    """Separable gaussian (sigma r), edges replicated."""
    k = np.exp(-0.5 * (np.arange(-3 * int(np.ceil(r)), 3 * int(np.ceil(r)) + 1) / r) ** 2); k /= k.sum(); n = len(k) // 2
    p = np.pad(a.astype(np.float32), ((n, n), (n, n), (0, 0)), mode='edge')
    p = sum(k[i] * p[i:i + a.shape[0]] for i in range(len(k)))
    return sum(k[i] * p[:, i:i + a.shape[1]] for i in range(len(k)))


class Upscaler:
    def __init__(self, models):
        import torch
        from spandrel import ModelLoader
        path = Path(models) / MODEL
        if hashlib.sha256(path.read_bytes()).hexdigest() != MODEL_SHA256:
            raise SystemExit(f'{path}: unexpected SHA-256')
        self.torch = torch
        d = ModelLoader().load_from_file(str(path)).to('cuda').eval()
        self.m = d.model if hasattr(d, 'model') else d

    def __call__(self, rgb_u8, pad=8):
        t = self.torch
        with t.inference_mode():
            x = t.from_numpy(rgb_u8).permute(2, 0, 1)[None].float().div(255).to('cuda')
            x = t.nn.functional.pad(x, (pad, pad, pad, pad), mode='replicate')
            y = self.m(x).clamp(0, 1)[0, :, pad * 4:-pad * 4, pad * 4:-pad * 4]
            return y.permute(1, 2, 0).float().cpu().numpy() * 255.0


def lettering(src):
    """Glyph art (fonts, digits, labels, nameplates): a two-level alpha, at most four colour clusters, mostly empty.
    Returns the opaque colours sorted dark to light, or None."""
    alpha = src[..., 3]
    if src.shape[1] < 32 or not set(np.unique(alpha)) <= {0, 255} or (alpha > 0).mean() > 0.6:
        return None
    op = src[alpha == 255][:, :3]
    if not len(op) or len(np.unique(op // 24, axis=0)) > 4:
        return None
    lum = op.astype(np.float32) @ np.float32([0.299, 0.587, 0.114])
    return op[lum <= np.percentile(lum, 5)].mean(0), op[lum >= np.percentile(lum, 95)].mean(0)


def morph(x, f, r):
    """Greyscale dilation (f=np.max) or erosion (np.min) with a (2r+1) square, edges replicated."""
    p = np.pad(x, r, mode='edge')
    return f([p[dy:dy + x.shape[0], dx:dx + x.shape[1]] for dy in range(2 * r + 1) for dx in range(2 * r + 1)], axis=0)


def scale2x(v):
    """EPX / Scale2x on packed RGBA words: exact pixel-art doubling, never blends, keeps every stroke and counter."""
    p = np.pad(v, 1, mode='edge')
    E, B, H, D, F = p[1:-1, 1:-1], p[:-2, 1:-1], p[2:, 1:-1], p[1:-1, :-2], p[1:-1, 2:]
    ok = (B != H) & (D != F)
    out = np.empty((v.shape[0] * 2, v.shape[1] * 2), np.uint32)
    out[0::2, 0::2] = np.where(ok & (D == B), D, E); out[0::2, 1::2] = np.where(ok & (B == F), F, E)
    out[1::2, 0::2] = np.where(ok & (D == H), D, E); out[1::2, 1::2] = np.where(ok & (H == F), F, E)
    return out


def epx4(src):
    """Scale2x three times (8x) then a premultiplied 2 x 2 box down to 4x: the pixel-art shape with anti-aliased edges."""
    s = src.copy(); s[s[..., 3] == 0] = 0
    v = np.ascontiguousarray(s).view(np.uint32)[..., 0]
    for _ in range(3):
        v = scale2x(v)
    x = v.view(np.uint8).reshape(v.shape[0], v.shape[1], 4).astype(np.float32)
    pm = np.concatenate([x[..., :3] * x[..., 3:] / 255.0, x[..., 3:]], 2)
    pm = pm.reshape(pm.shape[0] // 2, 2, pm.shape[1] // 2, 2, 4).mean((1, 3))
    a = pm[..., 3]
    rgb = np.where(a[..., None] > 0, pm[..., :3] * 255.0 / np.maximum(a, 1e-6)[..., None], 0)
    return rgb, a


def intensity_font(src):
    """Anti-aliased font atlases stored as intensity (RGB equals alpha, graded coverage, mostly empty)."""
    a = src[..., 3].astype(int)
    return (src.shape[1] >= 64 and len(np.unique(a)) > 2 and (a > 0).mean() < 0.6 and (a == 255).any()
            and all(np.abs(src[..., c].astype(int) - a).max() <= 2 for c in range(3)))


def marker_column(src):
    """Font atlases baked with a row-height marker: column 0 solid white over each glyph row (one-texel gaps between
    rows), column 1 empty. It is never drawn on purpose, but glyph cells start next to it, so the game's bilinear sample
    at a cell's left edge picks it up. At 4x/8x the marker is several output pixels wide and shows as a white line left
    of every letter (the name-entry letters). True for those atlases."""
    a = src[..., 3]
    c0 = a[:, 0]
    return (intensity_font(src) and not a[:, 1].any() and set(np.unique(c0).tolist()) <= {0, 255}
            and (c0 == 255).mean() >= 0.4 and int(np.count_nonzero(np.diff((c0 > 0).astype(int)) == 1)) >= 2)


def clear_marker(src, out):
    """Remove the marker from the HD image: source columns 0..1.5 (column 1 is empty in the source, so only the marker
    and its upsampling spill go). The source keeps it: hd_hud_text's atlas segmentation counts it as the first run."""
    if marker_column(src):
        out = out.copy()
        out[:, :out.shape[1] * 3 // (2 * src.shape[1])] = 0
    return out


def crisp_coverage(src):
    """Coverage magnification: the coverage upsampled smoothly to 8x, re-thresholded to a crisp edge, boxed down to 4x
    (one-pixel anti-aliasing). Written back as intensity (RGB = alpha) like the original."""
    h, w = src.shape[:2]
    c8 = np.asarray(Image.fromarray(src[..., 3].astype(np.float32), 'F').resize((w * 8, h * 8), Image.BICUBIC)) / 255.0
    c8 = smoothstep(0.32, 0.47, c8)
    c4 = c8.reshape(h * 4, 2, w * 4, 2).mean((1, 3)) * 255.0
    return np.dstack([c4, c4, c4, c4])


def smooth_mask(m):
    """A binary pixel mask redrawn as clean anti-aliased contours at 4x: EPX three times (8x, exact pixel-art shape, stairs
    become diagonals), a small gaussian that rounds the remaining one-step jags, a hard re-threshold, then a 2 x 2 box
    down to 4x for a one-pixel anti-aliased edge. Deterministic: no invented strokes, holes or texture."""
    v = m.astype(np.uint32)
    for _ in range(3):
        v = scale2x(v)
    f = gauss(v.astype(np.float32)[..., None], 2.2)[..., 0]
    f = smoothstep(0.42, 0.58, f)
    return f.reshape(f.shape[0] // 2, 2, f.shape[1] // 2, 2).mean((1, 3))


def vector_glyph(src, dark, light):
    """Lettering rebuilt from its pixel shape: flat colours, the outline (dark) and fill (light) as two smooth masks."""
    shape = src[..., 3] > 0
    lw = np.float32([0.299, 0.587, 0.114])
    span = float(np.dot(light - dark, lw))
    a = smooth_mask(shape)
    if abs(span) < 24:
        rgb = np.broadcast_to((dark + light) / 2, a.shape + (3,)).copy()
    else:
        lum = src[..., :3].astype(np.float32) @ lw
        fill = shape & (lum >= float(np.dot(dark, lw)) + span / 2)
        p = np.pad(fill, 1)
        n = sum(p[1 + dy:p.shape[0] - 1 + dy, 1 + dx:p.shape[1] - 1 + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dy or dx)
        fill |= shape & (n >= 6)                       # lone dark specks inside a fill are shading noise, not outline
        fill &= ~(n <= 1)                              # lone light specks in the outline likewise
        t = np.minimum(smooth_mask(fill), a)
        rgb = dark + (light - dark) * t[..., None]
    # Digit strips (ten equal cells, glyphs touching their cell edges): the game samples each cell bilinearly up to its
    # edge, so the neighbouring digit's first column bleeds in as a thin line (on the arcade texture too). Clearing the
    # one 4x column either side of every cell boundary (a quarter of a source texel) removes it.
    used = np.nonzero(shape.any(0))[0]
    width = int(used[-1]) + 1 if len(used) else 0
    if src.shape[0] <= 16 and width and used[0] == 0 and width % 10 == 0:
        for j in range(1, 11):
            x = 4 * j * (width // 10)
            a[:, max(0, x - 1):x + 1] = 0
    return np.dstack([rgb, a * 255.0])


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def enhance(up, src):
    h, w = src.shape[:2]
    glyph = lettering(src)
    rgb = up(np.clip(bleed(src), 0, 255).round().astype(np.uint8))
    base = np.asarray(Image.fromarray(np.dstack([bleed(src).round().astype(np.uint8), src[..., 3]]), 'RGBA')
                      .resize((w * 4, h * 4), Image.LANCZOS))[..., :3].astype(np.float32)
    rgb = rgb + gauss(base, 4.0) - gauss(rgb, 4.0)                       # colour lock: low band from the original
    alpha = src[..., 3]
    if glyph is not None:
        return np.clip(vector_glyph(src, *glyph), 0, 255).round().astype(np.uint8)
    if intensity_font(src):
        return np.clip(crisp_coverage(src), 0, 255).round().astype(np.uint8)
    if False:
        # lettering: one clean anti-aliased edge (about 1.5 px at 4x) instead of the model's soft coverage, and the
        # glyph's own colours (a flat fill, or the fill / outline ramp sharpened) instead of mixed greys
        # The model's smooth contour may not wander more than 2 px (half a source texel) from the exact pixel-art shape
        # (EPX): thin strokes cannot merge, counters cannot fill, interiors cannot open holes.
        ref_rgb, ref_a = epx4(src)
        a = up(np.repeat(alpha[..., None], 3, 2)).mean(2)
        a = np.clip(a, morph(ref_a, np.min, 2), morph(ref_a, np.max, 2))
        a = gauss(a[..., None], 1.6)[..., 0]                               # one-texel stairs become straight diagonals
        a = smoothstep(0.38, 0.62, a / 255.0) * 255.0
        dark, light = glyph
        lw = np.float32([0.299, 0.587, 0.114])
        span = float(np.dot(light - dark, lw))
        if abs(span) < 24:
            rgb = np.broadcast_to((dark + light) / 2, rgb.shape).copy()
        else:
            t = (rgb @ lw - float(np.dot(dark, lw))) / span
            tr = np.where(ref_a > 0, (ref_rgb @ lw - float(np.dot(dark, lw))) / span, t)
            t = np.clip(t, morph(tr, np.min, 2), morph(tr, np.max, 2))         # same 2 px leash for fill vs outline
            rgb = dark + (light - dark) * smoothstep(0.3, 0.7, t)[..., None]
    elif (alpha < 255).any():
        a = up(np.repeat(alpha[..., None], 3, 2)).mean(2)
        if set(np.unique(alpha)) <= {0, 255}:
            a = (a - 128.0) * 1.6 + 128.0                                # cut-out: firm edge
        hole = np.asarray(Image.fromarray(alpha).resize((w * 4, h * 4), Image.BILINEAR)) == 0
        a[hole] = 0
    else:
        a = np.full((h * 4, w * 4), 255.0)
    return np.dstack([np.clip(rgb, 0, 255), np.clip(a, 0, 255)]).round().astype(np.uint8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--catalog', type=Path, required=True)
    ap.add_argument('--models', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--keys', type=Path)
    a = ap.parse_args()
    rows = {r['key']: r for r in json.loads((a.catalog / 'catalog.json').read_text(encoding='utf-8'))}
    if a.keys:
        keys = [k.split()[0] for k in a.keys.read_text(encoding='utf-8').split('\n') if k.strip()]
    else:
        keys = [k for k, r in rows.items() if hud_record(r) and k not in JAPANESE]
    a.out.mkdir(parents=True, exist_ok=True)
    up = Upscaler(a.models)
    done = []
    cache = a.out.parent / (a.out.name + '_model4x')                # the model images, reused by the frame consensus
    cache.mkdir(exist_ok=True)
    src_of = lambda k: np.asarray(Image.open(a.catalog / 'originals' / f'{k}.png').convert('RGBA'))

    group_of = {}                                 # key -> (tag, canvas w, h, [(key, x, y)]): textures drawn as one picture
    for k, (t, b) in stacked_pairs(rows, src_of).items():
        group_of[k] = ('stack', 0, [(t, 0, 0), (b, 0, rows[t]['height'])])
    for tiles in map_layouts(rows, src_of):
        for m, _, _ in tiles:
            group_of.setdefault(m, ('maplabel', 1, tiles))   # a tile shared by several levels keeps its first level's sheet

    def base(k):
        if k in group_of:                         # upscaled as one image and split again: no seams between the pieces
            tag, kind, tiles = group_of[k]
            p = cache / f'{k}_{tag}.png'
            if not p.exists():
                srcs = {m: src_of(m) for m, _, _ in tiles}
                W = max(x + srcs[m].shape[1] for m, x, _ in tiles); H = max(y + srcs[m].shape[0] for m, _, y in tiles)
                canvas = np.zeros((H, W, 4), np.uint8)
                for m, x, y in tiles:                # alpha-over in draw order (later pieces are drawn over earlier ones)
                    h, w = srcs[m].shape[:2]
                    a = srcs[m][..., 3:4].astype(np.float32) / 255.0
                    reg = canvas[y:y + h, x:x + w].astype(np.float32)
                    canvas[y:y + h, x:x + w] = (srcs[m] * a + reg * (1 - a)).round().astype(np.uint8)
                labels = []
                if kind == 0:
                    canvas = feather_join(canvas, tiles[1][2])
                else:                             # level map: old lettering out before upscaling, set anew after
                    labels = hd_hud_maps.plan(canvas, hd_hud_maps.realm_of(rows[tiles[0][0]]['dirs']))
                    canvas = hd_hud_maps.remove(canvas, labels)
                e = hd_hud_maps.draw(enhance(up, canvas), labels)
                for m, x, y in tiles:
                    q = cache / f'{m}_{tag}.png'
                    if not q.exists():
                        h, w = srcs[m].shape[:2]
                        piece_ = np.ascontiguousarray(e[4 * y:4 * (y + h), 4 * x:4 * (x + w)])
                        Image.fromarray(piece_, 'RGBA').save(q)
            return np.asarray(Image.open(p).convert('RGBA'))
        p = cache / f'{k}.png'
        if not p.exists():
            Image.fromarray(enhance(up, src_of(k)), 'RGBA').save(p)
        return np.asarray(Image.open(p).convert('RGBA'))

    import hd_select_finish
    import hd_gameplay_finish
    import hd_gameplay_details
    import hd_hud_shop_panels, hd_hud_shop_scroll
    fam_of = {k: family(rows[k]) for k in set(keys) if family(rows[k])}
    frames = {}
    finish_select_center = False
    select_bases = []
    for k in sorted(set(keys)):
        if (a.out / f'{k}.png').exists():
            done.append(k); continue
        src = src_of(k)
        cov8 = None
        if k in hd_hud_text.ATLAS:
            c8 = np.asarray(Image.fromarray(src[..., 3].astype(np.float32), 'F').resize((src.shape[1] * 8, src.shape[0] * 8), Image.BICUBIC))
            cov8 = smoothstep(0.32, 0.47, c8 / 255.0)
        out = None
        portrait = PORTRAIT_DIR / f'{k}.png'                # Hall of Legends portraits: SDXL repaint, 8x (hd_hud_portraits.py)
        if not portrait.exists():
            portrait = BIO_DIR / f'{k}.png'
        if not portrait.exists():
            portrait = SELECT_DIR / f'{k}.png'
        if portrait.exists():
            out = np.asarray(Image.open(portrait).convert('RGBA'))
        if out is None:
            out = hd_hud_text.real_text(k, src, cov8)      # lettering set in real fonts, 8x
        if out is None:
            out = hd_hud_parts.part(k, src)                # bars, glow, flasks, key: redrawn, 8x
        if out is None:
            out = hd_hud_logo.custom(k, src.shape, bleed)  # player-supplied art (assets/hud_custom), 8x
        if out is None and k in hd_hud_logo.LOGO:          # menu/attract logo: model 16x supersampled to 8x
            out = hd_hud_logo.logo(up, src, bleed, gauss)
        if out is None:
            out = base(k)
            if k in hd_hud_frames.PIECES:               # bottom-HUD metalwork: cut from the one master design, 8x
                out = hd_hud_metal.piece(k, out, base('2d6b8a5406834e28') if hd_hud_frames.PIECES[k][0] == 'skull' else None)
                out = hd_hud_skull_jaw.apply(k, out)       # the centre skull's painted lower jaw
                out = hd_hud_panel_bg.apply(k, out)        # SDXL-enhanced background behind the frame
            elif k in hd_hud_cards.CARDS:              # shop item cards: lettering set in a real font, 8x
                out = hd_hud_cards.card(k, src, out)
            elif k in hd_hud_trace.STEEL_BANDS:         # select-tab band: the master's steel, 8x
                out = hd_hud_trace.steel_band(src, out)
            elif k in hd_hud_trace.SCROLLS:             # in-game hint banner: clean redrawn parchment, 8x
                out = hd_hud_trace.scroll(src, out)
            elif k in fam_of and TRACE_FAMILY_FRAMES:   # experimental, off: traced frames came out lumpy (see docs)
                f = fam_of[k]
                if f not in frames:
                    members = sorted(m for m, r in rows.items() if family(r) == f)
                    frames[f] = hd_hud_trace.family_frame([base(m) for m in members])
                if frames[f] is not None:
                    out = hd_hud_trace.framed(out, frames[f])
            if gui_record(rows[k]):                     # cut-out GUI art: traced silhouette
                out = hd_hud_trace.crisp_alpha(src, out)
        if k == hd_hud_skull_jaw.BAND:                 # select centre band: the repainted skull jaw (whole texture)
            out = hd_hud_skull_jaw.apply(k, out)
            finish_select_center = True
        out = hd_hud_tally.apply(k, out, src)          # tally / shop page redraws (SDXL skull, piles, wraith; tally font), 4x
        out = hd_select_finish.apply(k, out)
        out = hd_gameplay_finish.apply(k, out)
        out = hd_gameplay_details.apply(k, out, src, rows[k])
        out = hd_hud_shop_panels.apply(k, out)          # tally/shop columns and bases: slate HUD surface
        out = hd_hud_shop_scroll.apply(k, out, src)     # shop panel parchment scroll (3 pieces) + steel selection cursor
        dirs = rows[k]['dirs']
        if '/select' in dirs and '/shop' not in dirs and src.shape[:2] in ((256, 128), (64, 128), (256, 64), (64, 64)):
            out = hd_select_finish.portrait_grade(out, base=src.shape[0] == 64)
        if src.shape[:2] == (64, 128) and '/select' in dirs:
            select_bases.append(k)
        out = clear_marker(src, out)                   # font row-height marker column: never drawn, bled in as a line
        assert out.shape[:2] in ((src.shape[0] * 4, src.shape[1] * 4), (src.shape[0] * 8, src.shape[1] * 8))
        Image.fromarray(out, 'RGBA').save(a.out / f'{k}.png', optimize=True)
        done.append(k)
        print(k, src.shape[1], src.shape[0], flush=True)
    grille_path = a.out / f'{hd_select_finish.PLAYER_BAND}.png'
    if select_bases and grille_path.is_file():
        with Image.open(grille_path) as image:
            grille = hd_select_finish.grille_backing(np.asarray(image.convert('RGBA')))
        for k in select_bases:
            path = a.out / f'{k}.png'
            with Image.open(path) as image:
                joined = hd_select_finish.portrait_base_join(np.asarray(image.convert('RGBA')), grille)
            Image.fromarray(joined, 'RGBA').save(path, optimize=True)
    if finish_select_center:
        band = a.out / f'{hd_select_finish.CENTER_BAND}.png'
        with Image.open(band) as image:
            joined = hd_select_finish.finish_center(np.asarray(image.convert('RGBA')), a.out)
        Image.fromarray(joined, 'RGBA').save(band, optimize=True)
    # Full-screen HUD pages finished by tools/textures/hd_scene_*.py (contest / contest2 sweepstakes pages):
    # build/hdscene/<set>/final/hud/<key>.png at 4x, taken as they are.
    import shutil
    for f in sorted((Path(__file__).resolve().parents[2] / 'build/hdscene').glob('*/final/hud/*.png')):
        shutil.copy2(f, a.out / f.name)
        if f.stem not in done:
            done.append(f.stem)
    if not a.keys:
        from hd_stage_hud import textures as stage_textures
        for key, image in stage_textures():
            image.save(a.out / f'{key}.png', optimize=True)
            if key not in done:
                done.append(key)
    (a.out / 'index.txt').write_bytes(''.join(f'{k} png\n' for k in done).encode())
    (a.out / 'manifest.json').write_bytes(json.dumps({'model': MODEL, 'model_sha256': MODEL_SHA256, 'scale': 4,
                                                       'textures': len(done)}, indent=1).encode())
    (a.out / 'ATTRIBUTION.md').write_bytes((
        '# HUD texture HD pack - attribution\n\nGenerated offline from the player\'s own game textures (no original files are '
        'included):\n\n- 4x-UltraSharpV2 (Kim2091, CC BY-NC-SA 4.0, https://huggingface.co/Kim2091/UltraSharpV2) - DAT2 '
        'super-resolution\n\nEach image is colour-locked to its source (low frequencies come from the original).\n').encode())
    print('textures', len(done))


if __name__ == '__main__':
    main()
