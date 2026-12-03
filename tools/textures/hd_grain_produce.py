"""Production 4x pass for spawners, redo surfaces and missing world objects (method picked by build/texgap bake-off).
  solid/cutout <= 32 px: pbr_grain (4x-PBRify_UpscalerV4 instead of DAT2, same lock + grain)
  solid/cutout: dat2_grain (preclean -> 4xTextureDAT2 -> colour lock sigma 0.8 -> + 0.5x re-injected source grain)
  soft FX (semi-alpha > 35% of visible texels): 40% DAT2 over Lanczos, colour-locked, bicubic alpha
  flat/gradient: Lanczos
Writes build/hdtex_full/pack/<key>.jpg|png (+results.jsonl) and copies into hd_textures/ (old files backed up).
venv python -I tools/textures/hd_grain_produce.py JOBS.json   ({key: why}; spawner keys: build/hdtex_full/spawners.json)
Then add the keys to hd_textures/index.txt + manifest.json; packaging converts to WebP (tools/textures/webp_pack.py).
"""
import sys, json, time, shutil
from pathlib import Path
import numpy as np
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_grain_bake as bake
from hd_grain_bake import B, H, R, ORIG

PACK = R / 'build/hdtex_full/pack'; MASTER = R / 'hd_textures'; BACK = R / 'backups/hd_textures_replaced_20261204'


def pick(key):
    rgba = np.asarray(Image.open(ORIG / f'{key}.png').convert('RGBA'), np.float32) / 255
    cut = bool((rgba[..., 3] < 0.99).any())
    if cut and bake.is_fx(rgba):
        return 'fx_dat40'
    std, grad = B.flatness(B.extend_rgb(rgba))
    if std < 4.0 or grad < 0.9:
        return 'smooth'
    return 'pbr_grain' if max(rgba.shape[:2]) <= 32 else 'dat2_grain'   # DAT2 invents strokes/worm mesh on small dithered art


def main():
    jobs = json.load(open(R / (sys.argv[1] if len(sys.argv) > 1 else 'build/texgap/jobs.json')))
    BACK.mkdir(parents=True, exist_ok=True)
    with bake.gpu_lock():
        eng = bake.Eng(False)
        log = (PACK / 'results.jsonl').open('a'); mine = (R / 'build/hdtex_full/grain_produce.jsonl').open('a')
        for i, (key, why) in enumerate(jobs.items()):
            t0 = time.time()
            m = pick(key)
            if m == 'smooth':
                rgba = np.asarray(Image.open(ORIG / f'{key}.png').convert('RGBA'), np.float32) / 255
                h, w = rgba.shape[:2]; src = B.extend_rgb(rgba); alpha = rgba[..., 3]
                cut = bool((alpha < 0.99).any())
                out = H.resize(src, (w * 4, h * 4))
                a4 = B.alpha_up(eng, alpha, 'solid', (w * 4, h * 4))[0] if cut else None
                info = dict(cutout=cut)
            else:
                out, a4, src, al, info = bake.run(eng, key, m)
                h, w = src.shape[:2]
            out = np.clip(out, 0, 1)
            met = bake.metrics(out, a4, src, rgba[..., 3] if m == 'smooth' and info['cutout'] else (al if m != 'smooth' else None))
            ext = 'png' if a4 is not None else 'jpg'
            for d in (PACK, MASTER):
                for old in ('jpg', 'png', 'webp'):
                    f = d / f'{key}.{old}'
                    if f.exists():
                        if d == MASTER and not any((BACK / f'{key}.{e}').exists() for e in ('jpg', 'png', 'webp')):
                            shutil.copy2(f, BACK / f.name)   # first replacement only: never overwrite the pre-redo file
                        f.unlink()
            p = PACK / f'{key}.{ext}'
            rgb8 = np.clip(out * 255 + .5, 0, 255).astype(np.uint8)
            if ext == 'jpg':
                Image.fromarray(rgb8).save(p, format='JPEG', quality=92, subsampling=0, optimize=True)
            else:
                a8 = (np.clip(a4, 0, 1) * 255 + .5).astype(np.uint8)
                Image.fromarray(np.dstack([rgb8, a8]), 'RGBA').save(p, format='PNG', optimize=True)
            shutil.copy2(p, MASTER / p.name)
            rec = dict(key=key, w=w, h=h, method=m, job=why, file=p.name, secs=round(time.time() - t0, 2), **met)
            log.write(json.dumps(dict(key=key, w=w, h=h, method=m, secs=rec['secs'])) + '\n'); log.flush()
            mine.write(json.dumps(rec) + '\n'); mine.flush()
            if i % 25 == 0:
                print(i, key, m, flush=True)
    print('done', len(jobs))


if __name__ == '__main__':
    main()
