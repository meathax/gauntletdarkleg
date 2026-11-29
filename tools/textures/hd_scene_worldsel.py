"""Select-a-Journey hub (game state 0x400c, model set /worldsel) redrawn at 4x (docs/HD_SCENE_WORLDSEL.md).

  python -I tools/textures/hd_scene_worldsel.py plan               # inventory + recipe per key -> build/hdscene/worldsel/plan.json
  python -I tools/textures/hd_scene_worldsel.py gpu [--batch 60]   # sky strips, textures, rune glow layers (each batch under gpu_lock)
  python -I tools/textures/hd_scene_worldsel.py text               # COMPLETE / TRAVELED stamps re-set in PT Serif Bold (CPU)
  python -I tools/textures/hd_scene_worldsel.py post               # edge-lock sky variants to the ring, verify
  python -I tools/textures/hd_scene_worldsel.py package [--out DIR] # <key>.jpg|png at exactly 4x + index.txt
  python -I tools/textures/hd_scene_worldsel.py preview            # before/after sheets

Run with the hd_world_batch venv (build/hdtex_samples_20261125/venv, torch + spandrel + diffusers 0.43).
Recipes: 'sky' (one panorama ring and one open strip, assembled from tiles, refined as ONE image with horizontal circular
padding, then split: the joins are inside the image), 'sky_variant' (alternative frames of a ring tile: refined alone, then
edge-locked to the ring tiles they join), 'rune_on' (lit glyph = HD unlit stone + the DAT2 glow difference, so a lit and
unlit stone are the same stone), 'text' (lettering re-set in a real font), 'fx' (flames, smoke, lightning, glows, animation
frames: TextureDAT2 blend, never SDXL), 'sdxl' (RealVisXL V5 + ControlNet-Union Tile/Canny, gated, falling back
light -> DAT2 -> smooth; circular padding when the texture tiles), 'smooth' (flat / blank).
"""
import argparse, json, struct, sys, time
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tools/scene_export'), str(Path(__file__).resolve().parent)]
CAT = ROOT / 'build/hdtex_full'
WS = ROOT / 'build/hdscene/worldsel'
HD = WS / 'hd'                       # lossless 4x masters (RGBA png)
OUT = ROOT / 'build/agent_worldsel/out'

# Sky panorama ring around the hub (tile indices in /worldsel/textures.rom), measured by edge continuity: every join's
# column difference is 0.1-1.8x the tiles' own neighbour-column difference (other pairs 2-50x). Closes 61 -> 49.
RING = [49, 33, 329, 328, 281, 278, 357, 356, 29, 26, 350, 212, 250, 247, 53, 51, 61]
# alternative frames: index -> (left neighbour, right neighbour or None)
VARIANTS = {32: (49, 329), 327: (329, 281), 280: (327, None)}
STRIPS = [[35, 31, 3]]               # open sky strip (sunset with towers); 3 also repeats onto itself
SELF_WRAP = {3}
RUNES = [(16, 17), (18, 19), (20, 21), (43, 44), (45, 46), (47, 48), (66, 67), (68, 69), (70, 71), (263, 264), (265, 266), (267, 268)]
TEXT = {41: 'COMPLETE', 360: 'TRAVELED'}
KEYS = [37, 55, 60, 63, 65, 294, 312, 440]
FX = (list(range(72, 130)) + list(range(190, 193)) + list(range(195, 211)) + list(range(365, 410)) +
      [23, 27, 34, 38, 39, 40, 220, 258, 259, 260, 262, 300, 330, 355])
PROMPTS = {
    'sky': 'dramatic dark fantasy sky panorama, glowing storm clouds, distant mountains, painted matte background',
    'rune': 'grey granite rune stone with a deeply carved glyph, chipped weathered edges',
    'key': 'ornate antique golden key, polished engraved gold metal',
}
EXTRA = {52: 'desert sand dunes stretching to the horizon', 3: 'blood red sunset sky with burnt ruins and watch towers',
         31: 'blood red sunset sky with a watch tower on a hill', 35: 'dark purple and red sunset sky', 285: 'starry night sky',
         193: 'roaring wall of flames', 11: 'molten lava', 253: 'molten lava', 211: 'molten lava rock and fire',
         302: 'red riveted metal mesh', 22: 'ornate gold filigree', 41: None, 360: None}
