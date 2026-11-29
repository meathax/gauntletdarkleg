import numpy as np
from PIL import Image
import os, pathlib
ROOT = pathlib.Path(__file__).resolve().parents[2]
D = os.environ.get('GDL_FLOW_DIR', str(ROOT / 'build/agent_fluids/flow')).replace(chr(92), '/').rstrip('/') + '/'   # flow_proof.py output
def g(n):
    return np.asarray(Image.open(D+n).convert('L')).astype(float)
def shift(a, b, mask):
    mb = mask > 0.5; a = (a - a[mb].mean()) * mask; b = (b - b[mb].mean()) * mask
    w = np.outer(np.hanning(a.shape[0]), np.hanning(a.shape[1]))
    A = np.fft.fft2(a * w); B = np.fft.fft2(b * w)
    R = A * np.conj(B); R /= np.abs(R) + 1e-9
    r = np.real(np.fft.ifft2(R)); iy, ix = np.unravel_index(np.argmax(r), r.shape)
    H, W = r.shape
    def sub(m1, c, p1):
        d = 2 * c - m1 - p1
        return 0.0 if abs(d) < 1e-9 else 0.5 * (p1 - m1) / d * -1
    dy = iy + sub(r[(iy - 1) % H, ix], r[iy, ix], r[(iy + 1) % H, ix]) * -1
    dx = ix + sub(r[iy, (ix - 1) % W], r[iy, ix], r[iy, (ix + 1) % W]) * -1
    if dy > H / 2: dy -= H
    if dx > W / 2: dx -= W
    return dx, dy, r[iy, ix]
import math
CROP = (slice(30, 140), slice(760, 1260))      # inside the swamp water, 1280 x 720
def meas(nm, mode, t0, t1):
    from PIL import ImageFilter
    rad = 7 if mode == 2 else 2
    a = np.asarray(Image.open(D + f'{nm}_m{mode}_{t0}.png').convert('RGB').filter(ImageFilter.GaussianBlur(rad))).astype(float)[CROP]
    b = np.asarray(Image.open(D + f'{nm}_m{mode}_{t1}.png').convert('RGB').filter(ImageFilter.GaussianBlur(rad))).astype(float)[CROP]
    sh = [shift(a[:, :, c], b[:, :, c], np.ones(a.shape[:2])) for c in range(3)]
    return np.mean([x[0] for x in sh]), np.mean([x[1] for x in sh]), np.mean([x[2] for x in sh])
ang = lambda v: math.degrees(math.atan2(v[1], v[0]))
for nm in ('u', 'v', 'neg_u', 'neg_v'):
    t = meas(nm, 1, 't0250', 't0500'); w = meas(nm, 2, 't0250', 't0500')
    print('%-6s texture content moves (%.2f, %.2f) px [angle %4.0f, peak %.2f] | waves move (%.2f, %.2f) px [angle %4.0f, peak %.2f] | angle difference %4.0f' % (nm, t[0], t[1], ang(t), t[2], w[0], w[1], ang(w), w[2], (ang(w) - ang(t) + 180) % 360 - 180))
print('--- same step (t 0.25 -> 0.50), wider blur on the waves')
def meas2(nm, mode, t0, t1, rad):
    from PIL import ImageFilter
    a = np.asarray(Image.open(D + f'{nm}_m{mode}_{t0}.png').convert('RGB').filter(ImageFilter.GaussianBlur(rad))).astype(float)[CROP]
    b = np.asarray(Image.open(D + f'{nm}_m{mode}_{t1}.png').convert('RGB').filter(ImageFilter.GaussianBlur(rad))).astype(float)[CROP]
    sh = [shift(a[:, :, c], b[:, :, c], np.ones(a.shape[:2])) for c in range(3)]
    return np.mean([x[0] for x in sh]), np.mean([x[1] for x in sh]), np.mean([x[2] for x in sh])
for nm in ('u', 'v', 'neg_u', 'neg_v'):
    t = meas2(nm, 1, 't0250', 't0500', 2); w = meas2(nm, 2, 't0250', 't0500', 12)
    print('%-6s texture (%.1f, %.1f) angle %4.0f | waves (%.1f, %.1f) angle %4.0f | difference %4.0f' % (nm, t[0], t[1], ang(t), w[0], w[1], ang(w), (ang(w) - ang(t) + 180) % 360 - 180))
