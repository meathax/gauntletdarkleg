"""The tally / name-entry font (initials_font.fnt, atlas 8493962f71827472, 128 x 256) re-set in a real font at 4x.

The game draws each glyph from a fixed cell of the .fnt table (/fonts/initials_font.fnt on the disk: 16-byte records
char, width, x, y; height 24): 25 x 24 texels on a 25-texel pitch starting at x 1 (column 0 is the row-height marker,
lesson 60224). The arcade glyphs touch their cell edges and the neighbour's ink reaches into the cell (D's right bowl
sits in E's first column), so the 4x pack showed thin white lines beside E, K, ... on the tally page (GOLD / KILLS /
EXP). Here every glyph is drawn fully inside its own cell with a clear margin (MARGIN texels left and right, one
texel top and bottom), so no cell samples another glyph or the marker. Letters, digits and punctuation in IM Fell
English SC (SIL OFL 1.1, Igino Marini), a worn letterpress old-style serif close to the arcade's rough serif caps,
emboldened; the arrows '<' '>' and the boxed "NO" '@' are drawn as clean vector shapes / kept from the arcade art.
Output: intensity texture (RGB = alpha), 512 x 1024.
  python -I tools/textures/hd_hud_tally_font.py --out build/agent_tally/out      (also writes a preview)
"""
import argparse, struct, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
KEY = '8493962f71827472'
FONT = Path('D:/Arcade/AI/upscalers/fonts_fantasy/IMFeENsc28P.ttf')
# IM Fell's figures are old-style (lowercase height); the counts need lining figures: Old Standard TT Bold (SIL OFL 1.1)
DIGIT_FONT = Path('D:/Arcade/AI/upscalers/fonts/OldStandard-Bold.ttf')
PUNCT = set("!',-.:;?_")
ALT = set('J')           # IM Fell's J descends 9 texels below the baseline; the arcade's sits in the cell: Old Standard's J
TAIL_CUT = set('Q')      # IM Fell's Q: the swash tail is cut one texel under the baseline (the arcade Q's tail is short)
S = 4                     # output scale
SS = 4                    # supersampling over the output scale
MARGIN = 1.75             # clear texels each side of the ink inside a cell
CAP = 20.5                # cap height of the letters (texels; the arcade caps are 21-23 rows of a 24-row cell)
BASE = 22.0               # baseline row inside the cell
BOLD = 0.85               # stroke (texels) added around the outline: the arcade letters are heavy
# the 48 glyph cells of initials_font.fnt (char, x, y); every cell is 25 x 24 (read from the disk by fnt_cells())
CELLS = None


def fnt_cells(disk=ROOT / 'roms/gauntdl.img'):
    sys.path.insert(0, str(ROOT / 'tools'))
    from gdl_disk import FsysDisk
    b = FsysDisk(disk).read_file('/fonts/initials_font.fnt')
    h = struct.unpack_from('<I', b, 4)[0]
    out = []
    for o in range(12, len(b) - 15, 16):
        c, w, x, y = struct.unpack_from('<4I', b, o)
        if c == 0 and w == 0:
            break
        out.append((chr(c), x, y, w, h))
    return out


def glyph_mask(ch, f, stroke):
    x0, y0, x1, y1 = f.getbbox(ch, anchor='ls', stroke_width=stroke)
    m = Image.new('L', (x1 - x0 + 4, y1 - y0 + 4), 0)
    ImageDraw.Draw(m).text((2 - x0, 2 - y0), ch, font=f, fill=255, anchor='ls', stroke_width=stroke, stroke_fill=255)
    return np.asarray(m, np.float32) / 255.0, 2 - y0          # mask, baseline row in the mask


