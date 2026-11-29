"""Matched in-engine before/after renders for the HD world-texture pack, one per level that has a retained snapshot.

For each level model set a snapshot loads (hd_snapshot_levels.py), pick the busiest snapshot that contains it, render it
twice with the offline scene renderer (pack off / on, identical settings, headless), and write
<out>/<level>.jpg: full frames side by side plus the most-changed 480x270 crop at 2x.
Also reports changed pixels and any world-class texture that missed the pack (a bug if non-empty).
"""
import argparse, json, os, re, subprocess, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont


def font(sz):
    for p in ('C:/Windows/Fonts/segoeuib.ttf', 'C:/Windows/Fonts/arial.ttf'):
        if Path(p).exists():
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()


def render(exe, snap, disk, out, pack, on, size):
    env = dict(os.environ, GDL_HD_TEXTURES='1' if on else '0', GDL_TEXTURE_DIR=str(pack), GDL_TEXTURE_TRACE='1')
    r = subprocess.run([str(exe), str(snap), '--disk', str(disk), '--out', str(out), '--size', size, '--aniso', '16', '--mips', '--split-2d'],
                       env=env, capture_output=True, text=True, timeout=300)
    return r.stdout + r.stderr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', type=Path, required=True)
    ap.add_argument('--disk', type=Path, required=True)
    ap.add_argument('--pack', type=Path, required=True)
    ap.add_argument('--catalog', type=Path, required=True)
    ap.add_argument('--levels', type=Path, required=True)   # hd_snapshot_levels.py output
    ap.add_argument('--scan', type=Path, required=True)     # [[snapshot, [objects, triangles, textures]]]
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--size', default='1920x1080')
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    cat = {r['key']: r for r in json.loads((a.catalog / 'catalog.json').read_text())}
    lv = json.loads(a.levels.read_text())
    scan = {Path(f).as_posix(): v for f, v in json.loads(a.scan.read_text()) if v}
    best = {}
    for snap, v in ((Path(k).as_posix(), v) for k, v in lv.items()):
        if 'levels' not in v or snap not in scan:
            continue
        objs = scan[snap][0]
        for lev in v['levels']:
            if lev not in best or objs > best[lev][0]:
                best[lev] = (objs, snap)
    F = font(22)
    rows = []
    for lev, (objs, snap) in sorted(best.items()):
        tag = lev.strip('/').replace('/', '_')
        base = a.out / 'work'; base.mkdir(exist_ok=True)
        log0 = render(a.exe, snap, a.disk, base / f'{tag}_0', a.pack, False, a.size)
        log1 = render(a.exe, snap, a.disk, base / f'{tag}_1', a.pack, True, a.size)
        p0, p1 = base / f'{tag}_0.png', base / f'{tag}_1.png'
        if not (p0.exists() and p1.exists()):
            rows.append(dict(level=lev, error='render failed')); continue
        i0, i1 = Image.open(p0).convert('RGB'), Image.open(p1).convert('RGB')
        d = np.abs(np.asarray(i0, np.int16) - np.asarray(i1, np.int16)).sum(2)
        changed = float((d > 0).mean())
        misses = re.findall(r'HD texture miss: (\w+) (\d+)x(\d+)', log1)
        world_miss = [m[0] for m in misses if cat.get(m[0], {}).get('class') == 'world']
        # most-changed 480x270 crop
        h, w = d.shape
        ch, cw = 270, 480
        integ = d.astype(np.float64).cumsum(0).cumsum(1)
        best_s, best_xy = -1, (0, 0)
        for y in range(0, h - ch, 30):
            for x in range(0, w - cw, 40):
                s = integ[y + ch - 1, x + cw - 1] - integ[y - 1, x + cw - 1] * (y > 0) - integ[y + ch - 1, x - 1] * (x > 0) + integ[y - 1, x - 1] * (x > 0 and y > 0)
                if s > best_s:
                    best_s, best_xy = s, (x, y)
        x, y = best_xy
        sheet = Image.new('RGB', (1928, 540 + 540 + 76), (24, 24, 28))
        dr = ImageDraw.Draw(sheet)
        dr.text((10, 8), f'{lev}   BEFORE (arcade textures)   |   AFTER (HD world textures)   {changed * 100:.0f}% of pixels changed', font=F, fill=(240, 240, 240))
        sheet.paste(i0.resize((960, 540), Image.LANCZOS), (4, 40)); sheet.paste(i1.resize((960, 540), Image.LANCZOS), (968, 40))
        dr.text((10, 586), 'zoom (2x) of the most-changed area', font=F, fill=(255, 220, 90))
        sheet.paste(i0.crop((x, y, x + cw, y + ch)).resize((960, 540), Image.LANCZOS), (4, 616))
        sheet.paste(i1.crop((x, y, x + cw, y + ch)).resize((960, 540), Image.LANCZOS), (968, 616))
        sheet.save(a.out / f'{tag}.jpg', quality=88)
        rows.append(dict(level=lev, snapshot=Path(snap).name, objects=objs, changed_pct=round(changed * 100, 1), misses=len(misses), world_misses=world_miss))
        print(rows[-1], flush=True)
    (a.out / 'ingame.json').write_text(json.dumps(rows, indent=1))
    bad = [r for r in rows if r.get('world_misses') or r.get('error')]
    print('levels', len(rows), 'with world misses/errors', len(bad))


if __name__ == '__main__':
    main()
