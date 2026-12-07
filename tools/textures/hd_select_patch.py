"""Patch costume details of approved HD select hero columns without repainting them.

Each listed column's current 8x HD painting (hd_hud/, 896 x 2560 joined) is reduced to the paint size (672 x 1920, the
size it was painted at), edited by Qwen-Image-Edit-2511 with an instruction naming only the costume/hair change taken
from the arcade original, and enlarged again with the same Lanczos step the original took. Only pixels the edit really
changed (blurred colour difference above a threshold, closed and feathered, optionally limited to boxes) replace the
painting; everything else, the arcade frame, PLAYER header, alpha and unused texture margin stay byte-identical.

  <venv python> -I tools/textures/hd_select_patch.py encode  [--only 55,57]
  <venv python> -I tools/textures/hd_select_patch.py denoise --seeds 1,2,3 [--only ...]
  <venv python> -I tools/textures/hd_select_patch.py compose --pick build/selpatch/picks.json   (CPU; writes build/selpatch/out)
  <venv python> -I tools/textures/hd_select_patch.py install                                   (hd_hud/, select_art/, scratch/final/)
"""
import argparse, json, os, shutil, sys
from hashlib import sha256
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_select_art as A                       # noqa: E402

OUT = ROOT / 'build/selpatch'
PW, PH = 672, 1920
S = 8
COLOUR = {'blu': 'royal blue', 'gre': 'emerald green', 'red': 'blood red', 'yel': 'golden yellow'}
KEEP = ('Keep everything else exactly the same: the same pose, face, body shape, weapon, hands, lighting, castle '
        'background, the ornate silver frame and the yellow "PLAYER" title. Realistic, highly detailed fantasy painting.')
TIGRESS = ('Her upper arms, thighs and legs are smooth bare tanned human skin with no stripes. Both forearms are covered '
           'in long, thick, fluffy orange tiger fur like big fur gauntlets from elbow to wrist. Tiger fur also remains on her '
           'head, ears and long tail. Replace her hat with a {c} cloth bandana headscarf knotted at the side '
           'with two long flowing tails. She wears a glossy {c} high-cut leotard, a {c} shoulder pauldron, a brown leather '
           'belt around the hips, {c} cloth loincloth flaps hanging at the hips and {c} ribbons wrapped crossing around her thigh.')
# column -> costume change (from the arcade original of that player). {c} = the player's colour.
EDIT = {
    55: TIGRESS, 56: TIGRESS, 57: TIGRESS, 58: TIGRESS,
    64: ('Give her a huge wild voluminous mane of curly dark brown hair falling past her shoulders, and a golden yellow '
         'mask covering her eyes and upper face. Keep her emerald green bikini top, green bracers and the rest of her outfit.'),
    66: ('Change her outfit: a golden yellow armoured bodice with a golden pleated ruffle collar fanning over her chest, '
         'golden bracers and arm bands, a golden shoulder pauldron, golden armoured greaves on both shins, and a long white '
         'cloth panel with gold trim hanging down the front from her waist. Her arms are bare brown skin.'),
    74: ('Remove the hood and robe top: he wears a tall golden yellow and white striped Egyptian pharaoh nemes headdress (only golden yellow and white stripes, no blue). '
         'He keeps his own face and his long black beard; no false pharaoh beard and no jewellery on his chin. His muscular chest '
         'and abdomen are bare, with a narrow white cloth stripe running vertically down the centre of his chest and abdomen. Golden yellow shoulder pieces and sleeves, a long white and golden yellow '
         'robe skirt hanging from a dark belt with a round silver buckle, and his legs wrapped in horizontal golden yellow '
         'and brown striped leg wraps.'),
    72: ('Remove the hood: he wears an emerald green head wrap with a gold band, a large gold hoop earring and a tall '
         'pointed emerald green cape collar standing up behind his shoulders. His muscular chest is bare, crossed by a dark '
         'brown leather strap with a gold ring. An emerald green long wrap skirt and sash hang from his waist, emerald '
         'green cloth wraps on his forearms.'),
    31: ('Make the pointed tip of his hood white. A golden yellow hooded cloak drapes over both shoulders, and golden '
         'yellow cloth wraps cover his raised arm.'),
    # second stage on build/selpatch/stage/29.png (first stage: bare chest + leather straps, approved by the user)
    29: ('Change only his helmet: a polished steel medieval knight\'s helmet with a rounded dome and a steel visor plate '
         'across his eyes with a narrow horizontal eye slit, over a brown leather coif that frames his face and covers his '
         'neck. Keep his bare chest, leather straps, arms, the emerald green cloak and the round wooden shield unchanged.'),
}