def place(canvas, m, base_row, cx, cy0, cell_x, cell_w, cell_y, scale_x=1.0):
    """Paste mask m (at SS*S px per texel) with its baseline at cell row cy0 and its ink centred on texel cx,
    clamped into [MARGIN, cell_w - MARGIN]."""
    P = S * SS
    ys, xs = np.nonzero(m > 0.02)
    m = m[:, xs.min():xs.max() + 1]
    if scale_x != 1.0:
        m = np.asarray(Image.fromarray(m).resize((max(1, int(round(m.shape[1] * scale_x))), m.shape[0]), Image.LANCZOS))
    w = m.shape[1] / P
    lo, hi = MARGIN, cell_w - MARGIN
    x = min(max(cx - w / 2, lo), hi - w)
    X = int(round((cell_x + x) * P)); Y = int(round((cell_y + cy0) * P)) - base_row
    h = m.shape[0]
    top = max(0, int(np.ceil((cell_y + 1.0) * P)) - Y)        # never above row 1 of the cell / below row 23
    bot = min(h, int(np.floor((cell_y + 23.0) * P)) - Y)
    reg = canvas[Y + top:Y + bot, X:X + m.shape[1]]
    np.maximum(reg, m[top:bot], out=reg)


def arrow(canvas, cell_x, cell_y, cell_w, left):
    """'<' / '>': the arcade's chunky arrow (head plus shaft), as a clean polygon inside the cell."""
    P = S * SS
    lo, hi = MARGIN, cell_w - MARGIN
    cy = 12.0
    pts = [(lo, cy), (lo + 9.5, cy - 8.5), (lo + 9.5, cy - 3.2), (hi, cy - 3.2), (hi, cy + 3.2), (lo + 9.5, cy + 3.2),
           (lo + 9.5, cy + 8.5)]
    if not left:
        pts = [(cell_w - x, y) for x, y in pts]
    im = Image.new('L', (cell_w * P, 24 * P), 0)
    ImageDraw.Draw(im).polygon([(x * P, y * P) for x, y in pts], fill=255)
    m = np.asarray(im, np.float32) / 255.0
    reg = canvas[cell_y * P:(cell_y + 24) * P, cell_x * P:(cell_x + cell_w) * P]
    np.maximum(reg, m, out=reg)


def keep_original(canvas, src_hd, cell_x, cell_y, cell_w):
    """Copy the pack's own image of a cell (the boxed NO), cleared outside the margin."""
    P = S * SS
    c = src_hd[cell_y * S:(cell_y + 24) * S, cell_x * S:(cell_x + cell_w) * S].astype(np.float32) / 255.0
    c = np.asarray(Image.fromarray(c).resize((c.shape[1] * SS, c.shape[0] * SS), Image.BICUBIC)).clip(0, 1)
    lo, hi = int(MARGIN * P), int((cell_w - MARGIN) * P)
    c[:, :lo] = 0; c[:, hi:] = 0; c[:P] = 0; c[23 * P:] = 0
    reg = canvas[cell_y * P:(cell_y + 24) * P, cell_x * P:(cell_x + cell_w) * P]
    np.maximum(reg, c, out=reg)


