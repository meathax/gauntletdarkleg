"""Realm boss keys (BOSSKEY): one 3D gold key per realm, modelled on the arcade's 20-picture turning flipbook of that
realm's key (items/level<A5|B6|C5|D5|G5|I5|J5|K5>, 32 x 64 pictures).

    blender -b --factory-startup -P tools/props3d/make_bosskeys.py -- OUT_DIR [castle mount ...] [--turn N] [--bake] [--views]

--turn N   renders N turntable pictures per key (64 x 128, orthographic, the arcade card's frame) for the comparison with
           the arcade pictures (tools/props3d/bosskey_compare.py)
--bake     bakes and exports like make_props2.py (albedo / normal / roughness / metallic / emission / AO + mesh.bin)

Authoring frame: the arcade picture's pixels. px(x, y) maps picture column x (0..32) and row y (0..64, down) to Blender
X / Z, 0.04 units per pixel, the card's centre at the origin; the picture side faces -Y (the camera at model angle 0).
Each key is drawn as it appears in its face-on picture `face` (0 or 10); a key authored from picture 10 is turned
round 180 degrees so picture 0 is its front.
"""
import bpy, bmesh, math, os, sys
from mathutils import Vector, Matrix
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_props as mp  # noqa: E402
from make_props import C, m_simple, m_gem, cyl, box, sph, torus, from_bm, lathe, sweep, slab, join, add_mod, assign, nodes_of, setp  # noqa: E402
from make_props2 import poly_path, rod, consistent_normals  # noqa: E402

ARGS = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
OUT = os.path.abspath(ARGS[0] if ARGS else 'bosskeys_out')
TURN = int(ARGS[ARGS.index('--turn') + 1]) if '--turn' in ARGS else 0
BITFLIP = -1 if os.environ.get('BK_BITFLIP') else 1           # comparison runs: the bit on the other side
ELEV = float(os.environ.get('BK_ELEV', '24'))                    # turntable camera elevation, degrees
WANT = [a for i, a in enumerate(ARGS[1:], 1) if not a.startswith('--') and ARGS[i - 1] != '--turn']

S = 0.04


def px(x, y, d=0.0):
    return ((x - 16.0) * S, d * S, (32.0 - y) * S)


def P(v):
    return v * S


# ------------------------------------------------------------------ materials

def m_keygold(name='gold', mid=(0.95, 0.67, 0.10)):
    """Polished gold: bright, smooth, rubbed edges brighter, cavities a little darker (the arcade keys are rendered gold
    with strong highlights and warm dark sides)."""
    # high contrast like the arcade pictures: mirror-polished (roughness 0.07..0.16), rubbed edges bright yellow, crevices
    # deep olive-brown (wear 0.9), and a faint warm self-glow so the key still reads in the darkest levels
    return m_simple(name, (mid[0] * 0.80, mid[1] * 0.72, mid[2] * 0.55), mid, (0.07, 0.16), 1.0, 3.0, 0.03, 90.0, wear=0.9,
                    hi=(1.0, min(1.0, mid[1] * 1.22), min(1.0, mid[2] * 2.4)),
                    emis=(mid[0] * 0.9, mid[1] * 0.7, mid[2] * 0.4), emis_strength=0.12)


def m_patina(name='patina'):
    """Olive-gold axe blade of the Town key (the arcade blade is a greener, duller gold than the rest)."""
    return m_simple(name, (0.36, 0.36, 0.10), (0.66, 0.62, 0.24), (0.30, 0.48), 1.0, 10.0, 0.18, 60.0, wear=0.7,
                    hi=(0.80, 0.74, 0.34))


# ------------------------------------------------------------------ parts (picture pixels)

def tube(pts, r, mat, squash=1.0, steps=None, caps=True):
    """Round tube through picture points (x, y), radius r pixels."""
    w = [px(x, y) for x, y in pts]
    n = steps or max(6, 5 * len(pts))
    o = sweep(poly_path(w), lambda t: P(r), mat, steps=n, seg=10, squash=squash)
    out = [o]
    if caps:
        out += [sph(P(r), w[0], mat, seg=10, scale=(1, squash, 1)), sph(P(r), w[-1], mat, seg=10, scale=(1, squash, 1))]
    return out