TREES = [221, 222, 276, 277, 282, 286, 303, 347, 348, 349, 351, 352, 353, 358, 359, 361, 362]


def catalog_rows():
    rows = json.loads((CAT / 'catalog.json').read_text(encoding='utf-8'))
    return {r['key']: r for r in rows if '/worldsel' in r['dirs']}


def disk_index():
    """Every /worldsel texture record in file order: index -> key (same identity as hd_catalog.py)."""
    import gdl_disk
    from export_scene import decode_texels
    from hd_catalog import identity
    disk = gdl_disk.FsysDisk(ROOT / 'roms/gauntdl.img')
    ents = {e.path.lower(): e.path for e in disk.entries() if not e.is_directory}
    b = disk.read_file(ents['/worldsel/objects.rom']); raw = disk.read_file(ents['/worldsel/textures.rom'])
    no, nt = struct.unpack_from('<II', b, 96)
    start, idx = 104 + no * 140, {}
    for i in range(nt):
        rec = b[start + i * 80:start + (i + 1) * 80]
        _, _, fmt, flags, ww, hh, off = struct.unpack_from('<4B2HI', rec)
        if 0 < ww <= 256 and 0 < hh <= 256 and fmt not in (5, 6, 7, 14) and fmt < 15:
            rgba = decode_texels(raw[off:off + ww * hh * (2 if fmt >= 8 else 1)], fmt, struct.unpack_from('<12I', rec, 32))
            idx[i] = identity(rgba, ww, hh)
    return idx


def load(key):
    return np.asarray(Image.open(CAT / 'originals' / f'{key}.png').convert('RGBA'), np.float32) / 255


def plan(_a):
    import hd_world_batch as B
    cat = catalog_rows()
    idx = disk_index()
    first = {}
    for i, k in sorted(idx.items()):
        first.setdefault(k, i)
    assert set(first) == set(cat), (len(first), len(cat))
    sky = set(RING) | set(VARIANTS) | {i for s in STRIPS for i in s}
    rune_on = {b: a for a, b in RUNES}
    entries = []
    for k, i in sorted(first.items(), key=lambda t: t[1]):
        r = cat[k]
        rgba = load(k)
        a = rgba[..., 3]
        cutout = bool((a < 0.99).any())
        e = dict(key=k, i=i, all=[j for j, kk in sorted(idx.items()) if kk == k], w=r['width'], h=r['height'],
                 cutout=cutout, shared=[d for d in r['dirs'] if d != '/worldsel'][:8])
        src = B.extend_rgb(rgba)
        std, grad = B.flatness(src)
        if not a.any() or std < 1.0:
            e['recipe'] = 'smooth'
        elif i in TEXT:
            e['recipe'], e['text'] = 'text', TEXT[i]
        elif i in RING or any(i in s for s in STRIPS):
            e['recipe'] = 'sky'
        elif i in VARIANTS:
            e['recipe'], e['joins'] = 'sky_variant', VARIANTS[i]
        elif i in rune_on:
            e['recipe'], e['base'] = 'rune_on', first_key(idx, rune_on[i])
        elif i in FX:
            e['recipe'] = 'fx'
        else:
            e['recipe'] = 'sdxl'
            e['tiling'] = (not cutout) and B.is_tiling(src)
            if any(i == p for p, _ in RUNES) or i == 307:
                e['prompt'] = PROMPTS['rune']
            elif i in KEYS:
                e['prompt'] = PROMPTS['key']
            elif i in TREES:
                e['prompt'] = 'dark gothic forest, dense pine and oak trees, leafy foliage'
            elif EXTRA.get(i):
                e['prompt'] = EXTRA[i]
        if i in sky or i in VARIANTS:
            e['prompt'] = EXTRA.get(i) or PROMPTS['sky']
        a_kind = None
        if cutout:
            semi = float(((a > 0.06) & (a < 0.94)).mean())
            a_kind = 'solid' if semi < 0.05 else 'soft' if semi < 0.4 else 'fx'
        e['alpha_kind'] = a_kind
        entries.append(e)
    WS.mkdir(parents=True, exist_ok=True)
    (WS / 'plan.json').write_text(json.dumps(entries, indent=1), encoding='utf-8')
    import collections
    print(len(entries), collections.Counter(e['recipe'] for e in entries))