def build(src, src_hd, font_path=FONT, cap=CAP, bold=BOLD):
    """src: arcade atlas RGBA (256 x 128); src_hd: current pack image (alpha used for the boxed NO)."""
    H, W = src.shape[:2]
    P = S * SS
    canvas = np.zeros((H * P, W * P), np.float32)
    a = src[..., 3].astype(np.float32)
    f0 = ImageFont.truetype(str(font_path), 400)
    hb = f0.getbbox('H', anchor='ls')
    size = int(round(400 * cap * P / (hb[3] - hb[1])))
    f = ImageFont.truetype(str(font_path), size)
    d0 = ImageFont.truetype(str(DIGIT_FONT), 400)
    db = d0.getbbox('0', anchor='ls')
    fd = ImageFont.truetype(str(DIGIT_FONT), int(round(400 * cap * P / (db[3] - db[1]))))
    stroke = int(round(bold * P))
    for ch, x, y, w, h in (CELLS or fnt_cells()):
        cell = a[y:y + h, x:x + w]
        cols = np.flatnonzero(cell.max(0) > 40)
        cx = (cols.min() + cols.max() + 1) / 2 if len(cols) else w / 2
        if ch in '<>':
            arrow(canvas, x, y, w, ch == '<'); continue
        if ch == '@':
            keep_original(canvas, src_hd[..., 3], x, y, w); continue
        if ch in PUNCT:                                # punctuation: fitted to the arcade glyph's own ink box
            rows = np.flatnonzero(cell.max(1) > 40)
            m, base = glyph_mask(ch, f, stroke)
            ys, xs = np.nonzero(m > 0.02)
            want = (rows.max() + 1 - rows.min()) * P
            k = min(1.0, max(0.2, want / (ys.max() + 1 - ys.min())))
            m = m[ys.min():ys.max() + 1]
            m = np.asarray(Image.fromarray(m).resize((max(1, int(m.shape[1] * k)), max(1, int(m.shape[0] * k))), Image.LANCZOS))
            top = max(1.0, min(rows.min(), 23.0 - m.shape[0] / P))
            place(canvas, m, 0, cx, top, x, w, y)
            continue
        m, base = glyph_mask(ch, fd if (ch.isdigit() or ch in ALT) else f, stroke)
        if ch in TAIL_CUT:
            cut = base + int(1.0 * P)
            m = m.copy(); m[cut:] = 0
            m[cut - P // 2:cut] *= np.linspace(1, 0.35, P // 2)[:, None]
        ys, xs = np.nonzero(m > 0.02)
        below = (ys.max() + 1 - base) / P                  # descender (Q's tail) below the baseline, texels
        room = 23.0 - BASE
        if below > room:                               # scale down so the tail stays inside the cell
            top_px = base - ys.min()
            k = (top_px / P + room) / (top_px / P + below)
            m = m[ys.min():ys.max() + 1]
            m = np.asarray(Image.fromarray(m).resize((max(1, int(m.shape[1] * k)), max(1, int(m.shape[0] * k))), Image.LANCZOS))
            base = int(round(top_px * k))
        ys, xs = np.nonzero(m > 0.02)
        ink_w = (xs.max() - xs.min() + 1) / P
        sx = min(1.0, (w - 2 * MARGIN) / ink_w)
        place(canvas, m, base, cx, BASE, x, w, y, sx)
    cov = np.asarray(Image.fromarray(canvas).resize((W * S, H * S), Image.BOX)).clip(0, 1)
    v = (cov * 255).round().astype(np.uint8)
    return np.dstack([v, v, v, v])


def preview(atlas4, cells, text_lines, path, bg=(52, 44, 120)):
    """The tally lines laid out as the game does (monospace 25-texel cells), 3 px per texel."""
    P = S
    look = {c: (x, y, w, h) for c, x, y, w, h in cells}
    rows = []
    for t in text_lines:
        im = Image.new('RGBA', (len(t) * 25 * P, 24 * P), bg + (255,))
        for i, c in enumerate(t):
            if c == ' ':
                continue
            x, y, w, h = look[c]
            g = Image.fromarray(atlas4[y * P:(y + h) * P, x * P:(x + w) * P])
            im.alpha_composite(g, (i * 25 * P, 0))
        rows.append(im)
    out = Image.new('RGBA', (max(r.width for r in rows), sum(r.height for r in rows)), bg + (255,))
    yy = 0
    for r in rows:
        out.alpha_composite(r, (0, yy)); yy += r.height
    out.convert('RGB').save(path)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--font', type=Path, default=FONT)
    ap.add_argument('--cap', type=float, default=CAP)
    ap.add_argument('--bold', type=float, default=BOLD)
    ap.add_argument('--preview', type=Path)
    a = ap.parse_args()
    CELLS = fnt_cells()
    src = np.asarray(Image.open(ROOT / 'build/hdtex_full/originals' / f'{KEY}.png').convert('RGBA'))
    hd = ROOT / 'ready/hd_hud' / f'{KEY}.webp'
    src_hd = np.asarray(Image.open(hd).convert('RGBA'))
    out = build(src, src_hd, a.font, a.cap, a.bold)
    a.out.mkdir(parents=True, exist_ok=True)
    Image.fromarray(out, 'RGBA').save(a.out / f'{KEY}.png', optimize=True)
    if a.preview:
        preview(out, CELLS, ['GOLD     0', 'KILLS    0', 'EXP  12002', 'ABCDEFGHIJKLM', 'NOPQRSTUVWXYZ', '0123456789',
                             "!',-.:;<>?@_"], a.preview)
