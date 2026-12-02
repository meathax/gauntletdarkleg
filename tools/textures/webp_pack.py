"""Size-reduced copy of an HD texture pack (hd_textures/ or hd_hud/) with WebP images.

The source pack is only read. The output folder gets index.txt naming <key>.webp (or the kept original), the converted
images, the pack's other files (manifest.json entries re-pointed, ATTRIBUTION.md) and webp_report.json.
The game loads .webp pack images through libwebp (runtime/import/texture_cache.h).

Policy per image:
  PNG (cut-outs, HUD art): lossy WebP q92, else q97, else q100 (the first that passes; method 6, alpha_quality 100 =
      lossless alpha, exact = RGB under alpha 0 kept). A quality is accepted only when the alpha channel is bit-exact, the alpha-premultiplied PSNR over visible texels is >= 40 dB and
      the straight-RGB PSNR over the alpha fringe (partially transparent texels and transparent ones touching visible
      texels, which bilinear filtering blends in) is >= 36 dB. Otherwise lossless WebP (bit-exact). The original PNG is
      kept when neither is smaller.
  JPG (opaque world art; the batch keeps no lossless masters): WebP q90 from the JPG, used only when smaller and
      its PSNR against the JPG is >= 38 dB. WebP lossy is always 4:2:0 while the pack JPGs are 4:4:4, so textures with
      sharp colour detail lose ~30 dB at any quality (q98 gains < 1 dB); those keep their JPG.

  python tools/textures/webp_pack.py --src hd_textures --out build/size_reduction/hd_textures [--jobs 24] [--limit N]
"""
import argparse, hashlib, io, json, os, shutil, sys, time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

LOSSY_LADDER = (92, 97, 100)   # PNG lossy qualities tried in order (one quality gate for all)
LOSSY_Q, JPG_Q, MIN_PSNR, MIN_FRINGE_PSNR, MIN_JPG_PSNR = 92, 90, 40.0, 36.0, 38.0


def psnr(a, b):
    mse = float(np.mean((a.astype(np.float64) - b.astype(np.float64)) ** 2)) if a.size else 0.0
    return 99.0 if mse <= 1e-12 else 10 * np.log10(255.0 ** 2 / mse)


def encode(im, **kw):
    buf = io.BytesIO()
    im.save(buf, format='WEBP', **kw)
    return buf.getvalue()


def decode(data):
    with Image.open(io.BytesIO(data)) as im:
        im.load()
        return im.copy()


def rgba_metrics(src, dec):
    """src/dec: HxWx4 uint8. Returns (alpha_exact, premultiplied visible PSNR, fringe straight-RGB PSNR)."""
    a = src[..., 3]
    alpha_exact = bool(np.array_equal(a, dec[..., 3]))
    vis = a > 0
    w = a[..., None].astype(np.float64) / 255.0
    p = psnr((src[..., :3] * w)[vis], (dec[..., :3] * w)[vis]) if vis.any() else 99.0
    grown = vis.copy()
    grown[1:] |= vis[:-1]; grown[:-1] |= vis[1:]; grown[:, 1:] |= vis[:, :-1]; grown[:, :-1] |= vis[:, 1:]
    fringe = (grown & (a < 255))
    f = psnr(src[..., :3][fringe], dec[..., :3][fringe]) if fringe.any() else 99.0
    return alpha_exact, p, f