def hero(i):
    return next((cl, k) for j, cl, k, _ in A.heroes() if j == i)


def prompt(i):
    return 'Edit this character select painting. ' + EDIT[i].format(c=COLOUR[hero(i)[0]]) + ' ' + KEEP


def current(i):
    st = OUT / 'stage' / f'{i}.png'                # an approved earlier edit stage replaces the installed painting
    if st.exists():
        return Image.open(st).convert('RGB')
    sel, _ = A.catalog()
    im, s = A.joined(ROOT / 'hd_hud', sel, i)
    assert s == S, s
    return im


def small(i):
    return current(i).resize((PW, PH), Image.LANCZOS)


def cmd_encode(a):
    import torch
    import hd_select_scratch as SC
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    from gpu_lock import gpu_lock
    (OUT / 'emb').mkdir(parents=True, exist_ok=True)
    with gpu_lock():
        p = SC.text_pipe(edit=True)
        for i in a.only or sorted(EDIT):
            im = small(i)
            w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
            cond = [p.image_processor.resize(im, h, w)]
            with torch.inference_mode():
                pe, pm = p.encode_prompt(image=cond, prompt=prompt(i), device='cuda')
                ne, nm = p.encode_prompt(image=cond, prompt=' ', device='cuda')
            torch.save(dict(pe=pe.cpu(), pm=SC._c(pm), ne=ne.cpu(), nm=SC._c(nm), prompt=prompt(i),
                            src=sha256(im.tobytes()).hexdigest()), OUT / 'emb' / f'{i}.pt')
            print('encoded', i, flush=True)


def cmd_denoise(a):
    import torch
    import hd_select_scratch as SC
    from gpu_lock import gpu_lock
    (OUT / 'raw').mkdir(parents=True, exist_ok=True)
    with gpu_lock():
        p = SC.gen_pipe(edit=True)
        for i in a.only or sorted(EDIT):
            im = small(i)
            e = torch.load(OUT / 'emb' / f'{i}.pt')
            if e['prompt'] != prompt(i) or e['src'] != sha256(im.tobytes()).hexdigest():
                raise ValueError(f'stale embedding for column {i}: run encode again')
            for seed in a.seeds:
                f = OUT / 'raw' / f'{i}_s{seed}.png'
                if f.exists():
                    continue
                r = p(image=[im], **SC._embeds(e), width=PW, height=PH, true_cfg_scale=a.cfg, num_inference_steps=a.steps,
                      generator=torch.Generator('cuda').manual_seed(seed)).images[0]
                r.save(f); print('edited', i, seed, flush=True)


def match_colour(old, new):
    """Per-channel gain/offset taking the edit's global colour drift back to the painting (fit where little changed)."""
    import cv2
    bo, bn = cv2.GaussianBlur(old, (0, 0), 6), cv2.GaussianBlur(new, (0, 0), 6)
    d = np.abs(bo - bn).mean(-1)
    sel = d < np.percentile(d, 40)
    out = np.empty_like(new)
    for c in range(3):
        g, o = np.polyfit(bn[..., c][sel], bo[..., c][sel], 1)
        out[..., c] = new[..., c] * g + o
    return np.clip(out, 0, 255)


