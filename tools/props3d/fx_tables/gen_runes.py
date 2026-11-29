"""Glyph masks of the runestone models: rasterise the carved (dark) strokes of each face into a 32 x 40 bit grid in model space.
python gen_runes.py [debug]  -> HLSL table kRuneMask[13 * 80] (front face then back face, 40 rows of 32 bits each)"""
import sys, colorsys
import numpy as np
import meshinfo as mi
from PIL import Image
NAMES = ['RUNEA1', 'RUNEA2', 'RUNEA3', 'RUNEB1', 'RUNEB2', 'RUNEB3', 'RUNEC1', 'RUNEC2', 'RUNEC3', 'RUNED1', 'RUNED2', 'RUNED3', 'RUNEE1']
W, H = 32, 40
S = 3
recs = mi.load()
def mask(r, side):
    pos, h = mi.norm(r); v = r['v']; tex = r['tex']; th, tw = tex.shape[:2]
    idx = r['idx']
    xmin, xmax = pos[:, 0].min(), pos[:, 0].max()
    HW, HH = W * S, H * S
    lum = np.ones((HH, HW)); cover = np.zeros((HH, HW), np.uint8)
    for t in idx:
        n = v[t, 3:6].mean(0)
        if side * n[2] < 0.8: continue
        P = pos[t][:, :2]; UV = v[t][:, 6:8]
        x0, y0 = P.min(0); x1, y1 = P.max(0)
        for gy in range(max(0, int((y0 - 0.0) / 1.0 * HH) - 1), min(HH, int(y1 / 1.0 * HH) + 2)):
            for gx in range(max(0, int((x0 - xmin) / (xmax - xmin) * HW) - 1), min(HW, int((x1 - xmin) / (xmax - xmin) * HW) + 2)):
                p = np.array([xmin + (gx + 0.5) / HW * (xmax - xmin), (gy + 0.5) / HH])
                a, b, c = P
                d = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1])
                if abs(d) < 1e-12: continue
                l1 = ((b[1] - c[1]) * (p[0] - c[0]) + (c[0] - b[0]) * (p[1] - c[1])) / d
                l2 = ((c[1] - a[1]) * (p[0] - c[0]) + (a[0] - c[0]) * (p[1] - c[1])) / d
                l3 = 1 - l1 - l2
                if min(l1, l2, l3) < -1e-4: continue
                uv = l1 * UV[0] + l2 * UV[1] + l3 * UV[2]
                col = tex[int(np.clip((uv[1] % 1.0) * th, 0, th - 1)), int(np.clip((uv[0] % 1.0) * tw, 0, tw - 1)), :3] / 255.0
                hh, ss, vv = colorsys.rgb_to_hsv(*col)
                cover[gy, gx] = 1
                lum[gy, gx] = vv if ss < 0.5 else 1.0
    med = np.median(lum[cover > 0]) if cover.any() else 0.4
    dark = ((cover > 0) & (lum < 0.6 * med)).astype(float).reshape(H, S, W, S).mean((1, 3))
    grid = (dark > 0.22).astype(np.uint8)
    cv = (cover > 0).astype(float).reshape(H, S, W, S).mean((1, 3)) > 0.5
    return grid, cv.astype(np.uint8), (xmin, xmax)
def pack(grid):
    return [sum(int(grid[y, x]) << x for x in range(W)) for y in range(H)]
if __name__ == '__main__':
    out = []; dbg = []
    for n in NAMES:
        r = [r for r in recs if n in r['names']][0]
        f, fc, xr = mask(r, 1); b, bc, _ = mask(r, -1)
        if not f.any() or not b.any():      # albedo carries no carved glyph (RUNED3): a soft oval stands in
            yy, xx = np.mgrid[0:H, 0:W]
            oval = ((((xx + 0.5) / W - 0.5) / 0.28) ** 2 + (((yy + 0.5) / H - 0.5) / 0.32) ** 2 < 1).astype(np.uint8)
            f = oval if not f.any() else f; b = oval if not b.any() else b
        out += pack(f) + pack(b)
        dbg.append((n, int(f.sum()), int(b.sum()), int(fc.sum()), int(bc.sum()), int((f[:, ::-1] == b).sum()), xr))
        if len(sys.argv) > 1 and n in ('RUNED1', 'RUNEA1'):
            im = np.concatenate([f * 255, np.full((H, 2), 128, np.uint8), b * 255], 1)
            Image.fromarray(im).resize((im.shape[1] * 8, H * 8), Image.NEAREST).transpose(Image.FLIP_TOP_BOTTOM).save('tmp/mask_%s.png' % n)
    for d in dbg: print('//', d, file=sys.stderr)
    print('static const uint kRuneMask[%d] = {' % len(out))
    print(',\n'.join('    ' + ', '.join('0x%08Xu' % v for v in out[i:i + 8]) for i in range(0, len(out), 8)))
    print('};')