def smooth_path(pts, n=48, closed=False):
    """Catmull-Rom through picture points."""
    P_ = list(pts)
    if closed: P_ = [P_[-1]] + P_ + [P_[0], P_[1]]
    else: P_ = [P_[0]] + P_ + [P_[-1]]
    out = []
    segs = len(P_) - 3
    for i in range(segs):
        p0, p1, p2, p3 = P_[i], P_[i + 1], P_[i + 2], P_[i + 3]
        for k in range(n // segs + 1):
            t = k / (n // segs + 1)
            out.append(tuple(0.5 * ((2 * p1[j]) + (-p0[j] + p2[j]) * t + (2 * p0[j] - 5 * p1[j] + 4 * p2[j] - p3[j]) * t * t
                                    + (-p0[j] + 3 * p1[j] - 3 * p2[j] + p3[j]) * t ** 3) for j in range(2)))
    out.append(P_[-2])
    return out


def plate(outline, thick, mat, bevel=0.35, d=0.0):
    """Flat plate from a picture outline (x, y), thickness in pixels along Y, centred at depth d."""
    o = slab([(px(x, y)[0], px(x, y)[2]) for x, y in outline], P(thick), mat, bevel=P(bevel))
    o.location.y = P(d)
    return o


def shaft(y0, y1, r, mat, x=16.0):
    return cyl(P(r), P(y1 - y0), px(x, (y0 + y1) / 2), mat, verts=14)


def collar(y, r, h, mat, x=16.0):
    return cyl(P(r), P(h), px(x, y), mat, verts=18, bevel=P(0.25))


def ball(x, y, r, mat, scale=(1, 1, 1), d=0.0):
    return sph(P(r), px(x, y, d), mat, scale=scale, seg=20)


def comb_bit(y0, n, length, pitch, th, mat, x0=16.0, side=1, depth=1.6, end_bar=False):
    """Bit of n prongs pointing to side (+1 = picture right)."""
    side *= BITFLIP
    parts = []
    for i in range(n):
        y = y0 + i * pitch
        parts.append(box((P(length), P(depth), P(th)), px(x0 + side * length / 2, y), mat, bevel=P(0.3)))
    if end_bar:
        parts.append(box((P(th), P(depth), P(pitch * (n - 1) + th)), px(x0 + side * (length - th / 2), y0 + pitch * (n - 1) / 2), mat, bevel=P(0.3)))
    return parts


def ward_bit(y0, y1, w, mat, x0=16.0, side=1, depth=1.8, notches=((0.45, 0.4, 0.5),)):
    """Classic key bit: a block w pixels wide from the shaft, with rectangular notches (centre share, width share, depth share)
    cut by placing raised steps instead (so the silhouette shows the wards)."""
    h = y1 - y0
    side *= BITFLIP
    parts = [box((P(w * 0.45), P(depth), P(h)), px(x0 + side * w * 0.225, (y0 + y1) / 2), mat, bevel=P(0.3))]
    # outer wards: blocks at the far end separated by notches
    segs = [(0.0, 1.0)]
    for c, ww, _ in notches:
        a, b = c - ww / 2, c + ww / 2
        nxt = []
        for s0, s1 in segs:
            if b <= s0 or a >= s1: nxt.append((s0, s1)); continue
            if a > s0: nxt.append((s0, a))
            if b < s1: nxt.append((b, s1))
        segs = nxt
    for s0, s1 in segs:
        parts.append(box((P(w * 0.6), P(depth), P(h * (s1 - s0))), px(x0 + side * w * 0.68, y0 + h * (s0 + s1) / 2), mat, bevel=P(0.3)))
    return parts


# ------------------------------------------------------------------ the keys

def key_castle():
    """Castle (A5): a bat perched on the shaft, its broad membrane wings spread wide and low (tips at the outer top,
    scalloped lower edges), small eared head; blocky bit. Wings drawn as in the arcade picture where they face the
    camera, then turned WING_YAW about the shaft and swept back WING_SWEEP each (38 degrees: best silhouette match, bosskey_compare.py)."""
    g, eye = m_keygold(), m_gem('eye', (0.95, 0.10, 0.05), 2.0)
    wy, ws = float(os.environ.get('BK_WY', '0')), float(os.environ.get('BK_WS', '38'))
    left = [(2, 10), (5, 10.8), (8.5, 12.5), (12.6, 15.5), (13.4, 20), (12.8, 24.6), (10.2, 24.9), (8.2, 23.2), (6.2, 24.2),
            (4.6, 22.0), (4.0, 18.0), (3.0, 13.0)]
    wings = []
    for side in (-1, 1):
        pts = left if side < 0 else [(32 - x, y) for x, y in reversed(left)]
        w = [plate(pts, 1.3, g, bevel=0.4)]
        mx = lambda x: x if side < 0 else 32 - x
        w += tube([(mx(13.0), 15.8), (mx(8.5), 12.3), (mx(2.2), 10.2)], 0.75, g)        # leading edge (arm)
        for tip in ((4.4, 21.8), (8.2, 23.0), (4.0, 16.5)):                               # finger bones
            w += tube([(mx(5.0), 11.2), (mx(tip[0]), tip[1])], 0.5, g)
        wo = join(w, 'wing')
        wo.data.transform(Matrix.Translation(Vector(px(16 + side * 3.2, 0))) @ Matrix.Rotation(math.radians(side * ws), 4, 'Z')
                          @ Matrix.Translation(-Vector(px(16 + side * 3.2, 0))))
        wings.append(wo)
    wj = join(wings, 'wings')
    wj.rotation_euler = (0, 0, math.radians(wy))
    body = [ball(16, 20.0, 2.4, g, scale=(1.0, 1.1, 1.7)), ball(16, 15.8, 1.9, g, scale=(1, 1.05, 1))]
    body += tube([(15.1, 14.8), (14.4, 12.6)], 0.6, g) + tube([(16.9, 14.8), (17.6, 12.6)], 0.6, g)      # ears
    body += [ball(15.2, 15.9, 0.55, eye, d=-1.6), ball(16.8, 15.9, 0.55, eye, d=-1.6)]
    body += tube([(15.0, 24.0), (14.4, 27.2)], 0.75, g) + tube([(17.0, 24.0), (17.6, 27.2)], 0.75, g)  # legs gripping the shaft
    parts = [wj] + body
    parts += [shaft(24, 51, 1.35, g), collar(28.5, 2.1, 1.5, g), collar(37, 1.8, 1.3, g)]
    parts += ward_bit(39, 52, 8.5, g, notches=((0.5, 0.25, 0.5),), depth=2.4)
    parts.append(ball(16, 52.0, 1.6, g))
    return parts, 0


def spike(x0, y0, x1, y1, r, mat, d0=0.0, d1=None):
    """Tapered horn / spike from picture point (x0, y0) to (x1, y1), depth d0 -> d1 pixels."""
    d1 = d0 if d1 is None else d1
    return sweep(poly_path([px(x0, y0, d0), px(x1, y1, d1)]), lambda t: P(r * (1 - t) + 0.1), mat, steps=10, seg=8)


def key_mount():
    """Mountain (B6): a massive horned dragon's head in profile - deep skull, long snout to the card's edge, the lower jaw
    dropped wide, red eyes, a horn swept back from the brow, a spiked frill behind; thick neck into the shaft. Drawn as
    the arcade picture with the snout to the right (picture 8)."""
    g, eye = m_keygold(), m_gem('eye', (1.0, 0.06, 0.02), 3.0)
    parts = [ball(11.5, 16.5, 5.0, g, scale=(1.05, 1.6, 1.0))]                           # deep skull
    upper = [(12, 13.5), (18, 13.8), (24, 14.6), (30.6, 15.2), (31.4, 17.4), (29.5, 19.6), (22, 20.2), (16, 20.8), (12, 20.5)]
    lower = [(11, 21.0), (18, 22.6), (24, 25.2), (29, 27.8), (28.6, 29.8), (23, 28.8), (17, 26.8), (12, 25.2)]
    for outline, th, bv in ((upper, 6.0, 2.4), (lower, 4.4, 1.6)):                   # chunky snout and dropped lower jaw
        o = plate(outline, th, g, bevel=bv)
        add_mod(o, 'SUBSURF', levels=2, render_levels=2)
        parts.append(o)
    parts.append(ball(14.5, 22.5, 3.2, g, scale=(1.0, 1.3, 1.3)))                       # jaw hinge / throat
    for d in (-1.3, 1.3):                                                                 # horns from the brow, swept back
        horn = smooth_path([(11.5, 13.0), (8.5, 9.5), (5.5, 6.5), (2.6, 4.2)], n=20)
        parts.append(sweep(poly_path([px(x, y, d * (1 + 0.6 * i / 20)) for i, (x, y) in enumerate(horn)]),
                           lambda t: P(2.1 * (1 - t) + 0.15), g, steps=24, seg=10))
    frill = [(9.5, 14.0), (3.8, 15.2), (6.6, 17.4), (3.4, 19.4), (6.6, 20.4), (4.8, 22.6), (10.5, 21.5)]
    for d in (-4.0, 0.0, 4.0):
        parts.append(plate(frill, 1.6, g, bevel=0.45, d=d))
    for (x0, y0, x1, y1, r) in ((14, 12.4, 16.5, 9.4, 0.9), (17, 13.8, 19.5, 11.6, 0.7)):
        parts.append(spike(x0, y0, x1, y1, r, g))                                         # crest spikes
    for d in (-1, 1):
        parts.append(ball(15.2, 17.6, 1.35, eye, scale=(1.2, 0.6, 0.85), d=d * 5.6))      # red eyes
        parts.append(ball(15.0, 15.8, 1.1, g, scale=(2.0, 0.8, 0.6), d=d * 5.2))          # brow ridges
        parts.append(spike(13, 18.5, 9.5, 20.0, 1.1, g, d * 6.0, d * 9.0))                 # cheek spikes to the sides
        parts.append(ball(30.2, 16.6, 0.5, g, d=d * 1.2))                                 # nostrils
    for x in (21, 24, 27):                                                                # fangs
        parts.append(lathe([(P(0.6), 0.0), (P(0.0), P(2.2))], g, seg=6, loc=px(x, 19.4), rot=(math.pi, 0, 0)))
        parts.append(lathe([(P(0.5), 0.0), (P(0.0), P(1.8))], g, seg=6, loc=px(x - 1.5, 24.6 + (x - 21) * 0.45)))
    parts += [shaft(23, 58.5, 1.9, g), collar(30, 2.6, 1.8, g), collar(44, 2.4, 1.5, g)]
    parts += ward_bit(46, 60.5, 9.5, g, side=-1, notches=((0.35, 0.18, 0.5), (0.7, 0.18, 0.5)), depth=3.2)
    return parts, 10


def key_desert():
    """Desert (C5): an ankh - a broad flat ribbon loop over a flared cross-bar; small ward bit."""
    g = m_keygold()
    loop = smooth_path([(16, 23.5), (12.0, 17), (10.8, 10), (12.5, 4.8), (16, 3.0), (19.5, 4.8), (21.2, 10), (20.0, 17), (16, 23.5)], n=64)
    parts = [sweep(poly_path([px(x, y) for x, y in loop]), lambda t: P(1.5), g, steps=76, seg=12, squash=1.5)]
    bar = [(6.0, 21.8), (11, 23.4), (16, 23.6), (21, 23.4), (26.0, 21.8), (26.0, 27.2), (21, 26.2), (16, 26.0), (11, 26.2), (6.0, 27.2)]
    parts.append(plate(bar, 3.0, g, bevel=0.7))
    parts += [shaft(25, 58, 1.3, g), ball(16, 25, 2.1, g)]
    parts += ward_bit(45, 58.5, 7.5, g, side=-1, notches=((0.4, 0.22, 0.5), (0.78, 0.15, 0.5)), depth=2.4)
    return parts, 0


def key_forest():
    """Forest (D5): a spiky star whose top edge is hollowed into a crescent, spun with a spider's web; ringed shaft and a
    ward bit."""
    g = m_keygold()
    tips = [(3.0, 5.5), (29.0, 4.5), (29.5, 18.5), (24.5, 27), (7.5, 27), (2.5, 19.0)]
    pts = [tips[0], (10.5, 11.5), (16, 12.5), (21.5, 11.0), tips[1], (23.0, 14.5), tips[2], (21.3, 20.6), tips[3], (16, 22.5), tips[4],
           (10.7, 20.6), tips[5], (9.0, 14.5)]
    parts = [plate(pts, 1.6, g, bevel=0.45)]
    c = (16, 17)
    for d in (-0.95, 0.95):                                                               # web strands, both faces
        for t in tips + [(16, 12.0)]:
            w = tube([c, t], 0.5, g, caps=False)
            for o in w: o.location.y += P(d)
            parts += w
        for k in (0.33, 0.6, 0.85):
            ring = [(c[0] + (x - c[0]) * k, c[1] + (y - c[1]) * k) for x, y in tips] + [(c[0] + (tips[0][0] - c[0]) * k, c[1] + (tips[0][1] - c[1]) * k)]
            w = tube(ring, 0.42, g, caps=False, steps=70)
            for o in w: o.location.y += P(d)
            parts += w
    parts.append(ball(16, 17, 1.9, g, scale=(1, 1.4, 1)))
    parts += [shaft(24, 58, 1.5, g), collar(27.5, 2.3, 1.6, g), collar(30.5, 1.9, 1.2, g), collar(44, 2.2, 1.6, g), collar(57.5, 2.0, 1.4, g)]
    parts += ward_bit(45, 56.5, 7.5, g, notches=((0.5, 0.3, 0.5),), depth=2.4)
    return parts, 0


def key_town():
    """Town (G5): a crenellated U-shaped bow on a twisted shaft with a big hooked axe blade of olive gold. Authored as
    picture 10."""
    g, pat = m_keygold(), m_patina()
    parts = []
    parts.append(box((P(16), P(2.4), P(2.0)), px(16, 9.4), g, bevel=P(0.4)))
    for x in (9.0, 23.0):
        parts.append(box((P(2.2), P(2.4), P(8.0)), px(x, 6.0), g, bevel=P(0.4)))
        parts.append(box((P(3.6), P(2.6), P(1.8)), px(x, 2.6), g, bevel=P(0.4)))
    parts += tube([(10.5, 3.4), (16, 8.8)], 0.9, g) + tube([(21.5, 3.4), (16, 8.8)], 0.9, g)
    parts += [shaft(10, 57, 1.05, g)]
    for y in [11 + 1.5 * i for i in range(30)]:                                           # twisted rope shaft
        parts.append(ball(16, y, 1.3, g, scale=(1, 1, 0.75)))
    parts.append(lathe([(P(0.0), 0.0), (P(1.2), P(3.5))], g, seg=10, loc=px(16, 60.5)))
    parts += [collar(57, 1.6, 1.0, g)]
    blade = smooth_path([(16.8, 31), (19.5, 33.5), (22.0, 36.5), (24.5, 40), (25.5, 44), (24.5, 47.5), (21.8, 49.0), (23.2, 51.5),
                         (22.5, 55), (19.8, 58.5), (16.8, 61)], n=48)
    parts.append(plate(blade + [(16.8, 31)], 1.5, pat, bevel=0.45))
    return parts, 10


def snowflake(c, g, d, scale=1.0, r=1.15):
    parts = []
    for k in range(8):
        a = math.radians(90 + 45 * k)
        L = (11.0 if k % 2 == 0 else 10.0) * scale
        tip = (c[0] + L * math.cos(a), c[1] - L * math.sin(a))
        parts += tube([c, tip], r, g)
        for f in (0.42, 0.72):
            b = (c[0] + L * f * math.cos(a), c[1] - L * f * math.sin(a))
            for s in (-1, 1):
                aa = a + s * math.radians(50)
                e = (b[0] + 3.6 * scale * (1 - f * 0.4) * math.cos(aa), b[1] - 3.6 * scale * (1 - f * 0.4) * math.sin(aa))
                parts += tube([b, e], r * 0.8, g)
    for o in parts: o.location.y += P(d)
    return parts


def key_ice():
    """Ice (I5): a broad frost crystal - stacked layers of forked arms round a dark core; ring collar and a three-prong
    bit."""
    g, dark = m_keygold(), m_keygold('dark', (0.62, 0.38, 0.08))
    c = (16, 16.5)
    parts = [ball(c[0], c[1], 3.0, dark, scale=(1, 1.1, 1))]
    parts += snowflake(c, g, 0.0)
    parts += snowflake(c, g, -1.9, 0.78, 0.9) + snowflake(c, g, 1.9, 0.78, 0.9)
    parts += [shaft(26, 56, 1.35, g), collar(44.5, 2.3, 1.8, g), collar(56, 1.9, 1.3, g)]
    parts += comb_bit(48, 3, 10.0, 2.8, 1.4, g, side=1, depth=1.6)
    return parts, 0


def key_dream():
    """Dream (J5): a spiked ring (a sun) on a writhing serpent shaft ending in a small curled bit."""
    g = m_keygold()
    c, R = (16, 18), 9.8
    parts = [torus(P(R), P(1.7), px(*c), g, seg=48, mseg=12)]
    for k in range(8):
        a = math.radians(90 + 45 * k)
        base = (c[0] + (R + 1.2) * math.cos(a), c[1] - (R + 1.2) * math.sin(a))
        o = lathe([(P(1.3), 0.0), (P(0.0), P(4.0))], g, seg=8, loc=px(*base))
        o.rotation_euler = (0, math.pi / 2 - a, 0)
        parts.append(o)
    wave = smooth_path([(16, 29.0), (18.0, 32.5), (15.0, 36.5), (13.2, 40.5), (16.0, 44.5), (18.3, 47.5), (16.5, 50.5)], n=44)
    parts.append(sweep(poly_path([px(x, y) for x, y in wave]), lambda t: P(1.3 - 0.25 * t), g, steps=54, seg=10))
    curl = smooth_path([(16.5, 50.5), (15.2, 53.5), (13.2, 56.0), (15.5, 58.0), (18.3, 57.0), (18.8, 54.2), (17, 52.8)], n=30)
    parts.append(sweep(poly_path([px(x, y) for x, y in curl]), lambda t: P(1.1), g, steps=40, seg=10, squash=1.4))
    parts.append(plate([(16.5, 49.5), (21.0, 50.5), (22.0, 54.0), (19.8, 56.0), (17.5, 53.5)], 1.6, g, bevel=0.45))
    return parts, 0


def key_sky():
    """Sky (K5): a golden skull-orb before an upright triangle, two bones crossed behind it; comb bit."""
    g = m_keygold()
    tri = [(16, 4.6), (27.0, 26.2), (5.0, 26.2), (16, 4.6)]
    parts = []
    for a, b in zip(tri, tri[1:]):
        parts += tube([a, b], 1.1, g, squash=1.3)
    bones = []
    for (xa, ya), (xb, yb) in (((3.0, 11.8), (24.5, 21.5)), ((29.0, 11.2), (7.5, 21.5))):
        bones += tube([(xa, ya), (xb, yb)], 1.0, g)
        for ex, ey in ((xa, ya), (xb, yb)):
            dx, dy = xb - xa, yb - ya; L = math.hypot(dx, dy); nx, ny = -dy / L, dx / L
            bones.append(ball(ex + nx * 1.0, ey + ny * 1.0, 1.35, g))
            bones.append(ball(ex - nx * 1.0, ey - ny * 1.0, 1.35, g))
    for o in bones: o.location.y += P(1.4)                          # bones behind the orb
    parts += bones
    parts.append(ball(16, 16.8, 5.4, g, scale=(1, 0.95, 1)))        # skull orb
    parts.append(ball(16, 21.5, 2.6, g, scale=(1, 0.9, 0.8), d=-0.6))
    parts += [shaft(22, 54, 1.2, g), collar(25.5, 1.8, 1.3, g), collar(44, 1.9, 1.3, g)]
    parts += comb_bit(45.5, 4, 7.5, 2.4, 1.5, g, side=1, depth=2.0)
    parts.append(ball(16, 54.0, 1.4, g))
    return parts, 0


KEYS = {'castle': key_castle, 'mount': key_mount, 'desert': key_desert, 'forest': key_forest, 'town': key_town,
        'ice': key_ice, 'dream': key_dream, 'sky': key_sky}


def build(name):
    mp.reset()
    parts, face = KEYS[name]()
    o = join(parts, 'bosskey_' + name)
    if face:
        o.rotation_euler = (0, 0, math.pi)
        bpy.ops.object.select_all(action='DESELECT'); o.select_set(True); bpy.context.view_layer.objects.active = o
        bpy.ops.object.transform_apply(rotation=True)
    if len(o.data.polygons) > 9000:                                 # triangle budget of a pickup model
        add_mod(o, 'DECIMATE', ratio=9000 / len(o.data.polygons))
        mp.apply_all(o)
    mp.shade_smooth(o, 40)
    return o


def turntable(obj, d, n):
    """n orthographic pictures of the key turning, the arcade card's frame (2x its pixels), transparent background."""
    sc = bpy.context.scene
    engines = [e.identifier for e in bpy.types.RenderSettings.bl_rna.properties['engine'].enum_items]
    sc.render.engine = 'BLENDER_EEVEE' if 'BLENDER_EEVEE' in engines else 'BLENDER_EEVEE_NEXT'
    sc.eevee.taa_render_samples = 16
    sc.render.film_transparent = True
    sc.render.resolution_x, sc.render.resolution_y = 64, 128
    sc.view_settings.view_transform = 'Standard'
    world = bpy.data.worlds.new('w'); sc.world = world; world.use_nodes = True
    world.node_tree.nodes['Background'].inputs['Color'].default_value = (0.55, 0.50, 0.42, 1)
    world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.9
    bpy.ops.object.light_add(type='SUN', location=(0, 0, 0)); L = bpy.context.active_object
    L.data.energy = 4.0; L.rotation_euler = (math.radians(55), 0, math.radians(-35))
    bpy.ops.object.light_add(type='SUN', location=(0, 0, 0)); L2 = bpy.context.active_object
    L2.data.energy = 1.2; L2.rotation_euler = (math.radians(70), 0, math.radians(150))
    e = math.radians(ELEV)                                         # the arcade pictures were rendered from slightly above
    bpy.ops.object.camera_add(location=(0, -10 * math.cos(e), 10 * math.sin(e))); cam = bpy.context.active_object
    cam.data.type = 'ORTHO'; cam.data.ortho_scale = 64 * S; cam.data.sensor_fit = 'VERTICAL'
    cam.rotation_euler = (math.pi / 2 - e, 0, 0); sc.camera = cam
    for i in range(n):
        obj.rotation_euler = (0, 0, -2 * math.pi * i / n)          # the near side moves to the picture's left
        sc.render.filepath = os.path.join(d, f'turn_{i:02d}.png')
        bpy.ops.render.render(write_still=True)
    obj.rotation_euler = (0, 0, 0)


def main():
    os.makedirs(OUT, exist_ok=True)
    for name in KEYS:
        if WANT and name not in WANT: continue
        obj = build(name)
        d = os.path.join(OUT, 'bosskey_' + name); os.makedirs(d, exist_ok=True)
        lo = min((obj.matrix_world @ v.co).z for v in obj.data.vertices); hi = max((obj.matrix_world @ v.co).z for v in obj.data.vertices)
        print(f'KEY {name}: {len(obj.data.polygons)} faces, height {(hi - lo) / S:.1f} px (rows {32 - hi / S:.1f}..{32 - lo / S:.1f})', flush=True)
        if TURN: turntable(obj, d, TURN)
        if '--bake' in ARGS:
            bpy.context.scene.render.engine = 'CYCLES'
            consistent_normals(obj)
            mp.unwrap(obj)
            mp.bake_all(obj, d)
            nv, nt = mp.export_mesh(obj, os.path.join(d, 'mesh.bin'))
            print(f'PROP bosskey_{name}: {nv} vertices, {nt} triangles', flush=True)
            if '--views' in ARGS: mp.views(obj, d)


if __name__ == '__main__': main()
