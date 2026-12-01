"""Character-select hero art redrawn with Qwen-Image-Edit-2511 (docs/HD_HUD_TEXTURES.md, 2026-11-27).

The select screen shows each joined player's hero as two 2D textures: a 128 x 256 column (/select#i, x 0..111 used,
HUD y 126..382) over a 128 x 64 base (/select#(i+76), y 62..126). 64 of the 72 columns are heroes: 16 classes x the
four player colours (blue P2, green P4, red P3, yellow P1); 8 are empty backgrounds and stay as they are.

Per hero the column and its base are joined (112 x 320 texels), the current 4x pack image of that pair is redrawn by
Qwen-Image-Edit-2511 with the hero's small select icon (/players/sel/<colour>#<class>) as the second reference so the
face and colours match, the arcade's silver frame and PLAYER header are put back from the pack image (a mask of the
texels that are the same in every column), and the result is split again into the two textures at 8x.

Model: Qwen/Qwen-Image-Edit-2511 (Apache-2.0): official text encoder, VAE and configs; transformer as the Q6_K GGUF (18 GB: fits the 4090 with the VAE; Q8_0 had to stream from RAM at 18 s/step) of
unsloth/Qwen-Image-Edit-2511-GGUF (pinned revisions below). Two phases so the 7B text encoder and the 20B transformer
never share the 24 GB GPU or the RAM:
  python -I tools/textures/hd_select_art.py encode  --out build/selart [--only 52,49]
  python -I tools/textures/hd_select_art.py denoise --out build/selart [--only ...] [--seeds 1,2]
  python -I tools/textures/hd_select_art.py compose --out build/selart --pack hd_hud [--pick build/selart/picks.json]
Venv: torch + diffusers >= 0.36 + gguf (C:/Users/meath/Tools/seedvr2/.venv works), HF_HOME=D:/Arcade/AI/hf_cache.
"""
import argparse, json, os, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
BASE_REPO, BASE_REV = 'Qwen/Qwen-Image-Edit-2511', '6f3ccc0b56e431dc6a0c2b2039706d7d26f22cb9'
GGUF_REPO, GGUF_REV, GGUF_FILE = 'unsloth/Qwen-Image-Edit-2511-GGUF', '52838251db242ddd8e8d0118de36c71006d7c397', 'qwen-image-edit-2511-Q6_K.gguf'

COLOURS = ['blu', 'gre', 'red', 'yel']             # column order inside each class group: P2, P4, P3, P1
PLAYER = {'blu': 2, 'gre': 4, 'red': 3, 'yel': 1}
# class index (icon /players/sel/<colour>#<k>) -> (first column, description). Columns of a class are consecutive.
CLASSES = {
    0: (0, 'female elf archer with a bow'),
    2: (7, 'stocky bearded dwarf warrior raising a huge steel war hammer'),
    3: (11, 'winged falconess warrior woman with a feathered black bird mask, feathered wings and a broad sword'),
    4: (16, 'gargoyle beast with brown fur, a bomb and a long pointed jester-like hat'),
    5: (20, 'jackal-headed egyptian warrior with a striped nemes headdress and a magic glow'),
    6: (24, 'grinning jester with a bomb, harlequin costume and pointed hat'),
    7: (28, 'armoured knight swinging a spiked mace, chainmail and a heraldic shield'),
    9: (32, 'medusa with green scaled skin, writhing snake hair and muscular armoured body'),
    10: (40, 'muscular minotaur with a bull head, white horns and a huge double-bladed axe'),
    11: (44, 'huge green ogre with tusks carrying a giant spiked wooden club'),
    14: (49, 'sorceress with a glowing green magic staff and sparkling magic aura'),
    17: (55, 'tigress warrior woman with orange striped fur, a crossbow and a feathered hat'),
    18: (59, 'unicorn knight in polished silver plate armour with a horse head helmet, horn and heraldic shield'),
    19: (63, 'valkyrie warrior woman with a sword and a round shield'),
    20: (67, 'muscular barbarian warrior with a glowing double-bladed axe'),
    21: (71, 'wizard in long robes casting a glowing magic spell'),
}
# sorceress columns are 49, 50, 51, 52 (column 48 is an empty background)
EMPTY = {4, 5, 6, 15, 48, 53, 54, 75}
USED_W, COL_H, BASE_H = 112, 256, 64
PROMPT = ('Image 1 is the character select artwork of a hero from a 1990s fantasy arcade game: {desc}. Redraw image 1 '
          'as a stunning, highly detailed professional fantasy illustration in the same style: keep exactly the same '
          'character, pose, body proportions, framing, costume, colours, weapon, glows, lighting and background, and keep '
          'the ornate silver frame and the yellow "PLAYER {player}" title unchanged. The face matches the hero in image 2. '
          'Do not add new effects, sparkles, glows or background elements and do not move anything: only refine the '
          'painting with crisp detail, sharp focus, clean edges and rich textures of skin, hair, cloth, fur, leather and '
          'metal, and a beautifully painted detailed face.')
