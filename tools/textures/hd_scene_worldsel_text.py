"""Select-a-Journey stamps (COMPLETE, TRAVELED: /worldsel 41 and 360, 128 x 128 alpha-intensity) re-set in a real font.

The original is a rotated capsule outline around bold serif capitals (a Times-style face). The capsule angle, length,
height and line weight and the text band are measured from the original alpha in its un-rotated frame; the stamp is
redrawn there at 16x with PT Serif Bold (SIL OFL, the nearest open serif to the original capitals), rotated back,
centred on the original and reduced to 4x. Colour is the original's flat ink colour; there is no marker or speck:
everything outside the drawn capsule and letters is alpha 0.
"""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONTS = Path('D:/Arcade/AI/upscalers/fonts_fantasy')
FACE = 'PT_Serif-Web-Bold.ttf'
SS = 16                                    # drawing scale (source texels)


def _rot(a, deg, size=None):
    im = Image.fromarray(np.clip(a * 255 + .5, 0, 255).astype(np.uint8))
    return np.asarray(im.rotate(deg, resample=Image.BICUBIC, expand=False), np.float32) / 255


def measure(alpha):
    h, w = alpha.shape
    big = np.asarray(Image.fromarray((alpha * 255).astype(np.uint8)).resize((w * 4, h * 4), Image.BICUBIC), np.float32) / 255
    big = np.pad(big, ((h * 2, h * 2), (w * 2, w * 2)))          # 2x canvas: the rotated capsule is not clipped
    ys, xs = np.nonzero(big > 0.3)
    cy, cx = ys.mean(), xs.mean()
    best = None
    for deg in np.arange(-90, 90, 0.5):
        r = _rot(big, deg)
        yy, xx = np.nonzero(r > 0.3)
        hh = np.percentile(yy, 99.5) - np.percentile(yy, 0.5)
        if best is None or hh < best[0]:
            best = (hh, deg)
    deg = best[1]
    r = _rot(big, deg)
    yy, xx = np.nonzero(r > 0.3)
    y0, y1, x0, x1 = yy.min(), yy.max(), xx.min(), xx.max()
    mid = r[:, x0 + (x1 - x0) // 4: x1 - (x1 - x0) // 4]
    prof = (mid > 0.4).mean(1)
    rows = np.nonzero(prof > 0.85)[0]                 # the two long border lines
    top = rows[rows < (y0 + y1) / 2]; bot = rows[rows > (y0 + y1) / 2]
    border = max(1.0, (len(top) + len(bot)) / 2)
    inner0, inner1 = (top.max() + 1 if len(top) else y0 + 3), (bot.min() - 1 if len(bot) else y1 - 3)
    band = r[inner0 + 2:inner1 - 1, :]
    nb = band.shape[0]
    cap_r = (y1 - y0) / 2
    core = band[nb // 5:nb - nb // 5]                 # middle rows: letters only, never the border
    cols = np.nonzero((core > 0.4).any(0))[0]
    cols = cols[(cols > x0 + cap_r * 0.7) & (cols < x1 - cap_r * 0.7)]
    c0, c1 = cols.min(), cols.max() + 1
    mc = band[:, c0 + (c1 - c0) // 6:c1 - (c1 - c0) // 6]
    trows = np.nonzero((mc > 0.4).mean(1) > 0.06)[0]
    inner0 += 1
    return dict(deg=float(deg), x0=x0 / 4, x1=x1 / 4, y0=y0 / 4, y1=y1 / 4,
                border=border / 4, tx0=c0 / 4, tx1=c1 / 4,
                ty0=(inner0 + 1 + trows.min()) / 4, ty1=(inner0 + 2 + trows.max()) / 4)


def stamp(src_rgba, word):
    alpha = src_rgba[..., 3]
    h, w = alpha.shape
    ink = src_rgba[..., :3][alpha > 0.5].max(0)
    ink = np.where(ink > 0.5, 1.0, 0.0) if (ink.max() > 0.9) else ink
    m = measure(alpha)
    S = SS
    can = Image.new('L', (w * 2 * S, h * 2 * S), 0)
    d = ImageDraw.Draw(can)
    # capsule in the un-rotated frame (same frame as measure(): rotate(deg) about the image centre)
    bw = max(2, int(round(m['border'] * S * 1.0)))
    box = [m['x0'] * S + bw / 2, m['y0'] * S + bw / 2, m['x1'] * S - bw / 2, m['y1'] * S - bw / 2]
    d.rounded_rectangle(box, radius=(box[3] - box[1]) / 2, outline=255, width=bw)
    # letters fitted to the measured text band
    th = (m['ty1'] - m['ty0']) * S
    tw = (m['tx1'] - m['tx0']) * S
    f = ImageFont.truetype(str(FONTS / FACE), 400)
    bb = f.getbbox(word, anchor='ls')
    cap = -bb[1]
    size = 400 * th / cap
    f = ImageFont.truetype(str(FONTS / FACE), int(round(size)))
    bb = f.getbbox(word, anchor='ls')
    lay = Image.new('L', (bb[2] - bb[0] + 8, bb[3] - bb[1] + 8), 0)
    ImageDraw.Draw(lay).text((4 - bb[0], 4 - bb[1]), word, font=f, fill=255, anchor='ls')
    lay = lay.crop(lay.getbbox())
    lay = lay.resize((int(round(tw)), int(round(th))), Image.LANCZOS)
    can.paste(255, (int(round(m['tx0'] * S)), int(round(m['ty0'] * S))), lay)
    a = np.asarray(can.rotate(-m['deg'], resample=Image.BICUBIC), np.float32)[h * S // 2:h * S // 2 + h * S, w * S // 2:w * S // 2 + w * S] / 255
    a4 = np.asarray(Image.fromarray((a * 255 + .5).astype(np.uint8)).resize((w * 4, h * 4), Image.LANCZOS), np.float32) / 255
    a4 = np.clip(a4, 0, 1)
    a4[a4 < 0.02] = 0                               # no faint specks
    small = np.asarray(Image.fromarray((a4 * 255 + .5).astype(np.uint8)).resize((w, h), Image.BOX), np.float32) / 255
    x, y = alpha - alpha.mean(), small - small.mean()
    ncc = float((x * y).sum() / (np.linalg.norm(x) * np.linalg.norm(y) + 1e-6))
    rgba = np.dstack([np.broadcast_to(ink, a4.shape + (3,)), a4]).astype(np.float32)
    return rgba, dict(deg=round(m['deg'], 1), font=FACE, ncc=round(ncc, 3), cap_px=round(th / S * 4, 1))