def convert(job):
    key, ext, src_path, out_dir, cache_dir = job
    src_bytes = Path(src_path).read_bytes()
    # Cache (packaging, --cache): the result of an image is keyed by its source bytes and the policy, so an unchanged
    # image is not encoded again and a changed one never reuses an old result.
    ckey = None
    if cache_dir:
        ckey = hashlib.sha256(src_bytes + f'|{ext}|{LOSSY_LADDER}|{MIN_PSNR}|{MIN_FRINGE_PSNR}|{JPG_Q}|{MIN_JPG_PSNR}'.encode()).hexdigest()
        meta = Path(cache_dir) / f'{ckey}.json'
        if meta.is_file():
            row = json.loads(meta.read_text(encoding='utf-8'))
            data = (Path(cache_dir) / f"{ckey}.{row['out']}").read_bytes()
            if hashlib.sha256(data).hexdigest()[:16] == row['sha256']:
                row['key'] = key
                (Path(out_dir) / f"{key}.{row['out']}").write_bytes(data)
                return row
    row = dict(key=key, src=ext, src_bytes=len(src_bytes))
    with Image.open(io.BytesIO(src_bytes)) as im:
        im.load()
        size = im.size
        has_alpha = im.mode in ('RGBA', 'LA', 'PA') or 'transparency' in im.info
        im = im.convert('RGBA' if has_alpha else 'RGB')
    src = np.asarray(im)
    out_ext, data = ext, src_bytes
    if ext == 'png':
        for q in LOSSY_LADDER:
            lossy = encode(im, quality=q, method=6, alpha_quality=100, exact=True)
            dec = np.asarray(decode(lossy).convert(im.mode))
            if has_alpha:
                alpha_exact, p, f = rgba_metrics(src, dec)
            else:
                alpha_exact, p, f = True, psnr(src, dec), 99.0
            row.update(lossy_bytes=len(lossy), lossy_q=q, psnr=round(p, 2), fringe_psnr=round(f, 2), alpha_exact=alpha_exact)
            ok = alpha_exact and p >= MIN_PSNR and f >= MIN_FRINGE_PSNR
            row.pop('reason', None)
            if not ok:
                row['reason'] = 'alpha' if not alpha_exact else 'psnr' if p < MIN_PSNR else 'fringe'
            if ok and len(lossy) < len(src_bytes):
                break
        if ok and len(lossy) < len(src_bytes):
            out_ext, data, row['mode'] = 'webp', lossy, 'lossy'
        else:
            lossless = encode(im, lossless=True, quality=100, method=6, exact=True)
            check = np.asarray(decode(lossless).convert(im.mode))
            if not np.array_equal(check, src):
                raise RuntimeError(f'{key}: lossless WebP is not bit-exact')
            row['lossless_bytes'] = len(lossless)
            if len(lossless) < len(src_bytes):
                out_ext, data, row['mode'] = 'webp', lossless, 'lossless'
                row['psnr'] = row['fringe_psnr'] = 99.0
            else:
                row['mode'] = 'kept'
    else:  # jpg: no lossless master exists, re-encode only when it saves bytes
        lossy = encode(im.convert('RGB'), quality=JPG_Q, method=6)
        dec = np.asarray(decode(lossy).convert('RGB'))
        row.update(lossy_bytes=len(lossy), psnr=round(psnr(np.asarray(im.convert('RGB')), dec), 2))
        if row['psnr'] < MIN_JPG_PSNR:
            row['mode'], row['reason'] = 'kept', 'psnr'
        elif len(lossy) < len(src_bytes):
            out_ext, data, row['mode'] = 'webp', lossy, 'lossy'
        else:
            row['mode'], row['reason'] = 'kept', 'size'
    # Re-open what is written: same size, decodable.
    with Image.open(io.BytesIO(data)) as chk:
        if chk.size != size:
            raise RuntimeError(f'{key}: size changed {size} -> {chk.size}')
    (Path(out_dir) / f'{key}.{out_ext}').write_bytes(data)
    row.update(out=out_ext, out_bytes=len(data), sha256=hashlib.sha256(data).hexdigest()[:16])
    if ckey:
        (Path(cache_dir) / f'{ckey}.{out_ext}').write_bytes(data)
        (Path(cache_dir) / f'{ckey}.json').write_text(json.dumps(row), encoding='utf-8')
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--src', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 4))
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--cache', type=Path, help='reuse results of unchanged images (keyed by source bytes and policy)')
    a = ap.parse_args()
    src, out = a.src.resolve(), a.out.resolve()
    if src == out or src in out.parents:
        sys.exit('--out must not be inside --src')
    lines = (src / 'index.txt').read_text(encoding='ascii').split()
    entries = list(zip(lines[0::2], lines[1::2]))
    if a.limit:
        entries = entries[:a.limit]
    for k, e in entries:
        if len(k) != 16 or e not in ('png', 'jpg'):
            sys.exit(f'bad index line: {k} {e}')
    out.mkdir(parents=True, exist_ok=True)
    stale = [f for f in out.iterdir() if f.is_file()]
    for f in stale:
        f.unlink()
    t0 = time.time()
    if a.cache:
        a.cache.mkdir(parents=True, exist_ok=True)
    jobs = [(k, e, str(src / f'{k}.{e}'), str(out), str(a.cache) if a.cache else '') for k, e in entries]
    rows = []
    with ProcessPoolExecutor(a.jobs) as pool:
        for i, r in enumerate(pool.map(convert, jobs, chunksize=4)):
            rows.append(r)
            if (i + 1) % 250 == 0:
                print(f'{i + 1}/{len(jobs)} {time.time() - t0:.0f}s', flush=True)
    rows.sort(key=lambda r: r['key'])
    # Byte-identical outputs are stored once: the later keys get index line "KEY EXT@FIRSTKEY" (runtime/import/texture_cache.h)
    first, dedup_bytes = {}, 0
    for r in rows:
        canon = first.setdefault((r['out'], r['sha256'], r['out_bytes']), r['key'])
        if canon != r['key']:
            (out / f"{r['key']}.{r['out']}").unlink()
            r['alias'] = canon; dedup_bytes += r['out_bytes']
    (out / 'index.txt').write_bytes(''.join(f"{r['key']} {r['out']}" + (f"@{r['alias']}" if 'alias' in r else '') + "\n"
                                            for r in rows).encode('ascii'))
    by_key = {r['key']: r for r in rows}
    for f in src.iterdir():
        if f.is_file() and f.suffix.lower() not in ('.png', '.jpg', '.webp') and f.name != 'index.txt':
            if f.name == 'manifest.json':
                m = json.loads(f.read_text(encoding='utf-8'))
                for e in m.get('entries', []) if isinstance(m, dict) else []:
                    r = by_key.get(e.get('key'))
                    if r:
                        e.update(file=f"{r.get('alias', r['key'])}.{r['out']}", bytes=r['out_bytes'], sha256=r['sha256'])
                (out / f.name).write_text(json.dumps(m, indent=1), encoding='utf-8')
            else:
                shutil.copy2(f, out / f.name)

    def stats(sel):
        b0 = sum(r['src_bytes'] for r in sel); b1 = sum(r['out_bytes'] for r in sel)
        ps = sorted(r['psnr'] for r in sel if r.get('out') == 'webp' and r['mode'] == 'lossy')
        return dict(count=len(sel), bytes_before=b0, bytes_after=b1, ratio=round(b1 / b0, 4) if b0 else None,
                    lossy=sum(r['mode'] == 'lossy' for r in sel), lossless=sum(r['mode'] == 'lossless' for r in sel),
                    kept=sum(r['mode'] == 'kept' for r in sel),
                    lossy_psnr_min=ps[0] if ps else None, lossy_psnr_median=ps[len(ps) // 2] if ps else None,
                    lossy_psnr_mean=round(sum(ps) / len(ps), 2) if ps else None)
    png = [r for r in rows if r['src'] == 'png']; jpg = [r for r in rows if r['src'] == 'jpg']
    fr = sorted(r['fringe_psnr'] for r in png if r['mode'] == 'lossy')
    reasons = {}
    for r in rows:
        if 'reason' in r:
            reasons[(r['src'], r['reason'])] = reasons.get((r['src'], r['reason']), 0) + 1
    summary = dict(source=str(src), output=str(out), seconds=round(time.time() - t0, 1),
                   policy=dict(png_lossy_quality=list(LOSSY_LADDER), min_psnr=MIN_PSNR, min_fringe_psnr=MIN_FRINGE_PSNR, jpg_quality=JPG_Q, min_jpg_psnr=MIN_JPG_PSNR),
                   all=stats(rows), png=stats(png), jpg=stats(jpg), rejected_lossy={f'{k[0]}:{k[1]}': v for k, v in reasons.items()},
                   deduplicated=dict(files=sum('alias' in r for r in rows), bytes=dedup_bytes),
                   png_lossy_fringe_psnr_min=fr[0] if fr else None,
                   worst_lossy=sorted(({k: r[k] for k in ('key', 'src', 'psnr')} for r in rows if r['mode'] == 'lossy' and r['out'] == 'webp'),
                                      key=lambda r: r['psnr'])[:10])
    (out / 'webp_report.json').write_text(json.dumps(dict(summary=summary, images=rows), indent=1), encoding='utf-8')
    print(json.dumps(summary, indent=1))


if __name__ == '__main__':
    main()