NEGATIVE = 'blurry, soft, smeared, low resolution, jpeg artifacts, noise, deformed anatomy, extra limbs, extra fingers, text changes, watermark, signature, 3d render, photo'
OUT_W, OUT_H = 672, 1920                          # 112:320 at about 1.29 MP (multiples of 32)


def catalog():
    c = json.loads((ROOT / 'build/hdtex_full/catalog.json').read_text(encoding='utf-8'))
    sel, icon = {}, {}
    for r in c:
        for u in r['uses']:
            if u.startswith('/select#'):
                sel[int(u.split('#')[1])] = r['key']
            if u.startswith('/players/sel/') and (r['width'], r['height']) == (32, 32):
                icon[(u.split('/')[3].split('#')[0], int(u.split('#')[1]))] = r['key']
    return sel, icon


def heroes():
    """[(column index, colour, class index, description)] for the 64 hero columns."""
    out = []
    for k, (first, desc) in CLASSES.items():
        for j, cl in enumerate(COLOURS):
            out.append((first + j, cl, k, desc))
    assert len(out) == 64 and not ({i for i, *_ in out} & EMPTY)
    return sorted(out)


def joined(pack, sel, i):
    """The column and its base from the pack as one 112 x 320 texel RGB image at the pack's scale."""
    up = Image.open(Path(pack) / f'{sel[i]}.png').convert('RGB'); lo = Image.open(Path(pack) / f'{sel[i + 76]}.png').convert('RGB')
    s = up.width // 128
    im = Image.new('RGB', (USED_W * s, (COL_H + BASE_H) * s))
    im.paste(up.crop((0, 0, USED_W * s, COL_H * s)), (0, 0)); im.paste(lo.crop((0, 0, USED_W * s, BASE_H * s)), (0, COL_H * s))
    return im, s


