"""Whole-disk world-texture catalogue for the HD pass (no snapshot needed).

Reads every objects.rom/textures.rom pair from the player's gauntdl.img, decodes each texture
record, and identifies it with the same FNV-1a identity the old runtime cache used
(decoded RGBA + dimensions), so a pack stays keyed by content, not by file position.

Classes:
  world    levels/* and items/level* textures: opaque or cutout only, not scrolling/translucent,
           and never shared with a player/monster/weapon/powerup/UI/effect record
  object   non-scrolling textures used only by /levels, /items, /generators, /weapons or /powerups that are not
           'world' (spawners and their damage stages, alpha-edged props such as crates/doors/banners, shots,
           pickup icons, level glows); alpha_kind picks the recipe: solid (<5% soft-alpha texels), soft, fx (>=40%)
  excluded everything else (players, monsters, UI, fonts, maps, scrolling surfaces)

--reclassify rewrites the classes of an existing <out>/catalog.json from its originals (no disk read).

Output: <out>/catalog.json, <out>/originals/<key>.png (RGBA, original size; local research data).
"""
import argparse, json, struct, sys
from pathlib import Path
from collections import defaultdict
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/scene_export')]
import gdl_disk
from export_scene import decode_texels


def identity(rgba, w, h):
    v = 14695981039346656037
    for c in struct.pack('<II', w, h) + rgba:
        v = ((v ^ c) * 1099511628211) & 0xffffffffffffffff
    return f'{v:016x}'


def fast_identity(rgba, w, h):
    # same value as identity(), vectorised enough via python loop on bytes is slow; use numpy-free C-speed trick
    return identity(rgba, w, h)


def group_of(path):
    p = path.lower()
    if p.startswith('/levels/'):
        return 'levels'
    if p.startswith('/items/level'):
        return 'items'
    return 'other'


OBJECT_DIRS = ('/levels/', '/items/', '/generators', '/weapons', '/powerups')
# Between-round 3D scenes (level-up room, level 99 retire, Select a Journey). Redrawn by tools/textures/hd_scene_*.py
# into build/hdscene/<set>/final/world; hd_world_batch.py never processes this class, hd_world_package.py packs it.
SCENE_DIRS = ('/lvladv', '/retire', '/worldsel')


def alpha_kind(rgba):
    a = rgba[..., 3]
    semi = float(((a > 16) & (a < 240)).mean())
    return 'solid' if semi < 0.05 else 'soft' if semi < 0.4 else 'fx'


def classify(r, rgba):
    world = set(r['groups']) <= {'levels', 'items'} and not r['translucent'] and not r['scroll']
    if world:
        return 'world', None
    low = [d.lower() for d in r['dirs']]
    if not r['scroll'] and any(d.startswith(SCENE_DIRS) for d in low) and all(d.startswith(SCENE_DIRS + OBJECT_DIRS) for d in low):
        return 'scene', None
    obj = not r['scroll'] and all(any(d.startswith(p) for p in OBJECT_DIRS) for d in low)
    return ('object', alpha_kind(rgba)) if obj else ('excluded', None)


def reclassify(out):
    rows = json.loads((out / 'catalog.json').read_text(encoding='utf-8'))
    for r in rows:
        rgba = np.asarray(Image.open(out / 'originals' / f"{r['key']}.png").convert('RGBA'))
        r['class'], k = classify(r, rgba)
        r.pop('alpha_kind', None)
        if k:
            r['alpha_kind'] = k
    (out / 'catalog.json').write_text(json.dumps(rows, indent=1), encoding='utf-8')
    import collections
    print(collections.Counter(r['class'] for r in rows), collections.Counter(r.get('alpha_kind') for r in rows if r['class'] == 'object'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--disk', type=Path)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--reclassify', action='store_true')
    a = ap.parse_args()
    if a.reclassify:
        return reclassify(a.out)
    if not a.disk:
        ap.error('--disk is required')
    (a.out / 'originals').mkdir(parents=True, exist_ok=True)
    disk = gdl_disk.FsysDisk(a.disk)
    entries = {e.path.lower(): e.path for e in disk.entries() if not e.is_directory}
    uniq = {}
    for low, path in sorted(entries.items()):
        if not low.endswith('/objects.rom') or low.startswith('/movies/'):
            continue
        b = disk.read_file(path)
        if len(b) < 104:
            continue
        ver = struct.unpack_from('<I', b, 64)[0]
        if ver not in (0, 0xf00b0001):
            continue
        no, nt = struct.unpack_from('<II', b, 96)
        start = 104 + no * 140
        if nt > 16384 or start + nt * 80 > len(b):
            continue
        tp = entries.get(low[:-11] + 'textures.rom')
        if not tp:
            continue
        raw = disk.read_file(tp)
        grp = group_of(path)
        for i in range(nt):
            rec = b[start + i * 80:start + (i + 1) * 80]
            _, _, fmt, flags, ww, hh, off = struct.unpack_from('<4B2HI', rec)
            if not (0 < ww <= 256 and 0 < hh <= 256) or fmt in (5, 6, 7, 14) or fmt >= 15:
                continue
            end = off + ww * hh * (2 if fmt >= 8 else 1)
            if end > len(raw):
                continue
            rgba = decode_texels(raw[off:end], fmt, struct.unpack_from('<12I', rec, 32))
            key = identity(rgba, ww, hh)
            arr = np.frombuffer(rgba, np.uint8).reshape(hh, ww, 4)
            translucent = bool(((arr[..., 3] != 0) & (arr[..., 3] != 255)).any())
            r = uniq.get(key)
            if r is None:
                r = uniq[key] = dict(key=key, width=ww, height=hh, fmt=fmt, groups=set(), translucent=translucent,
                                     scroll=False, uses=[])
                Image.frombytes('RGBA', (ww, hh), rgba).save(a.out / 'originals' / f'{key}.png')
            r['groups'].add(grp)
            r['scroll'] |= bool(flags & 0x20)
            r['uses'].append(f'{tp.rsplit("/", 1)[0]}#{i}')
    rows = []
    for r in uniq.values():
        r['groups'] = sorted(r['groups'])
        r['dirs'] = sorted({u.split('#')[0] for u in r['uses']})
        rgba = np.asarray(Image.open(a.out / 'originals' / f"{r['key']}.png").convert('RGBA'))
        r['class'], k = classify(r, rgba)
        if k:
            r['alpha_kind'] = k
        r['n_uses'] = len(r['uses'])
        r['uses'] = r['uses'][:6]
        rows.append(r)
    (a.out / 'catalog.json').write_text(json.dumps(rows, indent=1), encoding='utf-8')
    w = [r for r in rows if r['class'] == 'world']
    print('unique', len(rows), 'world', len(w))
    import collections
    print(collections.Counter((r['width'], r['height']) for r in w).most_common(12))
    print('dirs with world textures:', len({d for r in w for d in r['dirs']}))


if __name__ == '__main__':
    main()
