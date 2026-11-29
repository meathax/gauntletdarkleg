"""Tables embedded in runtime/scene_render/scene_pickup_fx.h (kGemPos / kGemCol / kGemEl, kRuneMask): run from this folder, paste the output.
   Measured on the packed meshes of assets/props3d/props3d.gdlprop; regenerate when the gem or rune models change."""
"""Gem facets of the packed models -> HLSL tables (position, size, colour, facet normal).
python gen_gems.py   (prints the HLSL arrays and a summary)"""
import sys, colorsys, math
import numpy as np
sys.path.insert(0, '.')
import meshinfo as mi

def comps(r):
    pos, h = mi.norm(r); cols = mi.tri_colors(r); idx = r['idx']
    parent = list(range(len(pos)))
    def f(a):
        while parent[a] != a: parent[a] = parent[parent[a]]; a = parent[a]
        return a
    for t in idx:
        a, b, c = f(t[0]), f(t[1]), f(t[2]); parent[b] = a; parent[c] = a
    tri_of = {}
    for ti, t in enumerate(idx): tri_of.setdefault(f(t[0]), []).append(ti)
    comp = {}
    for i in range(len(pos)): comp.setdefault(f(i), []).append(i)
    return pos, cols, idx, comp, tri_of

def pick(r, want, minext=0.0):
    pos, cols, idx, comp, tri_of = comps(r)
    out = []
    for k, ids in comp.items():
        if len(ids) > 14 or k not in tri_of: continue
        p = pos[ids]; ext = (p.max(0) - p.min(0)).max()
        if ext < 0.02 or ext > 0.16: continue
        c = cols[ids].mean(0); hh, ss, vv = colorsys.rgb_to_hsv(*c)
        if ss < 0.45 or vv < 0.18: continue
        if 0.03 < hh < 0.20: continue            # gold, wood, brass, olive
        # the facet looking most upward (the one that catches the light from the camera above)
        best = None
        for ti in tri_of[k]:
            a, b, cc = pos[idx[ti][0]], pos[idx[ti][1]], pos[idx[ti][2]]
            n = np.cross(b - a, cc - a); L = np.linalg.norm(n)
            if L < 1e-9: continue
            n /= L
            if np.dot(n, p.mean(0) - np.array([0, 0.3, 0])) < 0: n = -n     # outward from the heap
            sc = n[1]
            if best is None or sc > best[0]: best = (sc, n)
        n = best[1]
        out.append(dict(c=p.mean(0), ext=ext, col=c, n=n, hue=hh))
    return out

def spread(gems, count):
    # farthest-point choice among gems, preferring the upper half and the outside (visible from the camera above)
    gems = sorted(gems, key=lambda g: -(g['ext'] * 4 + g['c'][1] * 0.5))[:max(count * 8, 1)]
    chosen = [0]
    while len(chosen) < min(count, len(gems)):
        rest = [i for i in range(len(gems)) if i not in chosen]
        best = max(rest, key=lambda i: min(np.linalg.norm(gems[i]['c'] - gems[j]['c']) for j in chosen))
        chosen.append(best)
    return [gems[i] for i in chosen]

if __name__ == '__main__':
    recs = mi.load()
    sel = {'TREAS_MISC1': lambda r: 'TREAS_MISC1' in r['names'], 'TREAS_MISC2': lambda r: 'TREAS_MISC2' in r['names'],
           'CHEST': lambda r: r['names'] == ['CHEST'] and r['flags'] == 793600}
    N = int(sys.argv[1]) if len(sys.argv) > 1 else 12
    lines = []
    for name, f in sel.items():
        r = [r for r in recs if f(r)][0]
        g = pick(r, N)
        allg = pick(r, 9999)
        print('//', name, 'gem candidates', len(allg), 'chosen', min(N, len(allg)), file=sys.stderr)
        ch = spread(allg, {'TREAS_MISC1': 10, 'TREAS_MISC2': 12, 'CHEST': 10}[name]) if allg else []
        for q in ch:
            n = q['n']
            az = math.atan2(n[2], n[0]); el = math.asin(max(-1, min(1, n[1])))
            lines.append((name, q['c'], q['ext'], q['col'], az, el))
    # arrays: pos+size, colour+az, el
    print('static const float4 kGemPos[%d] = {' % len(lines))
    print(',\n'.join('    float4(%.3f, %.3f, %.3f, %.3f)' % (*l[1], l[2]) for l in lines))
    print('};')
    print('static const float4 kGemCol[%d] = {' % len(lines))
    print(',\n'.join('    float4(%.2f, %.2f, %.2f, %.2f)' % (*l[3], l[4]) for l in lines))
    print('};')
    print('static const float kGemEl[%d] = {%s};' % (len(lines), ', '.join('%.2f' % l[5] for l in lines)))
    cnt = {}
    for l in lines: cnt[l[0]] = cnt.get(l[0], 0) + 1
    print('// counts', cnt)
