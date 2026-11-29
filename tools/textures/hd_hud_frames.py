"""Vector design of the bottom-HUD metalwork on ONE master sheet (docs/HD_HUD_TEXTURES.md).

The game assembles the bottom HUD from separate textures (measured with a blit trace, HUD pixels, y up from the bottom):
  player panels  128 x 64 at x = 0, 112, 288, 400, rows y 0..63 (112 columns are used; the next piece covers the rest)
  centre panel    64 x 64 at x = 224
  crest strips   128 x 16 over each player panel, y 62..77 (they overlap the panel's top two rows)
  skull crest     64 x 16 over the centre panel, y 64..79
  health bars    128 x 32 at y 46..77, drawn last over the strip and the panel's top corners
So that every join is continuous, all the metal is drawn here as tapered Bezier strokes in master coordinates
(X = HUD x 0..512, R = rows down from y = 79, so 0..80), rasterised once, shaded once (hd_hud_metal.shade), and each
texture takes the crop under its own rectangle. Neighbouring pieces therefore share the same pillar, rail and shadow.
"""
import numpy as np
from PIL import Image, ImageDraw

S, SS = 8, 4
W, H = 512, 80
PANEL_X = (0, 112, 288, 400)
CENTRE_X = 224


def bez(p, n=200):
    p = np.float32(p); t = np.linspace(0, 1, n)[:, None]
    if len(p) == 2:
        return p[0] * (1 - t) + p[1] * t
    if len(p) == 3:
        return p[0] * (1 - t) ** 2 + 2 * p[1] * t * (1 - t) + p[2] * t ** 2
    return p[0] * (1 - t) ** 3 + 3 * p[1] * t * (1 - t) ** 2 + 3 * p[2] * t ** 2 * (1 - t) + p[3] * t ** 3


def stroke(draw, pts, w0, w1, power=1.0):
    k = S * SS
    c = bez(pts)
    for i, (x, y) in enumerate(c):
        t = (i / (len(c) - 1)) ** power
        r = max(0.02, (w0 + (w1 - w0) * t) / 2) * k
        draw.ellipse([x * k - r, y * k - r, x * k + r, y * k + r], fill=255)


# One player slot, local x 0..112 (pillars on x = 0 and x = 112, shared with the neighbours), R as on the master.
# The left half is listed; everything is mirrored about x = 56.
SLOT = [
    ([(0, 12), (0, 81)], 3.2, 3.2),                                             # pillar on the slot boundary
    ([(0, 15.5), (0.4, 9.5), (3.4, 6.2), (5.6, 3.0)], 2.6, 0.15, 1.2),          # finial horn curling up and in
    ([(0, 12), (56, 12)], 2.0, 2.0),                                            # crest rail over the health bar
    ([(1.2, 27), (1.6, 19), (5, 14.2), (12, 12.4)], 1.6, 1.6),                  # corner fillet round the bar's shoulder
    ([(16, 12), (16, 9.5)], 1.4, 0.1), ([(24, 12), (24, 9.9)], 1.3, 0.1),       # thorns on the rail
    ([(32, 12), (32, 9.5)], 1.4, 0.1), ([(40, 12), (40, 9.9)], 1.3, 0.1),
    ([(48, 12), (48, 9.5)], 1.4, 0.1), ([(56, 12.4), (56, 7.6)], 2.4, 0.1),
    ([(13, 19.3), (56, 19.3)], 1.6, 1.6),                                       # lip under the health bar
    ([(19, 19.3), (12.6, 20.2), (10.5, 26), (9.9, 35.6)], 2.4, 0.15, 1.3),      # corner hook inside the bar's arc
    ([(10.0, 31.6), (8.2, 35.2), (4.2, 35.8), (0.8, 35.2)], 1.4, 1.5),          # strut closing the bar's channel
    ([(38.6, 19.3), (38.8, 24), (38.0, 28), (33.4, 32.2)], 2.8, 0.15, 1.4),     # hanging fang
    ([(0, 77.4), (56, 77.4)], 3.0, 3.0),                                        # base rail
    ([(1.0, 57), (1.6, 66), (6, 72.6), (14, 76.6)], 2.2, 2.2),                  # sweep from the pillar into the base
    ([(27, 76.6), (22, 74.6), (18, 71), (16.4, 65.4)], 2.6, 0.15, 1.3),         # blade rising from the base
    ([(8.4, 72.4), (12.5, 70.5), (17.1, 69.3)], 1.2, 1.1),                      # web strut
    ([(30, 77.2), (36, 77.2), (39, 75.8), (40.2, 72.2)], 2.8, 0.15, 1.3),       # base tip hooking up
]
# The centre slot, local x 0..64, mirrored about x = 32.
CENTRE = [
    ([(0, 12), (0, 81)], 3.2, 3.2),
    ([(0, 15.5), (0.4, 9.5), (3.4, 6.2), (5.6, 3.0)], 2.6, 0.15, 1.2),
    # the skull sits on a grille plate (its own upscaled art inside CENTRE_PLATE): chamfered edge from the shoulder
    # arc's end, top edge stopping at the skull's jaw, the fang hanging from that edge
    ([(0, 15.2), (32, 15.2)], 1.6, 1.6),                                        # plate's bottom rail (inside the crest)
    ([(3.0, 15.2), (10.5, 12.6)], 1.6, 1.4), ([(10.5, 12.6), (14, 9.6)], 1.4, 1.3), ([(14, 9.6), (21.5, 9.6)], 1.3, 1.1),
    ([(17, 9.6), (17, 12.6)], 2.0, 2.2),
    ([(1.2, 30), (1.8, 21), (5, 15), (10.5, 12.6)], 1.8, 1.6),                  # shoulder arc
    ([(2.2, 36), (3.2, 27), (6.4, 21), (11.5, 17.4)], 1.5, 0.15, 1.2),          # inner blade following the arc
    ([(17, 12.4), (17.1, 18.4), (16.4, 21.6)], 2.2, 0.15, 1.3),                 # small fang
    ([(1.0, 57), (2.2, 65.5), (7, 72.2), (13.5, 76.8)], 2.4, 2.4),
    ([(0, 77.4), (23, 77.4)], 3.0, 3.0),
    ([(21, 77.4), (25.5, 77.4), (27.8, 76.4), (28.6, 73.4)], 2.8, 0.15, 1.3),   # tip beside the centre notch
]


