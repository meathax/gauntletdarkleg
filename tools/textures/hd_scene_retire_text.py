"""Lettering of the sweepstakes pages, re-set in real fonts (docs/HD_SCENE_RETIRE.md).

The arcade pages were set in Times New Roman (body, bold headings) and Arial Bold ("SWEEPSTAKES", "99th LEVEL").
Liberation Serif / Sans (SIL OFL 1.1) are metric-compatible with them, so each line is found again by template
matching its rendered coverage against the page's ink coverage (size, horizontal scale, sub-texel position), then set
at 4x.  Item text is transcribed from the pages (typos of the original kept: "enteries", "aproximate").
Inline **...** is bold.  Items are fitted longest first and removed from the coverage, so repeated lines are safe.
"""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
FONTS = ROOT / 'build/hdscene/retire/fonts'
STYLE = {'r': ('LiberationSerif-Regular.ttf', None), 'b': ('LiberationSerif-Bold.ttf', None),
         's': ('LiberationSans-Bold.ttf', None), 'gr': ('EBGaramond[wght].ttf', 500), 'gb': ('EBGaramond[wght].ttf', 700),
         'ci': ('Cinzel[wght].ttf', 500), 'k': ('KaushanScript-Regular.ttf', None), 'c': ('ComicNeue-Bold.ttf', None)}
# each transcribed style is fitted against its alternatives (headings and NO PURCHASE NECESSARY. are a Garamond)
ALTS = {'r': ('r', 'gr'), 'b': ('b', 'gb'), 's': ('s',), 'ci': ('ci',), 'k': ('k',), 'c': ('c',)}

_RULES_1 = [
    ('r', 'Press any TURBO button for next screen.'), ('b', 'OFFICIAL'), ('b', 'RULES'), ('s', 'SWEEPSTAKES'),
    ('ci', 'NO PURCHASE NECESSARY.'), ('b', 'Who may enter:'),   # an all-caps Trajan-like face: Cinzel fits best
    ('r', 'of the United States, except employees of Midway Games West Inc.,'),
    ('r', 'its parents, subsidiaries and related parties and their immediate families.'),
    ('r', 'All federal, state, and local laws apply. Void where prohibited.'),
    ('r', 'Sweepstakes sponsored by Midway Games West Inc., 675 Sycamore Dr.,'),
    ('r', 'Milpitas, CA 95035'), ('b', 'Deadline:'),
    ('r', 'The Sweepstakes runs from March 13th, 2000 to December 31, 2000.'),
    ('r', 'To be eligible for the Sweepstakes, entries must be received'),
    ('r', 'no later than 11:59 P.M. on December 31, 2000. Sponsor is not responsible'),
    ('r', 'for mechanical errors, typographical or printing errors, lost, stolen,'),
    ('r', 'slow, late, or misdirected mail, third party interference or electrical,'),
    ('r', 'network, computer, hardware, or software malfunctions.'),
]
_REQ = [
    ('r', 'Press any TURBO button for next screen.'), ('b', 'Requirements:'),
    ('r', 'Winners will be required to complete an affidavit of eligibility,'),
    ('r', 'waiver of liability, and publicity release, which must be returned'),
    ('r', 'within 15 days of receipt or any prize will be void. If a winner is'),
    ('r', 'under the age of 18, that winner must provide a signed parent/guardian'),
    ('r', 'consent, in a form provided by the sponsor, in order to receive a prize.'),
    ('r', 'Unclaimed prizes will not be awarded. No substitution or transfer'),
    ('r', 'of prizes. Taxes are the responsibility of winners.'),
    ('r', 'By participating, winners consent to use their name, address,'),
    ('r', 'and likeness for advertising, promotional and publicity'),
    ('r', 'purposes without additional compensation, except where'),
    ('r', 'prohibited by law.'), ('r', 'pg. 4'),
]


def _notif(name, of):
    return [('r', 'Press any TURBO button for next screen.'), ('b', 'Notification:'),
            ('r', 'Winners will be notified by mail and / or telephone within 30 Days'), ('r', of),
            ('b', "Winner's List:"), ('r', f'For a winners list, please send a SASE to "{name}" Sweepstakes'),
            ('r', 'Results, Midway Games West Inc., 675 Sycamore Dr.,'), ('r', 'Milpitas, CA 95035'), ('r', 'pg. 5')]


