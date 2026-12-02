"""One HD select painting per code character, repainted from its current P1 painting (LOL/, 2026-12-02).

Same model and settings as the main-hero roster (hd_select_scratch.py reference/repaint): Qwen-Image-Edit-2511 Q6_K,
one reference image (LOL/current_hd/<NN_name_id>_p1.png at 672 x 1920), 40 steps, true CFG 4, text+image encoded in a
separate process. The painting is reused for P2-P4 by hd_codechar_variants.py (frame + header only).
  <seedvr2 venv python> -I tools/textures/hd_lol_repaint.py encode [--only stk,sum]
  <seedvr2 venv python> -I tools/textures/hd_lol_repaint.py paint  --seeds 1,2 [--only stk,sum]
  python -I tools/textures/hd_lol_repaint.py sheet --only stk,sum      (review sheet: current | seeds | model render)
  python -I tools/textures/hd_lol_repaint.py install --pick stk=2,sum=1 (896x2560 to LOL/approved, manifest p1_output_path)
Outputs: LOL/emb/<id>.pt, LOL/out/<id>_s<seed>.png, LOL/review/, LOL/approved/<id>_p1.png.
"""
import argparse, json, os, sys
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
LOL = ROOT / 'LOL'
MAN = ROOT / 'build/selart_new/code_characters_manifest.json'
W, H = 672, 1920

# Where the current painting and the manifest text disagree, or a gag character needs its joke kept.
EXTRA = {
    'stk': 'This is a deliberately silly gag character and must stay one: a flat, perfectly thin jet-black stick-figure '
           'body drawn as single straight black lines for neck, arms, legs and torso, with a big flat bright yellow '
           'circular smiley-face head. Do not give it a real human body, muscles, clothes or a realistic face. Only the '
           'sword, lighting and background are painted realistically.',
    'kjh': 'This is a deliberately silly gag character and must stay one: an oversized realistic human head in a cap '
           'sitting on a thin flat jet-black stick-figure body made of single straight black lines. Do not give it a '
           'real human body, clothes or muscles. The head is a beautifully painted realistic portrait.',
    'pnk': 'This is a deliberately silly gag character and must stay one: an oversized realistic human head with a '
           'green spiky mohawk sitting on a thin flat jet-black stick-figure body made of single straight black lines. '
           'Do not give it a real human body, clothes or muscles. The head is a beautifully painted realistic portrait.',
    'nud': 'She wears a long fluffy white bathrobe tied at the waist, exactly as in image 1, barefoot, raising a '
           'gold-hilted silver sword. No censor bars.',
}


def chars(only=None):
    man = [e for e in json.loads(MAN.read_text(encoding='utf-8')) if e.get('id') and e['id'] != 'pojo']
    for e in man:
        if only and e['id'] not in only:
            continue
        ref = next(LOL.glob(f"current_hd/*_{e['id']}_p1.png"))
        yield e, ref


# Characters whose head/hat/mohawk reaches the PLAYER header in the current painting: the reference is scaled down
# about the feet (bottom centre) over a blurred copy of itself, so the repaint stands lower (2026-12-02).
SHRINK = json.loads((LOL / 'shrink.json').read_text()) if (LOL / 'shrink.json').exists() else {}


