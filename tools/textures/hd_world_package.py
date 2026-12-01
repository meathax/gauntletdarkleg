"""Verify and publish the world-texture HD pack.

Checks every catalogued world texture has an output of exactly 4x its source size (cutouts RGBA, opaque RGB),
reports method/size statistics, and writes pack/manifest.json plus ATTRIBUTION.md.
The pack is derived/enhanced art, keyed by content identity (FNV-1a over decoded RGBA + dimensions),
so it never contains original files; it only matches textures decoded from the player's own game data.
"""
import argparse, collections, hashlib, json, sys
from pathlib import Path
from PIL import Image
sys.path.insert(0, str(Path(__file__).resolve().parent))


ATTRIB = """# World texture HD pack - attribution

Generated offline from the player's own game textures (not shipped with the game data):

- 4xTextureDAT2_otf (Philip Hofmann, CC BY 4.0) - texture-trained DAT2 super-resolution (base layer)
- Real-ESRGAN x4plus (xinntao, BSD-3-Clause) - base layer blend
- Stable Diffusion XL base 1.0 (Stability AI, CreativeML Open RAIL++-M) with ControlNet-Tile SDXL
  (xinsir, Apache-2.0) and sdxl-vae-fp16-fix (madebyollin, MIT) - low-strength detail refinement
- CLIP ViT-L/14 (OpenAI, MIT) - material tagging for refinement prompts only

Each output is colour-locked to its source (low frequencies come from the original), gated on structure,
hallucination and seam checks, and falls back to a plainer upscale when a check fails.
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--catalog', type=Path, required=True)
    ap.add_argument('--pack', type=Path, required=True)
    ap.add_argument('--classes', default='world,object,scene')   # catalogue classes the pack must cover
    ap.add_argument('--scene', type=Path, default=Path(__file__).resolve().parents[2] / 'build/hdscene')
    a = ap.parse_args()
    cls = set(a.classes.split(','))
    # 'scene' keys are finished by tools/textures/hd_scene_*.py in <scene>/<set>/final/world (never by hd_world_batch):
    # copy them into the pack so the index below lists them.
    if 'scene' in cls:
        import shutil
        for f in sorted(a.scene.glob('*/final/world/*')):
            if f.suffix in ('.jpg', '.png'):
                for e in ('jpg', 'png'):
                    (a.pack / f'{f.stem}.{e}').unlink(missing_ok=True)
                shutil.copy2(f, a.pack / f.name)
    rows = [r for r in json.loads((a.catalog / 'catalog.json').read_text()) if r['class'] in cls]
    if 'scene' in cls:
        from itertools import chain
        from hd_stage_hud import stamps
        from hd_stage_wheel import rewards, textures as wheel_textures
        for key, image in chain(wheel_textures(a.catalog, rows), rewards(rows), stamps()):
            (a.pack / f'{key}.jpg').unlink(missing_ok=True)
            image.save(a.pack / f'{key}.png', optimize=True)
    res = {}
    for l in (a.pack / 'results.jsonl').read_text().splitlines():
        try:
            j = json.loads(l); res[j['key']] = j
        except Exception:
            pass
    bad, entries, total = [], [], 0
    meth = collections.Counter(); bytes_by = collections.Counter(); cnt_ext = collections.Counter()
    for r in rows:
        k = r['key']
        f = next((a.pack / f'{k}.{e}' for e in ('jpg', 'png') if (a.pack / f'{k}.{e}').exists()), None)
        if f is None:
            bad.append((k, 'missing')); continue
        with Image.open(f) as im:
            im.load()
            ok = im.size == (r['width'] * 4, r['height'] * 4)
            if f.suffix == '.png' and im.mode != 'RGBA':
                ok = False
        if not ok:
            bad.append((k, 'wrong size/mode')); continue
        m = res.get(k, {}).get('method', '?')
        meth[m] += 1; cnt_ext[f.suffix] += 1
        sz = f.stat().st_size; total += sz; bytes_by[m] += sz
        entries.append(dict(key=k, file=f.name, width=r['width'] * 4, height=r['height'] * 4, method=m, bytes=sz,
                            sha256=hashlib.sha256(f.read_bytes()).hexdigest()[:16], dirs=r['dirs']))
    summ = dict(textures=len(rows), ok=len(entries), bad=len(bad), total_bytes=total, total_mb=round(total / 1e6, 1),
                methods=dict(meth), mb_by_method={k: round(v / 1e6, 1) for k, v in bytes_by.items()}, formats=dict(cnt_ext))
    (a.pack / 'manifest.json').write_text(json.dumps(dict(summary=summ, bad=bad[:50], entries=entries), indent=1))
    (a.pack / 'ATTRIBUTION.md').write_text(ATTRIB, encoding='utf-8')
    # index.txt is what the game loads (runtime/import/texture_cache.h): '<key> <jpg|png>' per line, sorted.
    lines = [e['key'] + ' ' + e['file'].rsplit('.', 1)[1] for e in sorted(entries, key=lambda e: e['key'])]
    (a.pack / 'index.txt').write_bytes(('\n'.join(lines) + '\n').encode('ascii'))
    print(json.dumps(summ))
    if bad:
        print('BAD', bad[:10])


if __name__ == '__main__':
    main()
