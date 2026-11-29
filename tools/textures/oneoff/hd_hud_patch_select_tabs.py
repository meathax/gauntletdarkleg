# One-off: move the four select-tab pieces (8x, already in the pack) onto the revised select master without the
# 4x model images: recover the background under the old metal, fill where it was covered, recomposite.
import sys; sys.path.insert(0, 'tools/textures')
import numpy as np; from PIL import Image
import hd_hud_frames as F, hd_hud_metal as M
src_dir, out_dir = sys.argv[1], sys.argv[2]
S = M.S
def crops(kind_slot):
    M._MASTER.clear(); keep = F.BAND_SLOT
    if kind_slot == 'old': F.BAND_SLOT = F.SLOT
    m, metal, shadow, margin = M.shade('select'); F.BAND_SLOT = keep
    return m, metal, shadow, margin
def cut(a, X, R, h, w, margin):
    return a[margin + R * S:margin + R * S + h, margin + X * S:margin + X * S + w].astype(np.float32)
old, new = crops('old'), crops('new')
for k in ['bfcff1ccf4a07447', '66edf2033042f4a1', '41601bacc2738092', '2039448215a5405d']:
    o = np.asarray(Image.open(f'{src_dir}/{k}.png').convert('RGBA')).astype(np.float32); h, w = o.shape[:2]
    _, X, R, used = F.PIECES[k]
    co, mo, so = (cut(old[i], X, R, h, w, old[3]) for i in range(3)); cn, mn, sn = (cut(new[i], X, R, h, w, new[3]) for i in range(3))
    for c in (co, so, cn, sn): c[:, used * S:] = 0
    a = o[..., 3:] / 255.0; pm = o[..., :3] * a
    bg = (pm - mo * co[..., None]) / np.maximum(1 - co, 1e-3)[..., None]
    abg = np.clip((o[..., 3] - co * 255.0) / np.maximum(1 - co, 1e-3), 0, 255)
    trust = (co < 0.5).astype(np.float32)
    fill = M.gauss(bg * trust[..., None], 6.0) / np.maximum(M.gauss(trust, 6.0), 1e-3)[..., None]
    bg = np.where(trust[..., None] > 0.5, bg, fill); abg = np.where(trust > 0.5, abg, 255.0)
    bg *= ((1 - 0.55 * sn) / np.maximum(1 - 0.55 * so, 1e-3))[..., None]
    pmn = bg * (1 - cn)[..., None] + mn * cn[..., None]; an = abg * (1 - cn) + cn * 255.0
    rgb = np.where(an[..., None] > 0.5, pmn * 255.0 / np.maximum(an, 0.5)[..., None], 0)
    n = np.dstack([np.clip(rgb, 0, 255), an]).round()
    diff = (np.abs(cn - co) > 1e-3) | (np.abs(sn - so) > 1e-3)
    diff = M.gauss(diff.astype(np.float32), 2.0) > 1e-3
    res = np.where(diff[..., None], n, o).astype(np.uint8); res[:, used * S:] = 0
    Image.fromarray(res, 'RGBA').save(f'{out_dir}/{k}.png', optimize=True); print(k, int(diff.sum()))
