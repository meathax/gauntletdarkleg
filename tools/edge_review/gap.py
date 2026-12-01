"""Hard-edge metric against a no-blend reference: pixels that border the black void of the GDL_SCENE_EDGE=0 render, scored by the colour step
between the void side and the surface side in the blended render. usage: gap.py OFFDIR ONDIR [N] ; prints worst views (fraction of pixels with a step > 0.10)."""
import sys, glob, os
import numpy as np
from PIL import Image
off, on = sys.argv[1], sys.argv[2]
n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
rows = []
def load(p): return np.asarray(Image.open(p).convert('RGB')).astype(np.float32)[:224] / 255.0
for f in sorted(glob.glob(off + '/*.png')):
    g = os.path.join(on, os.path.basename(f))
    if not os.path.exists(g): continue
    a, b = load(f), load(g)
    lum = (a[..., 0] * 3 + a[..., 1] * 6 + a[..., 2]) / 10
    void = lum < 0.04
    solid = lum > 0.12
    acc = np.zeros(void.shape, np.float32); cnt = np.zeros(void.shape, np.float32)
    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        s = np.roll(solid, (dy, dx), (0, 1)); m = void & s
        step = np.abs(b - np.roll(b, (dy, dx), (0, 1))).max(-1)
        acc = np.where(m, np.maximum(acc, step), acc); cnt = np.where(m, 1, cnt)
    bpx = cnt.sum()
    hard = ((acc > 0.10) & (cnt > 0)).sum() / a.shape[0] / a.shape[1]
    rows.append((os.path.basename(f)[:-4], hard, bpx / a.shape[0] / a.shape[1], void.mean()))
rows.sort(key=lambda r: -r[1])
tot = sum(r[1] for r in rows) / max(len(rows), 1)
print('mean hard %.5f over %d views' % (tot, len(rows)))
for r in rows[:n]: print('%-18s hard %.4f boundary %.4f void %.3f' % r)