CENTRE_PLATE = [(3.6, 16.6), (10.5, 12.6), (14, 9.6), (50, 9.6), (53.5, 12.6), (60.4, 16.6)]   # local x 0..64, R

# Character-select variant: the select screen draws an ornate band (2d6b8a5406834e28) over each tab's top edge and no
# health bar, so the tab gets a full-width top rail under the band (R 17.2) instead of showing background there.
SELECT_TOP = [([(0, 17.2), (56, 17.2)], 2.6, 2.6)]
# The health bar's lip (R 19.3) would sit right under that rail as a second line; the hooks and fang hang from the rail.
SELECT_SLOT = [st for st in SLOT if st[0][0] != (13, 19.3)]

# Empty-slot band (2d6b8a5406834e28, 128 x 16 at y 64..79 like the skull crest, drawn over the select-tab background of every player who has
# not joined, in game and on the select screens). The upscaled grille was a dark slab with stepped ends that covered
# the neighbouring pillar's finial and did not meet the redrawn metal. Now the grille (upscaled art) sits on a plate the
# master frames (the select tabs use the same sheet): the corner fillet sweeps from the pillar into a chamfer and a top edge, SELECT_TOP closes it below.
# No crest rail, thorns or centre fang over an empty slot. Local x 0..112, R as on the master, mirrored about x = 56.
_FILLET = [(1.2, 27), (1.6, 19), (5, 14.2), (12, 12.4)]
BAND_EDGE = [(12, 12.4), (18, 5.6), (56, 5.6)]
BAND_SLOT = [st for st in SELECT_SLOT if st[0][0][1] != 12 and st[0][0] != (56, 12.4)] + [
    ([(0, 12), (0, 81)], 3.2, 3.2),                                             # pillar (dropped with the crest rail)
    ([BAND_EDGE[0], BAND_EDGE[1]], 1.6, 1.3), ([BAND_EDGE[1], BAND_EDGE[2]], 1.3, 1.3),   # plate chamfer, top edge
    ([(56, 5.8), (56, 2.4)], 1.8, 0.1),                                         # centre point on the plate
]


def band_interior(n=64):
    """The plate's outline in local (x, R): fillet up from R 17.2, chamfer, top edge, and mirrored back down."""
    c = bez(_FILLET, 400); c = c[c[:, 1] <= 17.2]
    left = [tuple(c[-1 - i]) for i in range(len(c))][::-1]          # from R 17.2 up to the fillet's end
    left = sorted(left, key=lambda q: -q[1]) + [BAND_EDGE[1], BAND_EDGE[2]]
    return left + [(112 - x, r) for x, r in reversed(left)]


def master_mask(extra=(), slot=None):
    """The whole bottom HUD's metal as a 0..1 mask, (H * S, W * S). `slot` replaces SLOT in every player slot."""
    k = S * SS
    pad = 8                                                   # texels of margin so strokes on the edges are not clipped
    im = Image.new('L', ((W + 2 * pad) * k, (H + 2 * pad) * k), 0); d = ImageDraw.Draw(im)
    def place(strokes, x0, width):
        for pts, w0, w1, *rest in strokes:
            for pp in (pts, [(width - x, r) for x, r in pts]):
                stroke(d, [(x0 + x + pad, r + pad) for x, r in pp], w0, w1, rest[0] if rest else 1.0)
    for x0 in PANEL_X:
        place(list(SLOT if slot is None else slot) + list(extra), x0, 112)
    place(CENTRE, CENTRE_X, 64)
    m = np.asarray(im.resize(((W + 2 * pad) * S, (H + 2 * pad) * S), Image.LANCZOS), np.float32) / 255.0
    return m, pad * S


# texture key -> (kind, master X of its left edge, master R of its top row, used columns)
PIECES = {
    '25f21b25f70810c9': ('panel', 112, 16, 112), '67c7fbca011e4310': ('panel', 112, 16, 112),
    '8131802f3627339b': ('panel', 112, 16, 112), 'b2d924f9ebc36fbb': ('panel', 112, 16, 112),
    '5fd01590a5effa36': ('panel', CENTRE_X, 16, 64),
    # character-select tab backgrounds (yellow, blue, red, green): same slot metal as the in-game panels
    'bfcff1ccf4a07447': ('selpanel', 112, 16, 112), '66edf2033042f4a1': ('selpanel', 112, 16, 112),
    '41601bacc2738092': ('selpanel', 112, 16, 112), '2039448215a5405d': ('selpanel', 112, 16, 112),
    '2ed05ef72506d427': ('strip', 112, 2, 112),
    '2d6b8a5406834e28': ('band', 112, 0, 112),
    'a7f2f3a0693961ac': ('skull', CENTRE_X, 0, 64),
}