def first_key(idx, i):
    return idx[i]


def plan_rows():
    return json.loads((WS / 'plan.json').read_text(encoding='utf-8'))


def save_hd(key, rgb, alpha):
    HD.mkdir(parents=True, exist_ok=True)
    rgb8 = np.clip(rgb * 255 + .5, 0, 255).astype(np.uint8)
    a8 = np.full(rgb8.shape[:2], 255, np.uint8) if alpha is None else np.clip(alpha * 255 + .5, 0, 255).astype(np.uint8)
    Image.fromarray(np.dstack([rgb8, a8]), 'RGBA').save(HD / f'{key}.png', compress_level=3)


def log(info):
    with (WS / 'results.jsonl').open('a', encoding='utf-8') as f:
        f.write(json.dumps(info) + '\n')


def done_keys():
    p = WS / 'results.jsonl'
    if not p.exists():
        return set()
    out = set()
    for l in p.read_text(encoding='utf-8').splitlines():
        try:
            j = json.loads(l)
        except Exception:
            continue
        if j.get('method') != 'error' and (HD / f"{j['key']}.png").exists():
            out.add(j['key'])
    return out


def seed_of(s):
    import zlib
    return zlib.crc32(s.encode()) & 0x7fffffff


def do_strip(eng, E, by_i, tiles, closed):
    """Tiles side by side -> one image, refined once (pad 'x' when the strip closes on itself), then split."""
    import hd_scene_worldsel_engine as G
    import hd_world_samples as H
    srcs = [load(by_i[i]['key'])[..., :3] for i in tiles]
    strip = np.concatenate(srcs, 1)
    pad = 'x' if closed else 'none'
    h, w = strip.shape[:2]
    size4 = (w * 4, h * 4)
    lanczos4 = H.resize(strip, size4)
    clean = H.preclean(strip, False)
    dat = G.run_sr(eng, 'texdat', clean, pad)
    anch = G.colour_lock(dat, strip, pad)
    real = G.run_sr(eng, 'realesrgan', clean, pad)
    # Windowed refinement: one pass over the whole 2176-px ring at 4x (8704 x 512) does not fit beside other GPU users
    # (it spilled into shared memory and ran > 30 min). Windows of 384 source px (3 tiles, 2304 x 768 at 6x) step by
    # 128 px; each 128-px block comes from the window centred on it, and consecutive windows are cross-faded over
    # +-64 output px around every block boundary (both windows rendered that band with full context).
    WW, ST, F = 384, 128, 64
    starts = list(range(0, w, ST))
    info = dict(key='strip:' + ','.join(map(str, tiles)), method='dat2', windows=len(starts))
    out = anch
    prompt = PROMPTS['sky'] if closed else by_i[tiles[-1]].get('prompt') or PROMPTS['sky']
    def cols(c0):
        return np.arange(c0, c0 + WW) % w if closed else np.arange(min(max(c0, 0), max(w - WW, 0)), min(max(c0, 0), max(w - WW, 0)) + min(WW, w))
    for name, base_a, st, cs, lock in (('sdxl_strong', 0.5 * anch + 0.5 * real, 0.5, 0.75, 1.4), ('sdxl_light', anch, 0.36, 0.9, 1.0)):
        acc = np.zeros((h * 4, w * 4, 3), np.float32); wsum = np.zeros((1, w * 4, 1), np.float32)
        for c in starts:
            cc = cols(c - ST)
            cc4 = (cc[:, None] * 4 + np.arange(4)[None]).ravel()
            src_w = strip[:, cc]
            d = eng.diffuse(base_a[:, cc4], len(cc) * 6, h * 6, prompt, 'none', st, cs, seed_of(info['key'] + str(c)), steps=30)
            d = H.resize(G.colour_lock(d, src_w, 'none', sigma_src=lock), (len(cc) * 4, h * 4), Image.LANCZOS)
            # weight: 1 on the block [c, c+ST), linear ramps of F output px outside it, 0 elsewhere
            x4 = ((cc4 - c * 4 + w * 2) % (w * 4)) - w * 2 if closed else cc4 - c * 4
            wt = np.clip(1 - np.maximum(-x4, x4 - (ST * 4 - 1)) / F, 0, 1).astype(np.float32)
            np.add.at(acc, (slice(None), cc4), d * wt[None, :, None])
            np.add.at(wsum, (slice(None), cc4), wt[None, :, None])
        d4 = acc / np.maximum(wsum, 1e-6)
        ok, m = G.gate(d4, strip, anch, lanczos4, pad)
        info[name] = m
        if ok:
            out, info['method'] = d4, name
            break
    x = 0
    for i, src in zip(tiles, srcs):
        tw4 = src.shape[1] * 4
        save_hd(by_i[i]['key'], out[:, x:x + tw4], None)
        log(dict(key=by_i[i]['key'], i=i, method='strip_' + info['method'], strip=info['key']))
        x += tw4
    log(info)
    print(info, flush=True)