def icon_image(pack, icon, cl, k):
    key = icon.get((cl, k)) or icon[('blu', k)]       # two classes use the blue icon for every colour
    p = Path(pack) / f'{key}.png'
    im = Image.open(p if p.exists() else ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGB')
    return im.resize((512, 512), Image.LANCZOS)


def frame_mask(sel, hero_cols):
    """1 where a texel is the arcade frame: equal in every hero column of the same player number (texel scale)."""
    m = None
    for cl in COLOURS:
        cols = [i for i, c, *_ in hero_cols if c == cl]
        a = np.stack([np.concatenate([np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{sel[i]}.png').convert('RGB'), np.float32)[:, :USED_W],
                                      np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{sel[i + 76]}.png').convert('RGB'), np.float32)[:, :USED_W]], 0)
                      for i in cols])
        same = (a.std(0).max(-1) < 4.0).astype(np.float32)
        np.save(ROOT / f'build/selart/frame_{cl}.npy', same)


def load_base(with_transformer):
    import torch
    from huggingface_hub import snapshot_download, hf_hub_download
    from diffusers import QwenImageEditPlusPipeline
    base = snapshot_download(BASE_REPO, revision=BASE_REV, ignore_patterns=['transformer/*.safetensors', 'transformer/*.json.index'])
    if not with_transformer:
        return QwenImageEditPlusPipeline.from_pretrained(base, transformer=None, torch_dtype=torch.bfloat16), base
    from diffusers import QwenImageTransformer2DModel, GGUFQuantizationConfig
    g = hf_hub_download(GGUF_REPO, GGUF_FILE, revision=GGUF_REV)
    tr = QwenImageTransformer2DModel.from_single_file(g, quantization_config=GGUFQuantizationConfig(compute_dtype=torch.bfloat16),
                                                      config=base, subfolder='transformer', torch_dtype=torch.bfloat16)
    pipe = QwenImageEditPlusPipeline.from_pretrained(base, transformer=tr, text_encoder=None, torch_dtype=torch.bfloat16)
    return pipe, base


def cmd_encode(a):
    import torch
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    sel, icon = catalog()
    pipe, _ = load_base(False)
    pipe.enable_sequential_cpu_offload()
    out = Path(a.out); (out / 'embeds').mkdir(parents=True, exist_ok=True); (out / 'inputs').mkdir(exist_ok=True)
    for i, cl, k, desc in heroes():
        if a.only and i not in a.only:
            continue
        f = out / 'embeds' / f'{i}.pt'
        if f.exists():
            continue
        img, _ = joined(a.pack, sel, i); ref = icon_image(a.pack, icon, cl, k)
        img.save(out / 'inputs' / f'{i}_col.png'); ref.save(out / 'inputs' / f'{i}_icon.png')
        conds = []
        for im in (img, ref):
            w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
            conds.append(pipe.image_processor.resize(im, h, w))
        prompt = PROMPT.format(desc=desc, player=PLAYER[cl])
        with torch.no_grad():
            pe, pm = pipe.encode_prompt(image=conds, prompt=prompt, device='cuda')
            ne, nm = pipe.encode_prompt(image=conds, prompt=NEGATIVE, device='cuda')
        torch.save({'pe': pe.cpu(), 'pm': pm.cpu() if pm is not None else None, 'ne': ne.cpu(), 'nm': nm.cpu() if nm is not None else None,
                    'prompt': prompt}, f)
        print('encoded', i, cl, k, flush=True)


def cmd_denoise(a):
    import torch
    pipe, _ = load_base(True)
    pipe.to('cuda')
    out = Path(a.out); (out / 'raw').mkdir(parents=True, exist_ok=True)
    for i, cl, k, desc in heroes():
        if a.only and i not in a.only:
            continue
        e = out / 'embeds' / f'{i}.pt'
        if not e.exists():
            continue
        d = torch.load(e)
        imgs = [Image.open(out / 'inputs' / f'{i}_col.png'), Image.open(out / 'inputs' / f'{i}_icon.png')]
        for seed in a.seeds:
            f = out / 'raw' / f'{i}_s{seed}.png'
            if f.exists():
                continue
            mk = lambda t: None if t is None else t.to('cuda')
            r = pipe(image=imgs, prompt_embeds=mk(d['pe']), prompt_embeds_mask=mk(d['pm']),
                     negative_prompt_embeds=mk(d['ne']), negative_prompt_embeds_mask=mk(d['nm']),
                     true_cfg_scale=a.cfg, num_inference_steps=a.steps, width=OUT_W, height=OUT_H,
                     generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            r.save(f); print('denoised', i, seed, flush=True)


HEADER_FONT = Path('D:/Arcade/AI/upscalers/fonts_fantasy/NewRocker-Regular.ttf')   # SIL OFL; heavy flourished caps like the arcade's
HEADER_YELLOW = (240, 230, 12)


def real_header(rgb8, mine, player, S8=8, layout=None):
    """The PLAYER / number lettering set in a real font (user rule: no blurry upscaled lettering). mine: the arcade
    texels (rows of the column), rgb8: the composed 8x image (uint8, modified copy returned)."""
    import cv2
    from PIL import ImageDraw, ImageFont
    def yellow(t):
        w = t[:44, :USED_W]
        k = (w[..., 0] > 170) & (w[..., 1] > 150) & (w[..., 2] < 110); k[:21] = False
        return k
    # layout from the art-free header (median of the player's columns); paint-out covers this column's ink too
    ink = yellow(layout if layout is not None else mine)
    own = yellow(mine)
    rows = [y for y in range(21, 44) if ink[y, 30:82].any()]
    line1 = [y for y in rows if y <= 30]                       # PLAYER: cap rows 23..30
    line2 = [y for y in rows if 31 <= y <= 41]                 # the number
    if not line1:
        return rgb8
    xs1 = np.where(ink[line1[0]:line1[-1] + 1, 30:82].any(0))[0] + 30
    # paint out the old lettering (and its soft halo) from the composed image
    m = np.zeros(ink.shape, np.uint8); m[21:42, 30:82] = ink[21:42, 30:82]
    m[21:(line2[-1] + 1 if line2 else 31), 30:82] |= own[21:(line2[-1] + 1 if line2 else 31), 30:82]
    m8 = cv2.resize(m * 255, (USED_W * S8, 44 * S8), interpolation=cv2.INTER_NEAREST)
    m8 = cv2.dilate(m8, np.ones((3 * S8 // 2 + 1,) * 2, np.uint8))
    # plus any yellow/orange the redraw painted near the header (smudged copies of the old letters)
    hb = rgb8[21 * S8:(line2[-1] + 1 if line2 else 31) * S8, 26 * S8:86 * S8].astype(np.int32)
    warm = ((hb[..., 0] > 140) & (hb[..., 1] > 80) & (hb[..., 2] < 100) & (hb[..., 0] - hb[..., 2] > 90)).astype(np.uint8) * 255
    m8[21 * S8:21 * S8 + warm.shape[0], 26 * S8:86 * S8] |= cv2.dilate(warm, np.ones((S8 + 1,) * 2, np.uint8))
    out = rgb8.copy()
    top = np.ascontiguousarray(out[:44 * S8])
    out[:44 * S8] = cv2.inpaint(top, m8, 6, cv2.INPAINT_TELEA)
    # set the text at 32x and reduce, centred on the original line boxes, cap heights as the arcade's
    K = 4
    W, H = USED_W * S8 * K, 44 * S8 * K
    lay = Image.new('L', (W, H), 0); d = ImageDraw.Draw(lay)
    def put(text, ys):
        # ink box of the arcade line (texels) -> the font's own ink box scaled to its height, width capped, centred
        xs = np.where(ink[ys[0]:ys[-1] + 1, 30:82].any(0))[0] + 30
        bw, bh = (xs[-1] - xs[0] + 1) * S8 * K, (ys[-1] - ys[0] + 1) * S8 * K
        f = ImageFont.truetype(str(HEADER_FONT), 400)
        x0, y0, x1, y1 = f.getbbox(text)
        size = 400 * bh / (y1 - y0)
        if (x1 - x0) * size / 400 > bw * 1.06:
            size = 400 * bw * 1.06 / (x1 - x0)
        f = ImageFont.truetype(str(HEADER_FONT), max(8, int(size)))
        x0, y0, x1, y1 = f.getbbox(text)
        cx, cy = (xs[0] + xs[-1] + 1) / 2 * S8 * K, (ys[0] + ys[-1] + 1) / 2 * S8 * K
        d.text((cx - (x0 + x1) / 2, cy - (y0 + y1) / 2), text, font=f, fill=255)
    put('PLAYER', line1)
    if line2:
        put(str(player), line2)
    a = np.asarray(lay.resize((USED_W * S8, 44 * S8), Image.LANCZOS), np.float32) / 255.0
    sh = cv2.GaussianBlur(np.roll(np.roll(a, S8 // 2, 0), S8 // 2, 1), (0, 0), S8 * 0.45) * 0.75   # soft drop shadow
    reg = out[:44 * S8].astype(np.float32)
    reg *= (1 - sh)[..., None]
    reg = reg * (1 - a[..., None]) + np.float32(HEADER_YELLOW) * a[..., None]
    out[:44 * S8] = reg.clip(0, 255).astype(np.uint8)
    return out


def cmd_compose(a):
    """raw (picked seed) -> frame restored from the pack image -> 8x column + base PNGs in <out>/final."""
    sel, icon = catalog()
    hs = heroes()
    out = Path(a.out); (out / 'final').mkdir(parents=True, exist_ok=True)
    if not (out / 'frame_blu.npy').exists():
        frame_mask(sel, hs)
    picks = json.loads(Path(a.pick).read_text()) if a.pick else {}
    S8 = 8
    for i, cl, k, desc in hs:
        if a.only and i not in a.only:
            continue
        seed = picks.get(str(i), a.seeds[0])
        rp = Path(a.src.format(i=i, seed=seed)) if a.src else out / 'raw' / f'{i}_s{seed}.png'
        if not rp.exists():
            continue
        W, H = USED_W * S8, (COL_H + BASE_H) * S8
        new = np.asarray(Image.open(rp).convert('RGB').resize((W, H), Image.LANCZOS), np.float32)
        old_img, s = joined(a.pack, sel, i)
        old = np.asarray(old_img.resize((W, H), Image.LANCZOS), np.float32)
        # frame and PLAYER header: texels most hero columns of this player number share, where this column shows
        # them too (art crossing the frame, such as a raised hammer, stays the redraw)
        mine = np.concatenate([np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{sel[j]}.png').convert('RGB'), np.float32)[:, :USED_W]
                               for j in (i, i + 76)], 0)
        same = np.stack([np.concatenate([np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{sel[j]}.png').convert('RGB'), np.float32)[:, :USED_W]
                                         for j in (h, h + 76)], 0) for h, c, *_ in hs if c == cl])
        med = np.median(same, 0)
        shared = (np.abs(same - med).max(-1) < 10).mean(0) >= 0.75      # frame / header: most columns show it
        fm = (shared & (np.abs(mine - med).max(-1) < 10)).astype(np.float32)   # and this column shows it too
        fm = np.asarray(Image.fromarray((fm * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(3)).resize((W, H), Image.BILINEAR)
                        .filter(ImageFilter.GaussianBlur(S8 * 0.6)), np.float32)[..., None] / 255.0
        # Exclude shared purple background in the base, while keeping the
        # highlights and nearby dark pixels that form the silver frame.
        import cv2
        blue = (old[..., 2] - old[..., 0] > 22) & (old[..., 2] - old[..., 1] > 18)
        rgbmax, rgbmin = old.max(-1), old.min(-1)
        metal = ((rgbmax > 95) & ((rgbmax - rgbmin) < 45)).astype(np.uint8)
        metal = cv2.dilate(metal, np.ones((17, 17), np.uint8)) > 0
        blue &= ~metal
        blue[:COL_H * S8] = False
        reject = cv2.GaussianBlur(blue.astype(np.float32), (0, 0), 3.0)[..., None]
        fm *= 1.0 - reject
        res = (new * (1 - fm) + old * fm).clip(0, 255).astype(np.uint8)
        res = real_header(res, mine[:COL_H], PLAYER[cl], S8, layout=med[:COL_H])
        full = Image.fromarray(res)
        for key, y0, h in ((sel[i], 0, COL_H), (sel[i + 76], COL_H, BASE_H)):
            orig = Image.open(ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGBA')
            t = Image.new('RGBA', (128 * S8, h * S8), (0, 0, 0, 0))
            t.paste(full.crop((0, y0 * S8, W, (y0 + h) * S8)), (0, 0))
            # used columns: the redraw, opaque where the arcade texel is; the unused 16 columns keep the pack image
            a8 = np.asarray(orig.getchannel('A').resize((128 * S8, h * S8), Image.NEAREST))
            arr = np.asarray(Image.open(Path(a.pack) / f'{key}.png').convert('RGBA').resize((128 * S8, h * S8), Image.LANCZOS)).copy()
            arr[:, :USED_W * S8, :3] = np.asarray(t)[:, :USED_W * S8, :3]
            arr[:, :USED_W * S8, 3] = a8[:, :USED_W * S8]
            Image.fromarray(arr, 'RGBA').save(out / 'final' / f'{key}.png', optimize=True)
        print('composed', i, seed, flush=True)


# The small select / HUD icons use the approved Hall of Legends / Heroes portraits (hd_hud_portraits.py, SDXL; user
# pick 2026-11-27 over a separate SDXL icon pass): class index -> portrait key, same 8x size (256 x 256).
CLASS_PORTRAIT = {0: '804febfd080fb246', 2: '39482b83e20d8918', 3: '3b61d14be5c14da7', 4: '692945ece279f4d8',
                  5: '8fbbfa385cff1fa0', 6: '75783174433bbb98', 7: 'ca314d363792624b', 9: '41846b4acb7f47d0',
                  10: '4a8eabf932501591', 11: '06d3d8b34d6ec6e2', 14: 'bd33f9518957be8d', 17: 'decba53e972ac9c5',
                  18: '0e88a2ceca41273a', 19: '455323ee0c721678', 20: 'ee77fc2e7f7d8984', 21: '9132d989dc8e1f8b'}


def icons_from_portraits(out_dir, portraits=ROOT / 'build/hdhud/portraits'):
    """Write every select icon (/players/sel/<colour>#<class>) as its class's approved portrait."""
    _, icon = catalog()
    out_dir = Path(out_dir); out_dir.mkdir(parents=True, exist_ok=True)
    n = 0
    for (cl, k), key in icon.items():
        if k in CLASS_PORTRAIT:
            own = Path(portraits) / f'{key}.png'               # a colour variant that is its own character (hd_hud_portraits SELECT_ICONS)
            im = Image.open(own if own.exists() else Path(portraits) / f'{CLASS_PORTRAIT[k]}.png').convert('RGBA')
            assert im.size == (256, 256)
            im.save(out_dir / f'{key}.png', optimize=True); n += 1
    return n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'denoise', 'compose', 'icons'])
    ap.add_argument('--out', default=str(ROOT / 'build/selart'))
    ap.add_argument('--pack', default=str(ROOT / 'hd_hud'))
    ap.add_argument('--only', type=lambda s: {int(x) for x in s.split(',')}, default=None)
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=4.0)
    ap.add_argument('--pick')
    ap.add_argument('--src', help='compose: path template of the redraw, e.g. build/selart/batch1/{i}_st0.75_s{seed}_hires.png')
    a = ap.parse_args()
    if a.phase == 'icons':
        print('icons', icons_from_portraits(ROOT / 'build/hdhud/select_art')); return
    {'encode': cmd_encode, 'denoise': cmd_denoise, 'compose': cmd_compose}[a.phase](a)


if __name__ == '__main__':
    main()
