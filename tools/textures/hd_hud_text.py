"""HUD lettering set in real fonts (docs/HD_HUD_TEXTURES.md): nameplates, GOLD / HEALTH / LEVEL, the digit strips and
the letters and digits of the small HUD font, drawn at 8x inside the cells the game already samples.

Fonts (SIL Open Font License, --fonts folder): New Rocker for every role (GOTHIC; Cinzel / Bebas Neue / PT Serif until 2026-11-27).
real_text(key, src) returns an RGBA uint8 array at 8x, or None when the texture is not lettering it knows.
"""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

S = 8
FONTS = Path('D:/Arcade/AI/upscalers/fonts_fantasy')
# Every HUD role in one dark gothic face (user 2026-11-27: Cinzel / Bebas / PT Serif looked boring): New Rocker (SIL OFL),
# the face of the select columns' PLAYER header.
GOTHIC = 'NewRocker-Regular.ttf'
# The small HUD font (INSERT COINS, BUY HEALTH, realm names, CREDITS, hint banners): Metal Mania (SIL OFL); New Rocker's
# swash N / J / A read as 'IN SERT' and 'IOIN' at that size.
GOTHIC_BODY = 'MetalMania-Regular.ttf'
HERO_DISPLAY = Path(__file__).resolve().parents[2] / 'third_party/fonts/pirata_one/PirataOne-Regular.ttf'
HUD_NUMBERS = HERO_DISPLAY.parents[1] / 'grenze_gotisch/GrenzeGotisch-Variable.ttf'
NAMES = {'f3be3b6ea15b4aa1': 'Archer', 'f460173dd95d2805': 'Dwarf', '808472fb5bfdbe40': 'Falconess', '4431dff4d2e54dce': 'Hyena',
         '32a46ed80f59c5f1': 'Jackal', '24d235f143f20d0a': 'Jester', '42fa21e222282535': 'Knight', 'ce4511f0753c67fd': 'Medusa',
         '2c078db66ef2dd7d': 'Minotaur', '63eada1b8a55a4f9': 'Ogre', 'cc2a01dbec61746b': 'Sorceress', '925261c5cc677fb1': 'Tigress',
         '23dd413e41b5940b': 'Unicorn', 'f692ed1fb996b664': 'Valkyrie', '8d6c61b6538565a8': 'Warrior', '00ed4103ef7d9425': 'Wizard'}
LABELS = {'3f90b5959c4a5091': 'GOLD', '44d9214bf08861f1': 'HEALTH', '79fb6900e8bfcfd1': 'LEVEL'}
DIGITS = {'74b24a99529d743d': 8, '893683c330f66019': 7, 'cd6e16ece971cf3d': 8, '6bbe9ff281ee9431': 7, 'c9fea1eb2d3bb6f5': 8}  # cell width
ATLAS = {'83d7261cdd0572cd', '7c92eae781aa6335'}
ATLAS_ROWS = ['ABCDEFGHI', 'JKLMNOPQR', 'STUVWXYZ\u00d1', '0123456789', 'abcdefghi', 'jklmnopqr', 'stuvwxyz\u00f1']
DESCENDERS = set('gjpqy')


def font(name, size, wght=None):
    f = ImageFont.truetype(str(FONTS / name), size)
    if wght and name not in (GOTHIC, GOTHIC_BODY):                   # weight axis: variable fonts only (New Rocker has one weight)
        f.set_variation_by_axes([wght])
    return f


def cap_size(name, wght, cap_px, ref='H'):
    """Font size whose `ref` glyph is cap_px tall."""
    f = font(name, 400, wght)
    x0, y0, x1, y1 = f.getbbox(ref, anchor='ls')
    return max(4, int(round(400 * cap_px / (y1 - y0))))


def masks(text, f, stroke):
    """(fill mask, fill+outline mask, baseline row) as float arrays cropped to the outlined ink."""
    x0, y0, x1, y1 = f.getbbox(text, anchor='ls', stroke_width=stroke)
    w, h = x1 - x0 + 2, y1 - y0 + 2
    out = []
    for sw in (0, stroke):
        m = Image.new('L', (w, h), 0)
        ImageDraw.Draw(m).text((1 - x0, 1 - y0), text, font=f, fill=255, anchor='ls', stroke_width=sw, stroke_fill=255)
        out.append(np.asarray(m, np.float32) / 255.0)
    return out[0], out[1], 1 - y0


