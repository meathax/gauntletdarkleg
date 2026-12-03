"""Shop item cards (/shop, 128 x 32: icon + name + price, normal and selected) with the lettering set in real fonts.

The arcade cards are cut-outs: a dark (normal) or red (selected) letter core with an opaque orange outline, right of the
item icon. card() keeps the icon from the 4x pack image (doubled to 8x), clears the old lettering and sets the name
(one or two lines, left-aligned) and the price (right-aligned, full height) in Metal Mania (SIL OFL, the small HUD font)
inside the arcade's text box, with the same core colour, a crisp orange outline and a soft ember glow. The RUNE STONE
card is a scroll: its letters are painted out of the parchment and set again. Output 8x RGBA.
"""
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import cv2

S = 8
FONT = 'D:/Arcade/AI/upscalers/fonts_fantasy/MetalMania-Regular.ttf'
# key -> (name lines, price, first text column in texels, selected)
_C = [
    (('3-WAY', 'SHOT'), '1500', 26), (('ARMOR',), '800', 22), (('PHOENIX',), '1300', 20), (('ELECTRIC', 'SHIELD'), '1600', 22),
    (('EXIT',), '', 0), (('FIRE', 'SHIELD'), '1800', 25), (('GOLD', 'INVUL.'), '2000', 26), (('GROWTH',), '600', 22),
    (('HAMMER',), '1500', 23), (('HEALTH',), '150', 23), (('KEY',), '250', 28), (('MAGIC',), '800', 25),
    (('POTION',), '500', 23), (('RAPID', 'FIRE'), '1400', 26), (('REFLECT', 'SHOT'), '450', 26), (('REFLECT', 'SHIELD'), '1200', 22),
    (('RUNE', 'STONE'), '', 26), (('SPEED',), '800', 25), (('STRENGTH',), '800', 22),
]
_KEYS = ['4659dbc5eaf3e294', '79f363814d185dbe', '7c8534b93325da67', 'c44328efdbe90189', '5bc286ab26dbc07e', '5a07b59fd1b7fdb3', 'd71841725e8f7232', '3982d3d74e8b11ed', '6a2ea08eaf01e36e', '63648ddab38d7c5f', '798a450c7f972e28', '351e8be42e574ede', 'cb53e177412dd33e', '140ad34ce04b4ab2', 'd4701041a562664c', 'c319ba1e7c1792c6', '5631b2de2cc666f7', '9b2cf4c00320c82b', 'e334b1a69ef30ca2', '78035379d3e428c3', '952e810669d27060', 'e11634b5d3571313', 'aa398f351f4ef448', 'a9136b3b3f04f4aa', 'fc2ab16574f88f64', 'ec6fb965647409d5', 'b9cd7b15eff575e4', '9a1dbc78338de6f4', 'a4cbd4fe135b0744', '8cd815e531c3614a', '0301e321d850f412', '6870b48e12f29b41', 'dffe4567fc43c779', 'd6678568329f55f7', 'b107ae33b92125cb', 'cb63581d507c93e4', '30323f94325ee97a', 'cc20a202430bdf03']
# the /shop#53..98 cards in catalogue order: normal, selected per item (indices into _C by pair)
CARDS = {k: (*_C[n // 2], n % 2 == 1) for n, k in enumerate(_KEYS)}
# first lettering column (texels) per item, shared by the normal and selected card: icon_end() on the normal card,
# measured 2026-11-27; set by eye where icon colours look like lettering (hammer, magic, reflect shot, rune stone)
SPILL = {('HAMMER',): 5}       # columns left of TEXT_X still holding a letter (see card())
TEXT_X = {('3-WAY', 'SHOT'): 38, ('ARMOR',): 31, ('PHOENIX',): 30, ('ELECTRIC', 'SHIELD'): 32, ('FIRE', 'SHIELD'): 33,
          ('GOLD', 'INVUL.'): 37, ('GROWTH',): 31, ('HAMMER',): 31, ('HEALTH',): 34, ('KEY',): 42, ('MAGIC',): 37,
          ('POTION',): 32, ('RAPID', 'FIRE'): 35, ('REFLECT', 'SHOT'): 37, ('REFLECT', 'SHIELD'): 30, ('RUNE', 'STONE'): 38,
          ('SPEED',): 35, ('STRENGTH',): 30}




def _font(px):
    return ImageFont.truetype(FONT, max(6, int(px)))


def _fit(text, h_px, max_w):
    """Font size whose cap ink is h_px tall; narrower if the text is wider than max_w (returned as x-scale)."""
    f = _font(400); b = f.getbbox(text)
    size = 400 * h_px / max(1, b[3] - b[1])
    f = _font(size); b = f.getbbox(text)
    w = b[2] - b[0]
    sx = min(1.0, max_w / max(1, w))
    if sx < 0.78:                                    # never squeeze below 78 %: shrink instead
        f = _font(size * sx / 0.78); b = f.getbbox(text); sx = min(1.0, max_w / max(1, b[2] - b[0]))
    return f, sx


def _text_mask(text, f, sx):
    b = f.getbbox(text)
    im = Image.new('L', (b[2] - b[0] + 8, b[3] - b[1] + 8), 0)
    ImageDraw.Draw(im).text((4 - b[0], 4 - b[1]), text, font=f, fill=255)
    if sx < 1.0:
        im = im.resize((max(1, round(im.width * sx)), im.height), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def icon_end(src, selected):
    """First texel column after the item icon: from the left, the run of columns holding opaque texels that are not
    lettering (lettering = the dark or red core and the orange outline); ends at the first column without one."""
    c = src[..., :3].astype(np.int32); op = src[..., 3] > 0
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    core = (r < 90) & (g < 60) & (b < 30) & (r >= g) if not selected else (r > 140) & (g < 90) & (b < 50)
    orange = (r > 140) & (g > 50) & (g < 175) & (b < 80) & (r - b > 110)
    other = op & ~core & ~orange
    cols = other.sum(0)
    x = int(np.nonzero(op.any(0))[0].min())
    started = False
    while x < src.shape[1] and (cols[x] > 0 or not started):
        started |= cols[x] > 0
        x += 1
    return x + 1


from pathlib import Path as _P
from functools import lru_cache as _lru_cache
ICON_DIR = _P(__file__).resolve().parents[2] / 'build/hdhud/card_icons'
ICON_ITEMS = {('RUNE', 'STONE'): 'rune'}            # the arcade tablet polished (user: keep it, fix its right side)
RUNE_STONE = '0a72d3b8884e3983'                  # the approved SDXL rune stone (hd_hud_portraits.py), a whole tablet
SHOP_ICONS_ATLAS = _P(__file__).resolve().parents[2] / 'assets/hud_custom/shop/shop_icons.webp'
# 5x4 atlas of 256x256 lossless RGBA icons (assets/hud_custom/shop/shop_icons.webp)
SHOP_ICON_INDEX = {
    ('KEY',): 0, ('POTION',): 1, ('GROWTH',): 2, ('HEALTH',): 3, ('STRENGTH',): 4,
    ('SPEED',): 5, ('MAGIC',): 6, ('HAMMER',): 7, ('REFLECT', 'SHOT'): 8, ('ARMOR',): 9,
    ('ELECTRIC', 'SHIELD'): 10, ('FIRE', 'SHIELD'): 11, ('REFLECT', 'SHIELD'): 12,
    ('3-WAY', 'SHOT'): 13, ('RAPID', 'FIRE'): 14, ('PHOENIX',): 15, ('GOLD', 'INVUL.'): 16,
}


@_lru_cache(maxsize=1)
def _shop_icons_atlas():
    return Image.open(SHOP_ICONS_ATLAS).convert('RGBA')


def _hd_shop_icon(src, out, names, tx, selected):
    """Replace the low-res arcade icon left of `tx` with its repainted HD icon from SHOP_ICONS_ATLAS."""
    idx = SHOP_ICON_INDEX[names]
    h, w = src.shape[:2]
    H, W = h * S, w * S
    out = out.copy()
    out[:, :tx * S] = 0

    # Extract tight icon from its 256x256 cell in the 5x4 atlas
    col, row = idx % 5, idx // 5
    cell = np.asarray(_shop_icons_atlas().crop((col * 256, row * 256, (col + 1) * 256, (row + 1) * 256)))
    ys, xs = np.nonzero(cell[..., 3] > 6)
    icon_im = Image.fromarray(cell[ys.min():ys.max() + 1, xs.min():xs.max() + 1], 'RGBA')

    # Target box: centered on the original icon's center, with clean margin from left edge and lettering
    orig_reg = src[:, :tx, 3] > 0
    oys, oxs = np.nonzero(orig_reg)
    if len(oys):
        cx = ((oxs.min() + oxs.max() + 1) / 2.0) * S
        cy = ((oys.min() + oys.max() + 1) / 2.0) * S
    else:
        cx, cy = (tx * S) * 0.55, H * 0.45

    max_h = int(H * 0.78)
    max_w = max(80, int(tx * S - 28))
    # Keep icon inside [12 .. tx*S - 12] and [10 .. H - 10]
    sc = min(max_w / icon_im.width, max_h / icon_im.height)
    nw, nh = max(1, round(icon_im.width * sc)), max(1, round(icon_im.height * sc))
    ic = np.asarray(icon_im.resize((nw, nh), Image.Resampling.LANCZOS), np.float32)

    x0 = int(round(cx - nw / 2))
    y0 = int(round(cy - nh / 2))
    x0 = max(12, min(tx * S - 10 - nw, x0))
    y0 = max(10, min(H - 10 - nh, y0))

    canvas = np.zeros((H, W, 4), np.float32)
    canvas[y0:y0 + nh, x0:x0 + nw] = ic
    al = canvas[..., 3] / 255.0

    # Soft contact shadow on the parchment (+ warm ember glow when selected)
    sh = cv2.GaussianBlur(np.roll(np.roll(al, 5, axis=0), 4, axis=1), (0, 0), 5.0) * 0.52
    a0 = np.zeros((H, W, 1), np.float32)
    rgb = np.zeros((H, W, 3), np.float32)
    layers = [(sh, np.float32([26, 12, 4]))]
    if selected:
        gl = cv2.GaussianBlur(al, (0, 0), 7.0) * 0.45
        layers.insert(0, (gl, np.float32([255, 130, 24])))
    for m, c in layers:
        m = np.clip(m, 0, 1)[..., None]
        rgb = rgb * (1 - m) + c * m
        a0 = a0 * (1 - m) + m
    m_ic = al[..., None]
    rgb = rgb * (1 - m_ic) + canvas[..., :3] * m_ic
    a0 = a0 * (1 - m_ic) + m_ic
    out[:, :tx * S, :3] = np.where(a0[:, :tx * S] > 1e-3, rgb[:, :tx * S] / np.maximum(a0[:, :tx * S], 1e-3), 0)
    out[:, :tx * S, 3] = (a0[:, :tx * S, 0] * 255.0)
    return out


def rune_tablet(src, out, tx):
    """RUNE STONE card: the arcade tablet is clipped by the scroll's edge; paint it out of the parchment and set the
    approved rune stone, whole, centred where it was (22 texels tall)."""
    from pathlib import Path
    h, w = src.shape[:2]
    c = src[..., :3].astype(np.int32); r, g, b = c[..., 0], c[..., 1], c[..., 2]
    parch = (r > 120) & (g > 60) & (b < 90) & (r - b > 70)
    tab = (src[..., 3] > 0) & ~parch; tab[:, tx:] = False; tab[:, :12] = False
    ys, xs = np.nonzero(tab)
    cy, cx = (ys.min() + ys.max() + 1) / 2, (xs.min() + xs.max() + 1) / 2
    m8 = cv2.dilate(cv2.resize(tab.astype(np.uint8) * 255, (w * S, h * S), interpolation=cv2.INTER_NEAREST), np.ones((2 * S + 1,) * 2, np.uint8))
    rgb = np.ascontiguousarray(out[..., :3].clip(0, 255).astype(np.uint8))
    out = out.copy(); out[..., :3] = cv2.inpaint(rgb, m8, 9, cv2.INPAINT_TELEA)
    stone = Image.open(Path(__file__).resolve().parents[2] / 'build/hdhud/portraits' / f'{RUNE_STONE}.png').convert('RGBA')
    size = 22 * S
    stone = np.asarray(stone.resize((size, size), Image.LANCZOS), np.float32)
    x0, y0 = int(round(cx * S - size / 2)), int(round(cy * S - size / 2))
    xa, ya = max(0, x0), max(0, y0); xb, yb = min(w * S, x0 + size), min(h * S, y0 + size)
    st = stone[ya - y0:yb - y0, xa - x0:xb - x0]; al = st[..., 3:] / 255.0
    sh = cv2.GaussianBlur(np.pad(al[..., 0], 0), (0, 0), S * 0.6) * 0.55              # contact shadow on the parchment
    reg = out[ya:yb, xa:xb]
    reg[..., :3] *= (1 - np.roll(np.roll(sh, S // 2, 0), S // 2, 1))[..., None]
    reg[..., :3] = reg[..., :3] * (1 - al) + st[..., :3] * al
    return out


def reflect_arrow(out, tx):
    """REFLECT SHOT icon redrawn crisp: a silver zigzag ricochet shaft, steel head and gold fletching, with the cards'
    dark outline and ember glow (the 4x upscale read as a frayed rope)."""
    h, w = out.shape[0] // S, out.shape[1] // S
    out = out.copy(); out[:, :tx * S, 3] = 0
    K = 4; Z = S * K
    pts = [(19.0, 16.5), (22.6, 12.4), (25.0, 14.4), (28.6, 9.6), (31.0, 11.4), (34.6, 6.8)]
    tip = (38.4, 4.0)
    def layer(width_t, colour_fn):
        im = Image.new('L', (w * Z, h * Z), 0); d = ImageDraw.Draw(im)
        colour_fn(d, width_t)
        return np.asarray(im.resize((w * S, h * S), Image.LANCZOS), np.float32) / 255.0
    def shaft(d, wt):
        d.line([(x * Z, y * Z) for x, y in pts], fill=255, width=int(wt * Z), joint='curve')
    def head(d, wt):
        (x1, y1), (x2, y2) = pts[-1], tip
        dx, dy = x2 - x1, y2 - y1; l = (dx * dx + dy * dy) ** 0.5; ux, uy = dx / l, dy / l; nx, ny = -uy, ux
        bx, by = x2 - ux * 4.6, y2 - uy * 4.6
        pad = wt / 2
        d.polygon([((x2 + ux * pad) * Z, (y2 + uy * pad) * Z), ((bx + nx * (2.3 + pad)) * Z, (by + ny * (2.3 + pad)) * Z),
                   ((bx - nx * (2.3 + pad)) * Z, (by - ny * (2.3 + pad)) * Z)], fill=255)
    def fletch(d, wt):
        x, y = pts[0]
        for ang, ln in ((-0.25, 5.2), (0.55, 5.0)):
            ex, ey = x - np.cos(ang) * ln, y + np.sin(ang + 0.9) * ln * 0.75
            pad = wt / 2
            d.ellipse([(min(x, ex) - 1.1 - pad) * Z, (min(y, ey) - 1.1 - pad) * Z, (max(x, ex) + 1.1 + pad) * Z, (max(y, ey) + 1.1 + pad) * Z], fill=255)
    outline = np.maximum.reduce([layer(2.9, shaft), layer(1.0, head), layer(1.0, fletch)])
    s_fill, h_fill, f_fill = layer(1.5, shaft), layer(0.0, head), layer(0.0, fletch)
    yy, xx = np.mgrid[0:h * S, 0:w * S].astype(np.float32)
    glow = cv2.GaussianBlur(cv2.dilate(outline, np.ones((S, S), np.uint8)), (0, 0), S * 0.9) * 0.6
    rgb = out[..., :3] * (out[..., 3:] / 255.0); a = out[..., 3:] / 255.0
    shade = 0.75 + 0.25 * np.sin((xx + yy) / (S * 1.3))                              # a little metal banding
    layers = [(glow, np.float32([255, 120, 20])), (outline, np.float32([40, 18, 6])),
              (f_fill, np.float32([246, 206, 52])), (h_fill, np.float32([214, 222, 236])),
              (s_fill, np.dstack([236 * shade, 240 * shade, 250 * shade]))]
    for m, c in layers:
        m = np.clip(m, 0, 1)[..., None]
        rgb = rgb * (1 - m) + c * m; a = a * (1 - m) + m
    return np.dstack([np.where(a > 1e-3, rgb / np.maximum(a, 1e-3), 0), a * 255]).astype(np.float32)


def card(key, src, hd4):
    """src: arcade RGBA (32 x 128), hd4: the pack's 4x image of it. Returns 8x RGBA uint8."""
    names, price, tx, selected = CARDS[key]
    h, w = src.shape[:2]
    if tx:
        tx = TEXT_X.get(names, tx)
    big = np.asarray(Image.fromarray(hd4).resize((w * S, h * S), Image.LANCZOS)).astype(np.float32)
    a = src[..., 3] > 0
    region = a.copy(); region[:, :tx] = False
    ys, xs = np.nonzero(region)
    if len(ys) == 0:
        return big.astype(np.uint8)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    scroll = names == ('RUNE', 'STONE')
    core = src[region][:, :3].astype(np.float32)
    lum = core.mean(1)
    fillc = core[(core[:, 0] > 140) & (core[:, 1] < 90)].mean(0) if selected else core[lum < 70].mean(0)
    edge = np.float32([255, 168, 44]) if selected else np.float32([232, 138, 36])
    out = big.copy()
    if scroll:                                       # letters out of the parchment, from around them
        ink = np.zeros((h, w), np.uint8)
        sub = src[y0:y1, x0:x1].astype(np.int32)
        dark = (sub[..., :3].mean(-1) < 90) | ((sub[..., 0] > 150) & (sub[..., 1] < 90))
        ink[y0:y1, x0:x1] = dark
        m8 = cv2.dilate(cv2.resize(ink * 255, (w * S, h * S), interpolation=cv2.INTER_NEAREST), np.ones((S + 1, S + 1), np.uint8))
        rgb = np.ascontiguousarray(out[..., :3].clip(0, 255).astype(np.uint8))
        out[..., :3] = cv2.inpaint(rgb, m8, 7, cv2.INPAINT_TELEA)
        y0, y1, x0, x1 = (ys := np.nonzero(ink.any(1))[0]).min(), ys.max() + 1, (xs := np.nonzero(ink.any(0))[0]).min(), xs.max() + 1
    else:
        out[:, tx * S:, 3] = 0                       # the old lettering is cut-out: clear it
        # an old letter touching the icon (HAMMER's H against the handle): its lettering-coloured texels just left of
        # the text start go too
        x_l = max(0, tx - SPILL.get(names, 0))
        if x_l < tx:
            c = src[:, x_l:tx, :3].astype(np.int32)
            r, g, b = c[..., 0], c[..., 1], c[..., 2]
            core = ((r > 140) & (g < 90) & (b < 50)) if selected else ((r < 90) & (g < 60) & (b < 30) & (r >= g))
            orange = (r > 140) & (g > 50) & (g < 175) & (b < 80) & (r - b > 110)
            kill = np.zeros((h, w), np.uint8); kill[:, x_l:tx] = (core | orange) & (src[:, x_l:tx, 3] > 0)
            k8 = cv2.dilate(cv2.resize(kill * 255, (w * S, h * S), interpolation=cv2.INTER_NEAREST), np.ones((3, 3), np.uint8)) > 0
            out[k8, 3] = 0
    if names in SHOP_ICON_INDEX and SHOP_ICONS_ATLAS.exists():
        out = _hd_shop_icon(src, out, names, tx, selected)
    else:
        icon = ICON_DIR / f'{ICON_ITEMS.get(names, "")}.png'
        if names in ICON_ITEMS and icon.exists():       # polished icon region (hd_hud_card_icons_sd.py), same layout
            ir = np.asarray(Image.open(icon).convert('RGB').resize((tx * S, h * S), Image.LANCZOS), np.float32)
            out = out.copy(); m = out[:, :tx * S, 3:] / 255.0
            out[:, :tx * S, :3] = out[:, :tx * S, :3] * (1 - m) + ir * m
    # layout in 8x pixels: text box, price right-aligned full height, name lines left-aligned in what remains
    bx0, bx1, by0, by1 = x0 * S, x1 * S, y0 * S, y1 * S
    stroke = 5
    fill = np.zeros((h * S, w * S), np.float32)
    gap = 3 * S
    right = bx1
    if price:
        pf, psx = _fit(price, (by1 - by0) - 2 * stroke, (bx1 - bx0) * 0.45)
        pm = _text_mask(price, pf, psx)
        ph, pw = pm.shape
        px, py = bx1 - pw + 4, (by0 + by1) // 2 - ph // 2
        fill[max(0, py):py + ph, max(0, px):px + pw] = np.maximum(fill[max(0, py):py + ph, max(0, px):px + pw], pm[max(0, -py):, max(0, -px):][:fill.shape[0] - max(0, py), :fill.shape[1] - max(0, px)])
        right = px + 4 - gap
    n = len(names)
    line_h = ((by1 - by0) - (n - 1) * S) / n
    for j, t in enumerate(names):
        nf, nsx = _fit(t, line_h - 2 * stroke, (right - bx0) - 2 * stroke)
        m = _text_mask(t, nf, nsx)
        mh, mw = m.shape
        ly = round(by0 + j * (line_h + S) + line_h / 2 - mh / 2)
        lx = bx0 - 4 if (price or scroll) else round((bx0 + bx1) / 2 - mw / 2)
        if scroll:
            lx = round((bx0 + bx1) / 2 - mw / 2)
        fill[max(0, ly):ly + mh, max(0, lx):lx + mw] = np.maximum(fill[max(0, ly):ly + mh, max(0, lx):lx + mw], m[:fill.shape[0] - max(0, ly), :fill.shape[1] - max(0, lx)])
    # crisp outline + ember glow
    outline = cv2.dilate(fill, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * stroke + 1, 2 * stroke + 1)))
    glow = cv2.GaussianBlur(cv2.dilate(fill, np.ones((stroke * 3, stroke * 3), np.uint8)), (0, 0), S * 0.9) * (0.75 if selected else 0.55)
    glowc = np.float32([255, 120, 20])
    a0 = out[..., 3:4] / 255.0
    rgb = out[..., :3] * a0
    for m, c in ((glow, glowc), (outline, edge), (fill, fillc)):
        m = np.clip(m, 0, 1)[..., None]
        rgb = rgb * (1 - m) + c * m
        a0 = a0 * (1 - m) + m
    res = np.dstack([np.where(a0 > 1e-3, rgb / np.maximum(a0, 1e-3), 0), a0 * 255])
    return res.clip(0, 255).round().astype(np.uint8)
