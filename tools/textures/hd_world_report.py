"""Per-level before/after sheets and a size/method report for the world-texture HD pack.

Usage: hd_world_report.py --catalog build/hdtex_full --pack build/hdtex_full/pack --out build/hdtex_full/report
Writes <out>/<dir>.jpg (before | after pairs), <out>/summary.json and <out>/summary.md.
"""
import argparse, collections, json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont


def font(sz):
    for p in ('C:/Windows/Fonts/segoeuib.ttf', 'C:/Windows/Fonts/arial.ttf'):
        if Path(p).exists():
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()


def load_new(pack, key):
    for ext in ('jpg', 'png'):
        p = pack / f'{key}.{ext}'
        if p.exists():
            return Image.open(p).convert('RGBA')
    return None


def checker(size, c=10):
    a = np.indices(size[::-1]).sum(0) // c % 2
    return Image.fromarray(np.where(a, 70, 52).astype(np.uint8)).convert('RGB')


def flatten(im, size, resample):
    im = im.resize(size, resample)
    bg = checker(size)
    bg.paste(im, (0, 0), im)
    return bg


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--catalog', type=Path, required=True)
    ap.add_argument('--pack', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--per-sheet', type=int, default=6)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    rows = [r for r in json.loads((a.catalog / 'catalog.json').read_text()) if r['class'] == 'world']
    res = {}
    rl = a.pack / 'results.jsonl'
    if rl.exists():
        for l in rl.read_text().splitlines():
            try:
                j = json.loads(l); res[j['key']] = j
            except Exception:
                pass
    by_dir = collections.defaultdict(list)
    for r in rows:
        if r['key'] in res and res[r['key']].get('method') not in (None, 'error'):
            by_dir[r['dirs'][0]].append(r)
    F, Fs = font(20), font(14)
    T, Z = 210, 300
    for d, rs in sorted(by_dir.items()):
        # most visually substantial first: AI-refined, large
        rs.sort(key=lambda r: (res[r['key']]['method'] not in ('sdxl_strong', 'sdxl_light'), -r['width'] * r['height'], r['key']))
        rs = rs[:a.per_sheet]
        W = T * 2 + Z * 2 + 5 * 10
        H = 52 + len(rs) * (Z + 30)
        sheet = Image.new('RGB', (W, H), (24, 24, 28))
        dr = ImageDraw.Draw(sheet)
        n_all = sum(1 for r in rows if d in r['dirs'])
        dr.text((10, 12), f'{d}   BEFORE (arcade) | AFTER (HD)  full texture, then centre zoom   {len(rs)} of {n_all} world textures shown', font=F, fill=(240, 240, 240))
        for i, r in enumerate(rs):
            y = 48 + i * (Z + 30)
            o = Image.open(a.catalog / 'originals' / f"{r['key']}.png").convert('RGBA')
            n = load_new(a.pack, r['key'])
            ar = o.height / o.width
            sz = lambda m: (m, max(8, int(m * ar))) if ar <= 1 else (max(8, int(m / ar)), m)
            sheet.paste(flatten(o, sz(T), Image.NEAREST), (10, y))
            if n is not None:
                sheet.paste(flatten(n, sz(T), Image.LANCZOS), (20 + T, y))
            # centre crop (a quarter of the area), same region, scaled to the same size
            cw, ch = max(4, o.width // 2), max(4, o.height // 2)
            box_o = ((o.width - cw) // 2, (o.height - ch) // 2, (o.width - cw) // 2 + cw, (o.height - ch) // 2 + ch)
            zc = (Z, max(8, int(Z * ch / cw)))
            if zc[1] > Z:
                zc = (int(Z * cw / ch), Z)
            sheet.paste(flatten(o.crop(box_o), zc, Image.NEAREST), (30 + 2 * T, y))
            if n is not None:
                box_n = tuple(v * 4 for v in box_o)
                sheet.paste(flatten(n.crop(box_n), zc, Image.LANCZOS), (40 + 2 * T + Z, y))
            m = res[r['key']]['method']
            dr.text((10, y + Z + 4), f"{r['width']}x{r['height']} -> {r['width'] * 4}x{r['height'] * 4}  {m}  {res[r['key']].get('label') or ''}", font=Fs, fill=(255, 220, 90) if m.startswith('sdxl') else (190, 190, 190))
        sheet.save(a.out / (d.strip('/').replace('/', '_') + '.jpg'), quality=88)
    meth = collections.Counter(j.get('method') for j in res.values())
    tot = sum(j.get('bytes', 0) for j in res.values())
    px = sum(r['width'] * r['height'] * 16 for r in rows if r['key'] in res)
    per_dir = {d: dict(textures=len(rs)) for d, rs in by_dir.items()}
    summ = dict(done=len(res), world_total=len(rows), methods=dict(meth), pack_bytes=tot, pack_mb=round(tot / 1e6, 1),
                bytes_per_pixel=round(tot / max(px, 1), 3), levels=len(by_dir))
    (a.out / 'summary.json').write_text(json.dumps(summ, indent=1))
    print(json.dumps(summ))


if __name__ == '__main__':
    main()