def do_one(eng, e):
    import hd_scene_worldsel_engine as G
    import hd_world_batch as B
    rgba = load(e['key'])
    src = B.extend_rgb(rgba)
    alpha = rgba[..., 3] if e['cutout'] else None
    pad = 'both' if e.get('tiling') else 'none'
    t0 = time.time()
    kind = 'fx' if e['recipe'] == 'fx' else e.get('alpha_kind')
    if e['recipe'] == 'smooth':
        import hd_world_samples as H
        out, info = H.resize(src, (e['w'] * 4, e['h'] * 4)), dict(method='smooth')
    else:
        strict = e['recipe'] != 'sky_variant'
        out, info = G.refine(eng, src, e.get('prompt'), pad, seed_of(e['key']), cutout=e['cutout'],
                             kind='fx' if e['recipe'] == 'fx' else None, strict=strict)
    a4 = None
    if alpha is not None:
        if not alpha.any():
            a4 = np.zeros((e['h'] * 4, e['w'] * 4), np.float32); info['alpha'] = 'zero'
        else:
            a4, info['alpha'] = B.alpha_up(eng, alpha, kind, (e['w'] * 4, e['h'] * 4))
    save_hd(e['key'], out, a4)
    info.update(key=e['key'], i=e['i'], recipe=e['recipe'], secs=round(time.time() - t0, 1))
    log(info)
    return info


def do_rune_on(eng, e, by_key):
    """Lit stone = the HD unlit stone + (DAT2(lit) - DAT2(unlit)): same stone, sharp glow."""
    import hd_scene_worldsel_engine as G
    import hd_world_batch as B
    on, off = load(e['key']), load(e['base'])
    hd_off = np.asarray(Image.open(HD / f"{e['base']}.png").convert('RGBA'), np.float32) / 255
    d_on = G.run_sr(eng, 'texdat', B.extend_rgb(on), 'none')
    d_off = G.run_sr(eng, 'texdat', B.extend_rgb(off), 'none')
    rgb = np.clip(hd_off[..., :3] + (d_on - d_off), 0, 1)
    save_hd(e['key'], rgb, hd_off[..., 3])
    info = dict(key=e['key'], i=e['i'], recipe='rune_on', method='rune_on', base=e['base'])
    log(info)
    return info


def gpu(a):
    from gpu_lock import gpu_lock
    rows = plan_rows()
    by_i = {}
    for e in rows:
        for j in e['all']:
            by_i[j] = e
    by_key = {e['key']: e for e in rows}
    while True:
        done = done_keys()
        jobs = []
        if not all(by_i[i]['key'] in done for i in RING):
            jobs.append(('strip', RING, True))
        for s in STRIPS:
            if not all(by_i[i]['key'] in done for i in s):
                jobs.append(('strip', s, False))
        order = {'sdxl': 0, 'sky_variant': 1, 'fx': 2, 'smooth': 3}
        singles = sorted((e for e in rows if e['recipe'] in order and e['key'] not in done), key=lambda e: (order[e['recipe']], e['i']))
        jobs += [('one', e, None) for e in singles]
        if not jobs:
            jobs = [('rune', e, None) for e in rows if e['recipe'] == 'rune_on' and e['key'] not in done and e['base'] in done]
        if not jobs:
            break
        jobs = jobs[:a.batch]
        with gpu_lock():
            import hd_scene_worldsel_engine as G
            eng = G.Engine(clip=True)
            t0 = time.time()
            for n, (kind, x, closed) in enumerate(jobs):
                try:
                    if kind == 'strip':
                        do_strip(eng, None, by_i, x, closed)
                    elif kind == 'rune':
                        do_rune_on(eng, x, by_key)
                    else:
                        info = do_one(eng, x)
                        print(n + 1, len(jobs), x['i'], info.get('method'), info.get('secs'), flush=True)
                except Exception as ex:
                    import traceback; traceback.print_exc()
                    log(dict(key=x['key'] if isinstance(x, dict) else str(x), method='error', error=repr(ex)[:300]))
            print(f'batch {len(jobs)} in {(time.time() - t0) / 60:.1f} min', flush=True)
            del eng
            import gc, torch
            gc.collect(); torch.cuda.empty_cache()
        if a.once:
            break