PAGES = {
    ('/contest', 0): [('b', '"I BEAT'), ('b', 'GARM"')] + _RULES_1 + [
        ('r', 'The "I Beat Garm" Sweepstakes is open to all legal residents')],
    ('/contest', 1): [
        ('b', 'To enter:'), ('r', 'The first five hundred (500) non-repeating entries received'),
        ('r', 'by Midway Games West Inc. each win a prize. Only one prize'),
        ('r', 'per person. Play the Gauntlet Dark Legacy arcade game at'),
        ('r', 'your local arcade. To win, collect all thirteen Rune Stones,'),
        ('r', 'defeat Skorne, and destroy Garm to receive a validation code.'),
        ('r', 'Send the validation code on a 3 X 5 card with your name,'),
        ('r', 'age, address, and phone number and send it to the address below;'),
        ('r', 'OR enter without purchase by sending a 3X 5 card with your'),
        ('r', 'name, address, age, and phone number to the address below:'),
        ('r', '"I Beat Garm Sweepstakes Entries"'), ('r', 'Midway Games West Inc.'), ('r', '675 Sycamore Dr.'),
        ('r', 'Milpitas, CA 95035'), ('r', 'No mechanical reproductions or facsimile enteries permitted.'),
        ('r', 'All decisions of the judges are final and binding in all respects.'),
        ('r', 'Press any TURBO button for next screen.'), ('r', 'pg. 2')],
    ('/contest', 2): [
        ('r', 'Press any TURBO button for next screen.'), ('b', 'Odds:'),
        ('r', 'Odds will depend on the number of entries and the speed of entry.'), ('b', 'Prizes:'),
        ('r', 'Five hundred (500) Gauntlet Dark Legacy t-shirts ( approximate'),
        ('r', 'retail value: $9.99 each). Total prize value: $4,995.'), ('r', 'pg 3.')],
    ('/contest', 3): _REQ,
    ('/contest', 4): _notif('I Beat Garm', 'of receipt of winning entry.'),
    ('/contest', 5): [
        ('b', 'Win a free'), ('b', 'Gauntlet Dark Legacy'), ('b', 't-shirt!'), ('r', 'Find all 13 Rune Stones,'),
        ('r', 'Defeat Skorne and,'), ('r', 'Destroy Garm to win!'), ('r', 'Contest ends December 31, 2000.'),
        ('r', 'While supplies last.'), ('r', 'Press any **TURBO** button for complete details.')],
    ('/contest', 6): [
        ('r', 'Press any TURBO button for next screen.'), ('b', 'CONGRATULATIONS!'),
        ('r', 'You may have won a free'), ('r', 'Gauntlet Dark Legacy'), ('r', 't-shirt!'), ('b', 'PASSWORD:'),
        ('r', 'Contest ends December 31, 2000')],
    ('/contest2', 0): [('s', '99th'), ('s', 'LEVEL')] + _RULES_1 + [
        ('r', 'The 99th LEVEL Sweepstakes is open to all legal residents')],
    ('/contest2', 1): [
        ('r', 'Press any TURBO button for next screen.'), ('b', 'To enter:'),
        ('r', 'To enter, play the Gauntlet Dark Legacy arcade game at your local'),
        ('r', 'arcade and raise any character to level 99 on the same'),
        ('r', 'arcade machine to receive a validation code. Send the validation code on a'),
        ('r', '3 X 5 card with your name, age, address, and phone number and send'),
        ('r', 'it to the address below. Participants may also enter the Sweepstakes'),
        ('r', 'without purchase by sending a 3X 5 card with their name, address,'),
        ('r', 'age, and phone number to the address below:'), ('r', '"99th LEVEL Sweepstakes Entries"'),
        ('r', 'Midway Games West Inc.'), ('r', '675 Sycamore Dr.'), ('r', 'Milpitas, CA 95035'),
        ('r', 'No mechanical reproductions or facsimile enteries permitted.'), ('r', 'pg. 2')],
    ('/contest2', 2): [
        ('r', 'Press any TURBO button for next screen.'), ('b', 'Selection:'),
        ('r', 'One winner will be randomly selected on January 12, 2001 by an'),
        ('r', 'authorized representative of Midway Games West Inc.,'),
        ('r', 'All decisions of the judges are final and binding in all respects.'), ('b', 'Odds:'),
        ('r', 'Odds will depend on the number of entries.'), ('b', 'Prizes:'),
        ('r', 'One (1) dedicated 27" Gauntlet Dark Legacy coin-operated arcade'),
        ('r', 'machine. ( aproximate value: $4,995.)'), ('r', 'pg 3.')],
    ('/contest2', 3): _REQ,
    ('/contest2', 4): _notif('99th LEVEL', 'of selection of winning entry.'),
    ('/contest2', 5): [
        ('b', '99th LEVEL'), ('b', 'SWEEPSTAKES'), ('r', 'Chance to Win a'), ('r', 'Gauntlet Dark Legacy'),
        ('r', 'Arcade Game.'), ('r', 'Contest ends December 31, 2000.'),
        ('r', 'Press any **TURBO** button for complete details.')],
    ('/contest2', 6): [
        ('r', 'Press any TURBO button for next screen.'), ('b', 'CONGRATULATIONS!'),
        ('r', 'You may enter the 99th LEVEL'), ('r', 'SWEEPSTAKES.'), ('b', 'PASSWORD:'),
        ('r', 'Contest ends December 31, 2000.')],
}