def resize(m, w, h):
    return np.asarray(Image.fromarray((m * 255).astype(np.uint8), 'L').resize((max(1, w), max(1, h)), Image.LANCZOS), np.float32) / 255.0


def paste(canvas_fill, canvas_full, fill, full, x, y):
    """Max-composite the masks at (x, y), clipped to the canvas."""
    H, W = canvas_full.shape
    h, w = full.shape
    x0, y0, x1, y1 = max(0, x), max(0, y), min(W, x + w), min(H, y + h)
    if x1 <= x0 or y1 <= y0:
        return
    sl = (slice(y0, y1), slice(x0, x1)); gl = (slice(y0 - y, y1 - y), slice(x0 - x, x1 - x))
    canvas_fill[sl] = np.maximum(canvas_fill[sl], fill[gl]); canvas_full[sl] = np.maximum(canvas_full[sl], full[gl])


def colourise(fill, full, top, bottom, y0, y1):
    """RGBA: a vertical top -> bottom colour ramp between rows y0..y1 inside the glyph, a black outline around it."""
    H, W = full.shape
    t = np.clip((np.arange(H, dtype=np.float32) - y0) / max(1, y1 - y0), 0, 1)[:, None, None]
    col = np.float32(top) * (1 - t) + np.float32(bottom) * t
    rgb = np.broadcast_to(col, (H, W, 3)) * np.where(full > 0, fill / np.maximum(full, 1e-6), 0)[..., None]
    return np.dstack([rgb, full * 255.0]).clip(0, 255).round().astype(np.uint8)


def fit_word(text, name, wght, box_w, box_h, stroke, tracking=0):
    """The word as masks no larger than box_w x box_h (uniform size; a last few percent by horizontal squeeze)."""
    size = cap_size(name, wght, box_h - 2 * stroke)
    while True:
        f = font(name, size, wght)
        fill, full, base = masks(text, f, stroke)
        if full.shape[0] <= box_h and full.shape[1] <= box_w * 1.06:
            break
        size -= 1
    if full.shape[1] > box_w:
        fill, full = resize(fill, box_w, fill.shape[0]), resize(full, box_w, full.shape[0])
    return fill, full


def nameplate(text, src):
    h, w = src.shape[:2]
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    # one size for every character name: the longest (Sorceress, Falconess) sets it
    stroke = 6
    box_w, box_h = 100 * S, h * S - 4
    size, baseline = name_style(box_w, box_h, stroke)
    f = font(HERO_DISPLAY, size)
    fill, full, ink_baseline = masks(text, f, stroke)
    fill, full = resize(fill, round(fill.shape[1] * NAME_SQUEEZE), fill.shape[0]), resize(full, round(full.shape[1] * NAME_SQUEEZE), full.shape[0])
    x = 56 * S - full.shape[1] // 2
    x = min(max(x, 2), w * S - full.shape[1] - 2)
    y = (h * S - box_h) // 2 + baseline - ink_baseline
    paste(cf, cu, fill, full, x, y)
    return colourise(cf, cu, (255, 241, 210), (226, 191, 133), y + stroke, y + full.shape[0] - stroke)


# G_PASSPORT_MODELS order (0..25): stage_messages indices 65..90 (a31e5e1ec7000041..5a).
SECRET_NAMES = (
    'Ice General', 'SM Dwarf', 'Stick Figure', 'Cap Head', 'Punk',
    'Battle General', 'Ninja', 'Employee Stig', 'Waitress', 'Ex Employee Chris',
    'Football Player', 'Man With Mace', 'Manager Mike', 'Karate Steve',
    'Bathrobe Valkyrie', 'General Death', 'Schoolgirl', 'Cheerleader',
    'Castle General', 'Mountain General', 'Rat', 'Evil Wizard', 'Evil Wizard',
    'Desert General', 'Sky General', 'Sumner',
)
SECRET_NAMEPLATE_BASE = 65