def text(_a):
    import hd_scene_worldsel_text as T
    for e in plan_rows():
        if e['recipe'] != 'text':
            continue
        rgba, m = T.stamp(load(e['key']), e['text'])
        save_hd(e['key'], rgba[..., :3], rgba[..., 3])
        log(dict(key=e['key'], i=e['i'], recipe='text', method='font', **m))
        print(e['i'], e['text'], m)


def edge_lock(img, target, side, k):
    """Bend the outer k columns of img so its `side` column equals target (per row, low-frequency only)."""
    import hd_world_samples as H
    col = img[:, 0] if side == 'left' else img[:, -1]
    delta = H.gblur((target - col)[:, None, :], 2.0)[:, 0, :]
    ramp = (1 - np.arange(k) / k) ** 2
    out = img.copy()
    if side == 'left':
        out[:, :k] += delta[:, None, :] * ramp[None, :, None]
    else:
        out[:, -k:] += delta[:, None, :] * ramp[::-1][None, :, None]
    return np.clip(out, 0, 1)


def post(_a):
    rows = plan_rows()
    by_i = {j: e for e in rows for j in e['all']}
    rd = lambda i: np.asarray(Image.open(HD / f"{by_i[i]['key']}.png").convert('RGB'), np.float32) / 255
    rep = {}
    for v, (l, r) in VARIANTS.items():
        img = rd(v)
        k = img.shape[1] // 6
        img = edge_lock(img, rd(l)[:, -1], 'left', k)
        if r is not None:
            img = edge_lock(img, rd(r)[:, 0], 'right', k)
        save_hd(by_i[v]['key'], img, None)
        rep[v] = 'locked'
    for i in SELF_WRAP:              # a strip end that also repeats onto itself: meet halfway
        img = rd(i)
        k = img.shape[1] // 8
        t = 0.5 * (img[:, 0] + img[:, -1])
        left_n = STRIPS[0][STRIPS[0].index(i) - 1] if i in STRIPS[0] and STRIPS[0].index(i) else None
        if left_n is None:
            img = edge_lock(img, t, 'left', k)
        img = edge_lock(img, img[:, 0], 'right', k)
        save_hd(by_i[i]['key'], img, None)
        rep[i] = 'self-wrap'
    # join report: every ring/strip/variant join, column step vs interior step at 4x
    joins = [(RING[n], RING[(n + 1) % len(RING)]) for n in range(len(RING))] + \
            [(s[n], s[n + 1]) for s in STRIPS for n in range(len(s) - 1)] + \
            [(l, v) for v, (l, r) in VARIANTS.items()] + [(v, r) for v, (l, r) in VARIANTS.items() if r is not None] + [(i, i) for i in SELF_WRAP]
    worst = 0
    for a_, b_ in joins:
        A, Bm = rd(a_), rd(b_)
        step = np.abs(A[:, -1] - Bm[:, 0]).mean()
        inner = 0.5 * (np.abs(A[:, -1] - A[:, -2]).mean() + np.abs(Bm[:, 0] - Bm[:, 1]).mean()) + 1e-4
        worst = max(worst, step / inner)
        rep[f'{a_}->{b_}'] = round(float(step / inner), 2)
    rep['worst'] = round(float(worst), 2)
    (WS / 'joins.json').write_text(json.dumps(rep, indent=1), encoding='utf-8')
    print(rep)


