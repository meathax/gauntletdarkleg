"""Measure packed prop meshes in loader space (height 1, base y 0, centred x/z).
python meshinfo.py NAME [profile|gems|bounds]   (NAME = pack record name, e.g. potion_red)"""
import struct, sys, pathlib, colorsys
import numpy as np
PACK = pathlib.Path(r'D:/Arcade/AI/aCORES/GDL DECOMP/assets/props3d/props3d.gdlprop')

def load():
    d = PACK.read_bytes(); n, = struct.unpack_from('<I', d, 12); p = 16; out = []
    for _ in range(n):
        nn, = struct.unpack_from('<I', d, p); p += 4
        names = [d[p + 16 * i:p + 16 * i + 16].rstrip(b'\0').decode() for i in range(nn)]; p += 16 * nn
        fit, spin, lift, flags, nv, ni = struct.unpack_from('<fffIII', d, p); p += 24
        v = np.frombuffer(d, '<f4', nv * 8, p).reshape(nv, 8); p += nv * 32
        idx = np.frombuffer(d, '<u4', ni, p).reshape(-1, 3); p += ni * 4
        w, h = struct.unpack_from('<II', d, p); p += 8
        tex = np.frombuffer(d, 'u1', w * h * 4, p).reshape(h, w, 4); p += w * h * 4
        out.append(dict(names=names, fit=fit, spin=spin, lift=lift, flags=flags, v=v, idx=idx, tex=tex))
    return out

def norm(r):
    v = r['v']; lo = v[:, :3].min(0); hi = v[:, :3].max(0); h = hi[1] - lo[1]
    c = 0.5 * (lo + hi)
    pos = np.stack([(v[:, 0] - c[0]) / h, (v[:, 1] - lo[1]) / h, (v[:, 2] - c[2]) / h], 1)
    return pos, h

def tri_colors(r):
    v = r['v']; tex = r['tex']; H, W = tex.shape[:2]
    u = np.clip((v[:, 6] % 1.0) * W, 0, W - 1).astype(int); w = np.clip((v[:, 7] % 1.0) * H, 0, H - 1).astype(int)
    return tex[w, u, :3] / 255.0

if __name__ == '__main__':
    recs = load(); name = sys.argv[1]; mode = sys.argv[2] if len(sys.argv) > 2 else 'bounds'
    sel = [r for r in recs if name in r['names'] or name == '*']
    for r in sel:
        pos, h = norm(r)
        print(r['names'], 'verts', len(pos), 'tris', len(r['idx']), 'fit', round(r['fit'], 2), 'lift', round(r['lift'], 2), 'flags', r['flags'], 'height(raw)', round(float(h), 3))
        print(' bounds x', pos[:, 0].min().round(3), pos[:, 0].max().round(3), 'y', pos[:, 1].min().round(3), pos[:, 1].max().round(3), 'z', pos[:, 2].min().round(3), pos[:, 2].max().round(3))
        if mode == 'profile':
            rad = np.hypot(pos[:, 0], pos[:, 2])
            for y0 in np.arange(0, 1.0, 0.05):
                m = (pos[:, 1] >= y0) & (pos[:, 1] < y0 + 0.05)
                if m.any(): print('  y %.2f-%.2f  rmax %.3f  n %d' % (y0, y0 + 0.05, rad[m].max(), m.sum()))
        if mode == 'gems':
            cols = tri_colors(r)
            idx = r['idx']
            # connected components over triangles
            parent = list(range(len(pos)))
            def f(a):
                while parent[a] != a: parent[a] = parent[parent[a]]; a = parent[a]
                return a
            for t in idx:
                a, b, c = f(t[0]), f(t[1]), f(t[2]); parent[b] = a; parent[c] = a
            comp = {}
            for i in range(len(pos)): comp.setdefault(f(i), []).append(i)
            rows = []
            for k, ids in comp.items():
                p = pos[ids]; c = cols[ids].mean(0)
                hh, ss, vv = colorsys.rgb_to_hsv(*c)
                ext = p.max(0) - p.min(0)
                rows.append((len(ids), p.mean(0), ext.max(), c, hh, ss, vv))
            rows.sort(key=lambda r: -r[6] * r[5])
            print(' components', len(rows))
            for n, ctr, ext, c, hh, ss, vv in rows[:int(sys.argv[3]) if len(sys.argv) > 3 else 40]:
                print('  n %4d ctr (%.3f %.3f %.3f) ext %.3f rgb (%.2f %.2f %.2f) h %.2f s %.2f v %.2f' % (n, *ctr, ext, *c, hh, ss, vv))