def reference(ref, d=None):
    from PIL import ImageFilter
    im = Image.open(ref).convert('RGB').resize((W, H), Image.Resampling.LANCZOS)
    k = SHRINK.get(d)
    if not k:
        return im
    bg = im.filter(ImageFilter.GaussianBlur(24))
    sm = im.resize((round(W * k), round(H * k)), Image.Resampling.LANCZOS)
    bg.paste(sm, ((W - sm.width) // 2, H - sm.height - round(H * 0.02)))
    return bg


def prompt(e):
    desc = EXTRA.get(e['id'], '') if e['id'] == 'nud' else e.get('description', '')
    extra = '' if e['id'] == 'nud' else EXTRA.get(e['id'], '')
    return (
        "Repaint this character-select portrait as a masterful, highly detailed professional dark-fantasy illustration, "
        "matching image 1 closely. Image 1 is the authority: keep exactly the same character, identity, face, body type, "
        "costume, colours, headwear, hair, weapon and the hand that holds it, full body from head to feet, facing the viewer, "
        "with the top of the head (and any raised hand, hat or weapon) no higher than the top of the head in image 1, at "
        "least 14 percent of the image height below the top edge, and the feet on the ground near the bottom. Keep the same moonlit gothic "
        "castle ruins and stormy purple night sky. Raise the quality to a premium painted look: crisp realistic detail of "
        "skin, cloth folds, leather, metal and wood, a beautifully painted expressive face, natural hands with five fingers "
        "firmly gripping the weapon, correct anatomy, cinematic lighting with a cold moonlit rim light and dramatic shadows, "
        "a confident heroic stance with weight and attitude. Ignore the silver frame and lettering; paint only the "
        "illustration behind them. No extra people, no text. "
        f"Character: {e['name']}. {desc} {extra} Pose: {e.get('pose', '')}"
    )


def cmd_encode(a):
    import torch
    from hashlib import sha256
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    import hd_select_scratch as S
    from gpu_lock import gpu_lock
    d = LOL / 'emb'; d.mkdir(exist_ok=True)
    with gpu_lock():
        p = S.text_pipe(edit=True)
        for e, ref in chars(a.only):
            im = reference(ref, e["id"])
            w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
            cond = [p.image_processor.resize(im, h, w)]
            pr = prompt(e)
            with torch.inference_mode():
                pe, pm = p.encode_prompt(image=cond, prompt=pr, device='cuda')
                ne, nm = p.encode_prompt(image=cond, prompt=' ', device='cuda')
            torch.save(dict(pe=pe.cpu(), pm=S._c(pm), ne=ne.cpu(), nm=S._c(nm), prompt=pr,
                            reference=sha256(im.tobytes()).hexdigest()), d / f"{e['id']}.pt")
            print('encoded', e['id'], flush=True)


def cmd_paint(a):
    import torch
    from hashlib import sha256
    import hd_select_scratch as S
    from gpu_lock import gpu_lock
    o = LOL / 'out'; o.mkdir(exist_ok=True)
    with gpu_lock():
        p = S.gen_pipe(edit=True)
        for e, ref in chars(a.only):
            im = reference(ref, e["id"])
            emb = torch.load(LOL / 'emb' / f"{e['id']}.pt")
            if emb['prompt'] != prompt(e) or emb['reference'] != sha256(im.tobytes()).hexdigest():
                raise ValueError(f"stale embedding for {e['id']}: run encode again")
            for seed in a.seeds:
                t = o / f"{e['id']}_s{seed}.png"
                if t.exists():
                    continue
                r = p(image=[im], **S._embeds(emb), width=W, height=H, true_cfg_scale=a.cfg,
                      num_inference_steps=a.steps, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
                r.save(t.with_suffix('.tmp'), format='PNG'); t.with_suffix('.tmp').replace(t)
                print('painted', e['id'], seed, flush=True)


def framer():
    """P1 frame + header over a painting, exactly as hd_codechar_variants does it (preview only)."""
    import numpy as np
    import hd_codechar_variants as V
    sel, _ = V.A.catalog()
    fm, panel, bgt, med = V.frame_of(sel, V.A.heroes(), 1)
    def f(path):
        art = np.asarray(Image.open(path).convert('RGB').resize((896, 2560), Image.Resampling.LANCZOS), np.float32)
        res = (art * (1 - fm) + panel * fm).clip(0, 255).astype(np.uint8)
        return Image.fromarray(V.A.real_header(res, bgt[:V.A.COL_H], 1, V.S8, layout=med[:V.A.COL_H]))
    return f


def cmd_sheet(a):
    from PIL import ImageDraw
    rv = LOL / 'review'; rv.mkdir(exist_ok=True)
    tw, th = 300, 857
    frame = framer()
    for e, ref in chars(a.only):
        outs = sorted((LOL / 'out').glob(f"{e['id']}_s*.png"), key=lambda f: int(f.stem.split('_s')[1]))
        mr = Path(e['ref_image']); tiles = [('current', ref)] + [(f.stem.split('_')[1], frame(f)) for f in outs]
        if mr.exists():
            tiles.append(('model', mr))
        sh = Image.new('RGB', (tw * len(tiles), th + 24), (16, 16, 20)); dr = ImageDraw.Draw(sh)
        for i, (lab, f) in enumerate(tiles):
            im = (f if isinstance(f, Image.Image) else Image.open(f)).convert('RGBA'); im.thumbnail((tw, th), Image.Resampling.LANCZOS)
            bg = Image.new('RGBA', (tw, th), (40, 40, 48, 255)); bg.alpha_composite(im, ((tw - im.width) // 2, (th - im.height) // 2))
            sh.paste(bg.convert('RGB'), (i * tw, 24)); dr.text((i * tw + 6, 5), f"{e['id']} {lab}", fill=(255, 255, 0))
        sh.save(rv / f"{e['id']}.jpg", quality=88)
        print('sheet', rv / f"{e['id']}.jpg")


def settle(im, k=1.0):
    """896 x 2560 painting; k < 1 scales it about the bottom centre so a head/hat that reaches the PLAYER header
    sits lower. The gaps are the unscaled painting: sides stay under the frame's side bars (k >= 0.95), the top is
    sky inside the header band, joined with a feathered seam."""
    import numpy as np
    from PIL import ImageFilter
    big = im.convert('RGB').resize((896, 2560), Image.Resampling.LANCZOS)
    if k >= 1:
        return big
    sm = big.resize((round(896 * k), round(2560 * k)), Image.Resampling.LANCZOS)
    x0, y0 = (896 - sm.width) // 2, 2560 - sm.height
    m = Image.new('L', (896, 2560), 0); m.paste(255, (x0, y0 + 30, x0 + sm.width, 2560))
    m = m.filter(ImageFilter.GaussianBlur(14))
    top = Image.new('RGB', (896, 2560)); top.paste(sm, (x0, y0)); top.paste(sm.crop((0, 0, sm.width, 1)).resize((sm.width, y0 + 1)), (x0, 0))
    return Image.composite(top, big, m)


def preview(a):
    """Framed P1 preview of install picks before installing: LOL/review/settle_<id>.jpg."""
    f = framer()
    for kv in a.pick.split(','):
        d, v = kv.split('='); seed, _, k = v.partition('@')
        im = settle(Image.open(LOL / 'out' / f'{d}_s{seed}.png'), float(k or 1))
        tmp = LOL / 'review' / f'_{d}.png'; im.save(tmp)
        fr = f(tmp); tmp.unlink(); fr.convert('RGB').resize((448, 1280)).save(LOL / 'review' / f'settle_{d}.jpg', quality=88)
        print('preview', d)


def cmd_install(a):
    picks = dict(kv.split('=') for kv in a.pick.split(','))
    ap = LOL / 'approved'; ap.mkdir(exist_ok=True)
    man = json.loads(MAN.read_text(encoding='utf-8'))
    for e in man:
        if e.get('id') not in picks:
            continue
        seed, _, k = picks[e['id']].partition('@')            # 'pnk=4@0.95': scale about the feet
        src = LOL / 'out' / f"{e['id']}_s{seed}.png"
        dst = ap / f"{e['id']}_p1.png"
        settle(Image.open(src), float(k or 1)).save(dst, optimize=True)
        e['p1_output_path'] = str(dst).replace('/', '\\'); e['status'] = 'p1_approved'
        e['notes'] = (e.get('notes', '') + f" | LOL repaint 2026-12-02: seed {picks[e['id']]} ({src.name}).").strip(' |')
        print('installed', e['id'], dst)
    tmp = MAN.with_suffix('.tmp'); tmp.write_text(json.dumps(man, indent=1), encoding='utf-8'); tmp.replace(MAN)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'paint', 'sheet', 'install', 'preview'])
    ap.add_argument('--only', type=lambda s: set(s.split(',')), default=None)
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1, 2])
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=4.0)
    ap.add_argument('--pick', default='')
    a = ap.parse_args()
    {'encode': cmd_encode, 'paint': cmd_paint, 'sheet': cmd_sheet, 'install': cmd_install, 'preview': preview}[a.phase](a)


if __name__ == '__main__':
    main()