def package(a):
    out = Path(a.out) / 'world'
    out.mkdir(parents=True, exist_ok=True)
    lines, bad = [], []
    for e in plan_rows():
        f = HD / f"{e['key']}.png"
        if not f.exists():
            bad.append((e['i'], 'missing')); continue
        im = Image.open(f).convert('RGBA')
        if im.size != (e['w'] * 4, e['h'] * 4):
            bad.append((e['i'], 'size')); continue
        if e['cutout']:
            im.save(out / f"{e['key']}.png", optimize=True)
            lines.append(f"{e['key']} png")
        else:
            im.convert('RGB').save(out / f"{e['key']}.jpg", quality=93, subsampling=0, optimize=True)
            lines.append(f"{e['key']} jpg")
    (out / 'index.txt').write_bytes(('\n'.join(sorted(lines)) + '\n').encode('ascii'))
    tot = sum(p.stat().st_size for p in out.iterdir())
    print(len(lines), 'packaged', round(tot / 1e6, 1), 'MB', 'bad', bad)


def preview(a):
    from PIL import ImageDraw
    rows = plan_rows()
    by_i = {j: e for e in rows for j in e['all']}
    pv = ROOT / 'build/agent_worldsel/previews'
    pv.mkdir(parents=True, exist_ok=True)
    def sheet(name, idxs, cell=256, cols=6):
        idxs = [i for i in idxs if (HD / f"{by_i[i]['key']}.png").exists()]
        n = len(idxs)
        if not n:
            return
        W = Image.new('RGB', (cols * 2 * cell, ((n + cols - 1) // cols) * cell), (40, 40, 40))
        for m, i in enumerate(idxs):
            e = by_i[i]
            hd = Image.open(HD / f"{e['key']}.png").convert('RGBA')
            src = Image.open(CAT / 'originals' / f"{e['key']}.png").convert('RGBA').resize(hd.size, Image.NEAREST)
            for z, im in enumerate((src, hd)):
                s = cell / max(im.size)
                im = im.resize((max(1, int(im.width * s)), max(1, int(im.height * s))), Image.LANCZOS)
                bg = Image.new('RGBA', im.size, (40, 40, 40, 255)); bg.alpha_composite(im)
                W.paste(bg.convert('RGB'), ((m % cols) * 2 * cell + z * cell, (m // cols) * cell))
            ImageDraw.Draw(W).text(((m % cols) * 2 * cell + 2, (m // cols) * cell + 2), str(i), fill=(255, 255, 0))
        if W.width > 1600:
            W = W.resize((1600, int(W.height * 1600 / W.width)), Image.LANCZOS)
        W.save(pv / f'{name}.jpg', quality=88)
    ring = [np.asarray(Image.open(HD / f"{by_i[i]['key']}.png").convert('RGB')) for i in RING if (HD / f"{by_i[i]['key']}.png").exists()]
    if len(ring) == len(RING):
        hd = Image.fromarray(np.concatenate(ring, 1))
        src = Image.fromarray(np.concatenate([np.asarray(Image.open(CAT / 'originals' / f"{by_i[i]['key']}.png").convert('RGB')) for i in RING], 1)).resize(hd.size, Image.NEAREST)
        both = Image.new('RGB', (hd.width, hd.height * 2)); both.paste(src, (0, 0)); both.paste(hd, (0, hd.height))
        both.resize((1600, int(both.height * 1600 / both.width)), Image.LANCZOS).save(pv / 'sky_ring_before_after.jpg', quality=88)
        hd.crop((0, 0, 1600, hd.height)).save(pv / 'sky_ring_hd_crop_1to1.jpg', quality=90)
    sheet('runes_keys_stamps', [p for p, _ in RUNES[:6]] + [q for _, q in RUNES[:6]] + KEYS + list(TEXT))
    sheet('surfaces_a', [e['i'] for e in rows if e['recipe'] == 'sdxl'][:36])
    sheet('surfaces_b', [e['i'] for e in rows if e['recipe'] == 'sdxl'][36:72])
    sheet('surfaces_c', [e['i'] for e in rows if e['recipe'] == 'sdxl'][72:])
    sheet('fx', [e['i'] for e in rows if e['recipe'] == 'fx'][::3])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmd', choices=('plan', 'gpu', 'text', 'post', 'package', 'preview'))
    ap.add_argument('--batch', type=int, default=60)
    ap.add_argument('--once', action='store_true')
    ap.add_argument('--out', default=str(OUT))
    a = ap.parse_args()
    globals()[a.cmd](a)


if __name__ == '__main__':
    main()