_cache = {}


def font(style, px):
    k = (style, round(px * 4) / 4)
    if k not in _cache:
        name, wght = STYLE[style]
        f = ImageFont.truetype(str(FONTS / name), size=max(1, int(round(px))), layout_engine=ImageFont.Layout.BASIC)
        if wght:
            f.set_variation_by_axes([wght])
        _cache[k] = f
    return _cache[k]


def runs(style, text):
    """[(style, text)] for inline **bold** (serif bold inside serif regular)."""
    out, bold = [], False
    for part in text.split('**'):
        if part:
            out.append(({'r': 'b', 'gr': 'gb'}.get(style, style) if bold else style, part))
        bold = not bold
    return out


def render(style, text, px, sx=1.0):
    """Coverage of a line set at `px` pixels (font size), scaled horizontally by sx; float 0..1, plus the
    baseline row.  Rendered at 4x the requested size and box-reduced (good anti-aliasing at any size)."""
    ss = 4
    parts = runs(style, text)
    fs = [font(st, px * ss) for st, _ in parts]
    asc = max(f.getmetrics()[0] for f in fs); desc = max(f.getmetrics()[1] for f in fs)
    widths = [f.getlength(t) for f, (_, t) in zip(fs, parts)]
    W = int(sum(widths)) + 8 * ss; H = asc + desc + 4 * ss
    im = Image.new('L', (W, H), 0); d = ImageDraw.Draw(im)
    x = 2 * ss
    for f, (_, t), w in zip(fs, parts, widths):
        d.text((x, 2 * ss + asc), t, font=f, fill=255, anchor='ls'); x += w
    if sx != 1.0:
        im = im.resize((max(1, int(round(W * sx))), H), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0, 2 * ss + asc


def reduce(cov4, ox, oy, f=4):
    """Box-reduce a coverage rendered at f x, offset (ox, oy) in fine pixels, to 1x."""
    h, w = cov4.shape
    H = (h + oy + f - 1) // f + 1; W = (w + ox + f - 1) // f + 1
    big = np.zeros((H * f, W * f), np.float32); big[oy:oy + h, ox:ox + w] = cov4
    return big.reshape(H, f, W, f).mean((1, 3))


def fit(cov, style, text, sizes=None, scales=(0.95, 0.97, 0.99, 1.01, 1.03, 1.06, 1.09, 1.12), region=None):
    """Best (score, px, sx, x, y, ox, oy) of a line in the coverage map (1x).  x, y: top-left of the 1x template
    whose fine offsets are (ox, oy) quarter texels; the line's 4x origin is then (4x - ox, 4y - oy) in 4x pixels."""
    import cv2
    sizes = sizes or [s / 4 for s in range(24, 200)]
    tgt = cov if region is None else cov[region[0]:region[1], region[2]:region[3]]
    best = (-1,)
    for px in sizes:
        for sx in scales:
            c4, _ = render(style, text, px, sx)
            t = reduce(c4, 0, 0)
            if t.shape[0] >= tgt.shape[0] or t.shape[1] >= tgt.shape[1] or t.sum() < 2:
                continue
            r = cv2.matchTemplate(tgt, t, cv2.TM_CCORR_NORMED)
            _, mv, _, ml = cv2.minMaxLoc(r)
            if mv > best[0]:
                best = (mv, px, sx, ml[0], ml[1], 0, 0)
    if best[0] < 0:
        return best
    mv, px, sx, x, y, _, _ = best
    # refine size and sub-texel offset around the best
    c = best
    for px2 in (px - 0.125, px, px + 0.125):
        for sx2 in (sx - 0.01, sx, sx + 0.01):
            c4, _ = render(style, text, px2, sx2)
            for oy in range(4):
                for ox in range(4):
                    t = reduce(c4, ox, oy)
                    y0, x0 = y - 1, x - 1
                    if y0 < 0 or x0 < 0:
                        continue
                    win = tgt[y0:y0 + t.shape[0] + 2, x0:x0 + t.shape[1] + 2]
                    if win.shape[0] < t.shape[0] or win.shape[1] < t.shape[1]:
                        continue
                    r = cv2.matchTemplate(win, t, cv2.TM_CCORR_NORMED)
                    _, v, _, l = cv2.minMaxLoc(r)
                    if v > c[0]:
                        c = (v, px2, sx2, x0 + l[0], y0 + l[1], ox, oy)
    if region is not None:
        c = c[:3] + (c[3] + region[2], c[4] + region[0]) + c[5:]
    return c


def fit_any(cov, style, text, **kw):
    """fit() over the style's alternatives: (fit tuple, chosen style)."""
    best = None
    for st in ALTS[style]:
        f = fit(cov, st, text, **kw)
        if best is None or f[0] > best[0][0]:
            best = (f, st)
    return best


def words(style, text, px, sx):
    """(word text, run style, x offset in the 4x render) of every word of a line, from the same layout as render()."""
    ss = 4
    x = 2 * ss
    out = []
    for st, t in runs(style, text):
        f = font(st, px * ss)
        pos = 0
        for w in t.split(' '):
            if w:
                out.append((w, st, (x + f.getlength(t[:pos])) * sx))
            pos += len(w) + 1
        x += f.getlength(t)
    return out


def refine_words(cov, style, text, line_fit, reach=3):
    """Each word moved on its own (same size and scale as the line, +-reach texels, quarter-texel steps) to the
    original's spacing.  Returns [(word, run style, x4, y4, score)] in 4x page pixels (top-left of the word render)."""
    import cv2
    score, px, sx, x, y, ox, oy = line_fit
    lx4, ly4 = 4 * x + ox, 4 * y + oy
    out = []
    for w, st, wx in words(style, text, px, sx):
        c4, _ = render(st, w, px, sx)
        # the word render has its own 2*ss left margin, as the line render: align its origin
        px4 = lx4 + wx - 8 * sx if sx != 1.0 else lx4 + wx - 8
        best = (-1, px4, ly4)
        for oyy in range(4):
            for oxx in range(4):
                t = reduce(c4, oxx, oyy)
                bx = int(np.floor((px4 - oxx) / 4)) - reach; by = int(np.floor((ly4 - oyy) / 4)) - 2
                if bx < 0 or by < 0:
                    continue
                win = cov[by:by + t.shape[0] + 4, bx:bx + t.shape[1] + 2 * reach]
                if win.shape[0] < t.shape[0] or win.shape[1] < t.shape[1] or t.sum() < 1:
                    continue
                r = cv2.matchTemplate(win, t, cv2.TM_CCORR_NORMED)
                _, v, _, l = cv2.minMaxLoc(r)
                if v > best[0]:
                    best = (v, 4 * (bx + l[0]) + oxx, 4 * (by + l[1]) + oyy)
        # keep the line's baseline unless the word clearly sits elsewhere
        v, X, Y = best
        if v < 0.6:
            X, Y = px4, ly4
        out.append((w, st, X, Y, v))
    # one baseline for the line: median vertical position (words of a line never sit on different rows)
    ym = float(np.median([o[3] for o in out]))
    return [(w, st, X, ym, v) for w, st, X, Y, v in out]