def secret_nameplate(text, max_ink_w=368):
    """128x16 @ 8x (1024x128) nameplate matching nameplate(), scaled down when needed to fit between key and potion."""
    h, w = 16, 128
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    stroke = 6
    box_w, box_h = 100 * S, h * S - 4
    size, baseline = name_style(box_w, box_h, stroke)
    cur_size = size
    while True:
        cur_stroke = max(4, round(stroke * cur_size / size))
        f = font(HERO_DISPLAY, cur_size)
        fill, full, ink_baseline = masks(text, f, cur_stroke)
        rw = round(full.shape[1] * NAME_SQUEEZE)
        if (rw <= max_ink_w and full.shape[0] <= box_h) or cur_size <= 24:
            break
        cur_size -= 2
    fill = resize(fill, min(rw, max_ink_w), fill.shape[0])
    full = resize(full, min(rw, max_ink_w), full.shape[0])
    x = 56 * S - full.shape[1] // 2
    x = min(max(x, 2), w * S - full.shape[1] - 2)
    if cur_size == size:
        y = (h * S - box_h) // 2 + baseline - ink_baseline
    else:
        y = (h * S - full.shape[0]) // 2
    paste(cf, cu, fill, full, x, y)
    return colourise(cf, cu, (255, 241, 210), (226, 191, 133), y + cur_stroke, y + full.shape[0] - cur_stroke)


_NAME_SIZE = {}
# The game draws the 128 x 16 nameplate about 13 texels tall (measured: 4.65 px per texel down, 5.625 across at 2160p),
# so letters set at their natural width come out 1.2x too wide. Condensing them here restores the font's proportions
# on screen and leaves room for taller letters.
NAME_SQUEEZE = 0.83


def name_style(box_w, box_h, stroke):
    key = (box_w, box_h, stroke)
    if key not in _NAME_SIZE:
        size = cap_size(HERO_DISPLAY, None, box_h - 2 * stroke)
        while True:
            face = font(HERO_DISPLAY, size)
            bounds = [face.getbbox(name, anchor='ls', stroke_width=stroke) for name in NAMES.values()]
            ascent = 1 - min(y0 for _, y0, _, _ in bounds)
            descent = 1 + max(y1 for _, _, _, y1 in bounds)
            width = max(x1 - x0 + 2 for x0, _, x1, _ in bounds)
            if ascent + descent <= box_h and width * NAME_SQUEEZE <= box_w:
                break
            size -= 1
        _NAME_SIZE[key] = size, (box_h - ascent - descent) // 2 + ascent
    return _NAME_SIZE[key]


def ink_box(src):
    ys, xs = np.nonzero(src[..., 3] > 0)
    return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def label(text, src):
    h, w = src.shape[:2]
    x0, y0, x1, y1 = ink_box(src)
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    stroke = 4
    box_w = min((x1 - x0) * S + S, w * S - x0 * S)
    box_h = 5 * S + S // 4          # top-aligned and 5.25 texels tall: clear of the number drawn right under LEVEL
    fill, full = fit_word(text, HERO_DISPLAY, None, box_w, box_h, stroke)
    y = y0 * S
    x = round((x0 + x1) * S / 2 - full.shape[1] / 2)          # centred where the original word was centred
    x = min(max(x, 0), w * S - full.shape[1])
    paste(cf, cu, fill, full, x, y)
    return colourise(cf, cu, (255, 222, 159), (211, 155, 79), y + stroke, y + full.shape[0] - stroke)