def change_mask(old, new, frame, boxes=None, thr=22.0):
    """Weight 0..1 at 8x: where the edit really changed the painting (not where it only drifted slightly)."""
    import cv2
    bo, bn = cv2.GaussianBlur(old, (0, 0), 6), cv2.GaussianBlur(new, (0, 0), 6)
    d = np.abs(bo - bn).mean(-1)                    # blurred: regenerated fine texture is not a change
    m = (d > thr).astype(np.uint8)
    m = cv2.morphologyEx(m, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (41, 41)))
    n, lab, st, _ = cv2.connectedComponentsWithStats(m)
    for j in range(1, n):                           # drop specks of drift
        if st[j, cv2.CC_STAT_AREA] < 1500:
            m[lab == j] = 0
    m = cv2.dilate(m, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (17, 17)))
    m[(A.COL_H + A.BASE_H - 12) * S:] = 0; m[:, :5 * S] = 0; m[:, (A.USED_W - 5) * S:] = 0   # silver frame band
    if boxes:
        b = np.zeros_like(m)
        for x0, y0, x1, y1 in boxes:                # texel coordinates of the 112 x 320 joined column
            b[y0 * S:y1 * S, x0 * S:x1 * S] = 1
        m &= b
    w = cv2.GaussianBlur(m.astype(np.float32), (0, 0), 6)
    keep = cv2.resize(frame.astype(np.uint8), (old.shape[1], old.shape[0]), interpolation=cv2.INTER_NEAREST)
    keep = cv2.GaussianBlur(cv2.dilate(keep, np.ones((9, 9), np.uint8)).astype(np.float32), (0, 0), 2)
    return np.clip(w * (1 - keep), 0, 1)


def cmd_compose(a):
    sel, _ = A.catalog()
    picks = json.loads(Path(a.pick).read_text())
    (OUT / 'out').mkdir(parents=True, exist_ok=True)
    for key, v in picks.items():
        i = int(key); v = v if isinstance(v, dict) else {'seed': v}
        cl, _ = hero(i)
        old_img = current(i)
        old = np.asarray(old_img, np.float32)
        new = np.asarray(Image.open(OUT / 'raw' / f"{i}_s{v['seed']}.png").convert('RGB').resize(old_img.size, Image.LANCZOS), np.float32)
        frame = np.load(ROOT / f'build/selart/frame_{cl}.npy') > 0.5
        new = match_colour(old, new)
        w = change_mask(old, new, frame, v.get('boxes'), v.get('thr', 22.0))[..., None]
        res = np.round(old * (1 - w) + new * w).astype(np.uint8)
        res_img = Image.fromarray(res)
        if a.stage:
            (OUT / 'stage').mkdir(exist_ok=True); res_img.save(OUT / 'stage' / f'{i}.png'); print('staged', i); continue
        up = Image.open(ROOT / f'hd_hud/{sel[i]}.png').convert('RGBA'); lo = Image.open(ROOT / f'hd_hud/{sel[i + 76]}.png').convert('RGBA')
        U, B = np.asarray(up).copy(), np.asarray(lo).copy()
        cw = A.USED_W * S
        U[:A.COL_H * S, :cw, :3] = res[:A.COL_H * S]; B[:A.BASE_H * S, :cw, :3] = res[A.COL_H * S:]
        Image.fromarray(U, 'RGBA').save(OUT / 'out' / f'{sel[i]}.png'); Image.fromarray(B, 'RGBA').save(OUT / 'out' / f'{sel[i + 76]}.png')
        Image.fromarray(res).save(OUT / 'out' / f'joined-{i}.png')
        Image.fromarray((w[..., 0] * 255).astype(np.uint8)).save(OUT / 'out' / f'mask-{i}.png')
        print('composed', i, 'seed', v['seed'], 'changed %.1f%%' % (100 * (w > 0.5).mean()), flush=True)


def cmd_install(a):
    sel, _ = A.catalog()
    n = 0
    for f in (OUT / 'out').glob('*.png'):
        if f.name.startswith(('joined-', 'mask-')):
            continue
        for d in ('hd_hud', 'build/hdhud/select_art', 'build/selart/scratch/final'):
            shutil.copyfile(f, ROOT / d / f.name)
        n += 1
    print('installed', n)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'denoise', 'compose', 'install'])
    ap.add_argument('--only', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1, 2])
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=4.0)
    ap.add_argument('--pick', default=str(OUT / 'picks.json'))
    ap.add_argument('--stage', action='store_true', help='compose into build/selpatch/stage/ as the base of a further edit')
    a = ap.parse_args()
    {'encode': cmd_encode, 'denoise': cmd_denoise, 'compose': cmd_compose, 'install': cmd_install}[a.phase](a)