def digits(cell, src):
    h, w = src.shape[:2]
    x0, y0, x1, y1 = ink_box(src)
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    box_h = (y1 - y0) * S
    stroke = 4 if box_h >= 96 else 3
    box_w = cell * S - S // 2                             # a quarter of a source texel clear either side: no bleed between cells
    size = cap_size(HUD_NUMBERS, 750, box_h - 2 * stroke, ref='0')
    f = font(HUD_NUMBERS, size, 750)
    widest = max(masks(c, f, stroke)[1].shape[1] for c in '0123456789')
    for i, c in enumerate('0123456789'):
        fill, full, _ = masks(c, f, stroke)
        if widest > box_w:                                 # the same squeeze for all ten
            nw = max(1, round(full.shape[1] * box_w / widest))
            fill, full = resize(fill, nw, fill.shape[0]), resize(full, nw, full.shape[0])
        if full.shape[0] != box_h:
            fill, full = resize(fill, fill.shape[1], box_h), resize(full, full.shape[1], box_h)
        cx = (i * cell) * S + cell * S // 2
        paste(cf, cu, fill, full, cx - full.shape[1] // 2, y0 * S)
    return colourise(cf, cu, (255, 255, 255), (255, 255, 255), 0, 1)


def segments(alpha):
    """[(y0, y1, [(x0, x1), ...]), ...]: rows of ink, each split at empty columns."""
    rows, out, y = (alpha > 0).any(1), [], 0
    while y < alpha.shape[0]:
        if rows[y]:
            y0 = y
            while y < alpha.shape[0] and rows[y]:
                y += 1
            cols, runs, x = (alpha[y0:y] > 0).any(0), [], 0
            while x < alpha.shape[1]:
                if cols[x]:
                    xs = x
                    while x < alpha.shape[1] and cols[x]:
                        x += 1
                    runs.append((xs, x))
                else:
                    x += 1
            out.append((y0, y, runs))
        else:
            y += 1
    return out


def atlas(src, coverage8, face=GOTHIC_BODY):
    """The small HUD font: letters and digits reset in PT Serif Bold inside their original cells; the punctuation rows keep
    the crisp coverage rendering (coverage8: that rendering at 8x, 0..1). Intensity texture: RGB = alpha, outline black."""
    alpha = src[..., 3]
    seg = segments(alpha)
    if len(seg) < 7 or any(len(seg[i][2]) != len(ATLAS_ROWS[i]) + 1 for i in range(7)):
        return None
    cf = coverage8.copy(); cu = coverage8.copy()
    stroke = 2
    cap = (seg[0][1] - seg[0][0]) * S
    # sized on 'O' (round letters overshoot the flat caps) with a quarter-texel margin: the game samples only the
    # original glyph cell, and ink above it was cut off (the tops of the hint banner's capitals)
    size = cap_size(face, None, cap - 2 * stroke - S // 4, ref='O')
    f = font(face, size)
    for (y0, y1, runs), chars in zip(seg[:7], ATLAS_ROWS):
        bottoms = [y0 + int(np.nonzero((alpha[y0:y1, a:b] > 0).any(1))[0].max()) + 1
                   for (a, b), ch in zip(runs[1:], chars) if ch not in DESCENDERS]
        bottom = max(set(bottoms), key=bottoms.count)          # the row's baseline: the commonest ink bottom
        for (x0, x1), c in zip(runs[1:], chars):
            cf[(y0 - 1) * S:(y1 + 1) * S, x0 * S - S // 2:x1 * S + S // 2] = 0
            cu[(y0 - 1) * S:(y1 + 1) * S, x0 * S - S // 2:x1 * S + S // 2] = 0
            fill, full, base = masks(c, f, stroke)
            box_w = (x1 - x0) * S + S
            below, above = full.shape[0] - base, base      # outlined ink below / above the baseline
            room_below, room_above = (y1 - bottom) * S + S // 2, (bottom - y0) * S - S // 8   # nothing above the cell
            if below > room_below:                         # descender: squash only the part under the baseline into the row
                nb = max(1, room_below)
                fill = np.vstack([fill[:base], resize(fill[base:], fill.shape[1], nb)])
                full = np.vstack([full[:base], resize(full[base:], full.shape[1], nb)])
            if above > room_above:                         # accent: squash only what rises over the row
                na = max(1, room_above)
                fill = np.vstack([resize(fill[:base], fill.shape[1], na), fill[base:]])
                full = np.vstack([resize(full[:base], full.shape[1], na), full[base:]])
                base = na
            y = bottom * S - base                          # baseline on the row's baseline
            # width of the arcade glyph's ink (+ outline): the game advances by the old glyph widths, so a glyph narrower
            # than its cell left gaps ("IN SERT") and a wider one crowded its neighbour
            tw = (x1 - x0) * S + 2 * stroke
            fill, full = resize(fill, tw, fill.shape[0]), resize(full, tw, full.shape[0])
            paste(cf, cu, fill, full, (x0 + x1) * S // 2 - full.shape[1] // 2, y)
    return np.dstack([cf * 255, cf * 255, cf * 255, cu * 255]).clip(0, 255).round().astype(np.uint8)


# Character-select sheet (/players/sel/<colour>): four 7-texel rows STRENGTH / SPEED / ARMOR / MAGIC (one highlighted,
# a flat saturated fill; the others a light-to-dark tint ramp), and the HEALTH tab with its two selector arrows.
STATS = {'5be2cd517dcd5150', 'c7e78ace8e14fe6a', '55e95550971e0752', '874d195854441eb3',
         '01017709733bcdd7', 'd2b59c9c1d49d8d9', '0b495cd6088991c2', '09283acada9a1095',
         'fa42484678b75ceb', '56054a6d5d946a35', '5e70e0d69b9f4e51', '6899004c51df7b03',
         '242b7b9a17193cf1', '1747d7b511e3f482', '8397677a699b010c', '6a6d3edf12867566'}
HEALTH_TABS = {'efa8184e8d0dc63e', '75a4e4126a07785f', 'e0a19aa06afe5595', 'c336981e26c7a48a'}
STAT_WORDS = ('STRENGTH', 'SPEED', 'ARMOR', 'MAGIC')
HEALTH_NUMBER_CENTRE = 24.0
# Character-sheet class name letters (A..Z, 6/6/5/5/4 per row) and the stat value digits (7-texel cells). Only the
# select screens draw them (the in-game HUD uses 74b24a99529d743d), so they are re-set to match the sheet's labels.
LETTER_SHEET = '34dc06b70351b39d'
LETTER_ROWS = ['ABCDEF', 'GHIJKL', 'MNOPQ', 'RSTUV', 'WXYZ']
STAT_DIGITS = '893683c330f66019'


def letter_sheet(src):
    """Each letter in Cinzel Black inside its original ink box (cap height = the row's ink height, centred, narrowed if
    wider). Intensity texture like the original: RGB = alpha."""
    h, w = src.shape[:2]
    alpha = src[..., 3]
    seg = segments(alpha)
    if [len(r) for _, _, r in seg] != [len(s) for s in LETTER_ROWS]:
        return None
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    stroke = 4
    for (y0, y1, runs), chars in zip(seg, LETTER_ROWS):
        # Keep a margin inside the original cells and retain the game's advances.
        cap = round((y1 - y0) * S * 0.92)
        f = font(HERO_DISPLAY, cap_size(HERO_DISPLAY, None, cap - 2 * stroke))
        for (x0, x1), c in zip(runs, chars):
            fill, full, _ = masks(c, f, stroke)
            ys = np.nonzero(full.any(1))[0]; fill, full = fill[ys.min():ys.max() + 1], full[ys.min():ys.max() + 1]
            box_w = (x1 - x0) * S
            nw = box_w                                     # the pixel letter's width: the game's fixed advances stay even
            fill, full = resize(fill, nw, cap), resize(full, nw, cap)
            paste(cf, cu, fill, full, round((x0 + x1) * S / 2 - nw / 2), y0 * S + ((y1 - y0) * S - cap) // 2)
    # intensity texture like the original: RGB = the white fill, alpha = fill + dark outline
    return np.dstack([cf * 255, cf * 255, cf * 255, cu * 255]).clip(0, 255).round().astype(np.uint8)


def stat_digits(src, cell=7, height=0.84):
    """Stat values: Cinzel Black lining digits, one per cell, height x the ink rows and vertically centred (the sheet's
    rows are 7 texels apart and the full-height glyphs touched), up to the cell width less a quarter texel each side."""
    h, w = src.shape[:2]
    x0, y0, x1, y1 = ink_box(src)
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    stroke = 3
    box_h = round((y1 - y0) * S * height)
    top = y0 * S + ((y1 - y0) * S - box_h) // 2
    box_w = cell * S - S // 2
    f = font(HUD_NUMBERS, cap_size(HUD_NUMBERS, 750, box_h - 2 * stroke, ref='0'), 750)
    for i, c in enumerate('0123456789'):
        fill, full, _ = masks(c, f, stroke)
        nw = min(box_w, max(full.shape[1], round(0.85 * box_w)))   # fill the cell: no gaps between digits
        fill, full = resize(fill, nw, box_h), resize(full, nw, box_h)
        paste(cf, cu, fill, full, i * cell * S + cell * S // 2 - nw // 2, top)
    return colourise(cf, cu, (255, 255, 255), (255, 255, 255), 0, 1)


def fill_ramp(src, y0, y1, x0=0, x1=None):
    """(top colour, bottom colour) of the bright fill inside rows y0..y1 (outline and shading excluded)."""
    reg = src[y0:y1, x0:x1].astype(np.float32)
    ink = (reg[..., 3] > 0) & (reg[..., :3].max(2) > 110)          # max channel: a saturated blue fill is still fill
    rows = [r for r in range(reg.shape[0]) if ink[r].any()]
    pick = lambda rr: np.concatenate([reg[r][ink[r]][:, :3] for r in rr]).mean(0)
    return pick(rows[:2]), pick(rows[-2:])


def set_word(cf, cu, text, x, y, box_w, box_h, stroke, squeeze=0.88):
    """The word in Cinzel Black, left-aligned at (x, y) (8x pixels), no larger than box_w x box_h. Letters are condensed
    up to `squeeze` before the size is reduced, so long words keep their height."""
    size = cap_size(HERO_DISPLAY, None, box_h - 2 * stroke)
    while True:
        fill, full, _ = masks(text, font(HERO_DISPLAY, size), stroke)
        if full.shape[0] <= box_h and full.shape[1] * squeeze <= box_w:
            break
        size -= 1
    nw = min(full.shape[1], box_w)
    if nw != full.shape[1]:
        fill, full = resize(fill, nw, fill.shape[0]), resize(full, nw, full.shape[0])
    yy = y + (box_h - full.shape[0]) // 2
    paste(cf, cu, fill, full, x, yy)
    return yy, yy + full.shape[0]


def ramp_rgba(fill, full, parts):
    """RGBA from masks with several (y0, y1, top, bottom) colour ramps (rows in 8x pixels), black outline."""
    H, W = full.shape
    col = np.zeros((H, W, 3), np.float32)
    for y0, y1, top, bottom in parts:
        t = np.clip((np.arange(H, dtype=np.float32) - y0) / max(1, y1 - y0), 0, 1)[:, None]
        band = (np.float32(top) * (1 - t) + np.float32(bottom) * t)
        rows = slice(max(0, y0 - S), min(H, y1 + S))
        col[rows] = np.broadcast_to(band[rows][:, None, :], col[rows].shape)
    rgb = col * np.where(full > 0, fill / np.maximum(full, 1e-6), 0)[..., None]
    return np.dstack([rgb, full * 255.0]).clip(0, 255).round().astype(np.uint8)


def stat_sheet(src):
    h, w = src.shape[:2]
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    parts = []
    # Match stat_digits() height (0.84 * 8 texels, stroke 3) and vertical centres (7*i + 4) so
    # STRENGTH / SPEED / ARMOR / MAGIC align identically in height and vertical midpoint with their numbers.
    box_h = round(8 * S * 0.84)
    stroke = 3
    box_w = 31 * S
    for i, word in enumerate(STAT_WORDS):
        r0, r1 = 7 * i, 7 * i + 8                                   # outline rows shared with the neighbours
        top, bottom = fill_ramp(src, r0 + 1, r1 - 1)
        size = cap_size(HERO_DISPLAY, None, box_h - 2 * stroke)
        while True:
            fill, full, _ = masks(word, font(HERO_DISPLAY, size), stroke)
            if full.shape[0] <= box_h and full.shape[1] * 0.88 <= box_w:
                break
            size -= 1
        nw = min(full.shape[1], box_w)
        fill = resize(fill, nw, box_h)
        full = resize(full, nw, box_h)
        y0 = r0 * S + (8 * S - box_h) // 2
        paste(cf, cu, fill, full, S, y0)
        parts.append((y0 + stroke, y0 + box_h - stroke, top, bottom))
    return ramp_rgba(cf, cu, parts)


def health_tab(src):
    h, w = src.shape[:2]
    cf = np.zeros((h * S, w * S), np.float32); cu = cf.copy()
    a = src[..., 3] > 0
    # the word: rows 10..18 (outline included), centred where the original was
    ink = np.nonzero(a[10:19].any(0))[0]; x0, x1 = int(ink.min()), int(ink.max()) + 1
    top, bottom = fill_ramp(src, 11, 18)
    sub = np.zeros_like(cf); subu = sub.copy()
    # 26 texels wide at most: centred on 31.1 it then ends before texel 44.6, clear of the SPEED label beside the tab
    y0, y1 = set_word(sub, subu, 'HEALTH', 0, 10 * S, min(x1 - x0, 26) * S, 9 * S, 4)
    used = np.nonzero(subu.any(0))[0]; wd = int(used.max()) + 1
    # centred over the health number the game draws under it (measured on the character sheet: the 500's centre falls
    # on texel 31.1 of this tab; the original word sat about 7 texels further left)
    dx = round(HEALTH_NUMBER_CENTRE * S - wd / 2)
    cf[:, max(0, dx):dx + wd] = np.maximum(cf[:, max(0, dx):dx + wd], sub[:, :wd][:, :cf.shape[1] - max(0, dx)])
    cu[:, max(0, dx):dx + wd] = np.maximum(cu[:, max(0, dx):dx + wd], subu[:, :wd][:, :cu.shape[1] - max(0, dx)])
    out = ramp_rgba(cf, cu, [(y0 + 4, y1 - 4, top, bottom)]).astype(np.float32)
    # the arrows (rows 2..8, no outline): exact triangles from each run's extent, anti-aliased (4x4 supersampled)
    arrow = src[2:9][a[2:9]][:, :3].astype(np.float32).mean(0)
    rows = np.arange(2, 9)
    for run in np.split(np.nonzero(a[2:9].any(0))[0], np.nonzero(np.diff(np.nonzero(a[2:9].any(0))[0]) > 1)[0] + 1):
        rx0, rx1 = int(run.min()), int(run.max()) + 1
        widths = [int(a[y, rx0:rx1].sum()) for y in rows]
        tip_left = a[5, rx0] and not a[2, rx0]                    # the widest row (5) reaches the tip column
        k = S * 4
        im = Image.new('L', (w * k, h * k), 0)
        cy = 5.5 * k
        if tip_left:
            poly = [(rx0 * k, cy), (rx1 * k, 2 * k), (rx1 * k, 9 * k)]
        else:
            poly = [(rx1 * k, cy), (rx0 * k, 2 * k), (rx0 * k, 9 * k)]
        ImageDraw.Draw(im).polygon(poly, fill=255)
        m = np.asarray(im.resize((w * S, h * S), Image.LANCZOS), np.float32)[..., None] / 255.0
        out[..., :3] = out[..., :3] * (1 - m) + arrow * m
        out[..., 3:] = np.maximum(out[..., 3:], m * 255.0)
    return out.clip(0, 255).round().astype(np.uint8)


def real_text(key, src, coverage8=None):
    if key in STATS:
        return stat_sheet(src)
    if key in HEALTH_TABS:
        return health_tab(src)
    if key == LETTER_SHEET:
        return letter_sheet(src)
    if key == STAT_DIGITS:
        return stat_digits(src)
    if key in NAMES:
        return nameplate(NAMES[key], src)
    if key in LABELS:
        return label(LABELS[key], src)
    if key in DIGITS:
        return digits(DIGITS[key], src)
    if key in ATLAS and coverage8 is not None:
        return atlas(src, coverage8)
    return None
