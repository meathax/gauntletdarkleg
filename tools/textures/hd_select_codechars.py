"""HD select-screen column art for the arcade's passport code characters (portraits_base/code_characters), 2026-12-01.

Same model and frame handling as hd_select_art.py (Qwen-Image-Edit-2511 Q6_K GGUF, two phases so the text encoder and
the transformer never share the GPU), but the hero is painted fresh from an in-game render instead of redrawn:
  image 1 = the empty P1 column (column 75: silver frame, PLAYER 1, night sky and castle) at the pack's 8x scale with
            the character's in-game model render (portraits_base, gdl_select3d_tool --skin) placed where the heroes stand,
  image 2 = a finished P1 hero column as the style reference (column 70, Warrior),
  image 3 = the model render alone (costume reference).
  The model repaints image 1 (as hd_select_art redraws the arcade columns); asking it to paint the hero into an empty
  panel instead pasted the low-poly render unchanged (2026-12-01, seed 1).
  python -I tools/textures/hd_select_codechars.py encode  --out build/selart_new --only sum
  python -I tools/textures/hd_select_codechars.py denoise --out build/selart_new --only sum --seeds 1,2,3,4
  python -I tools/textures/hd_select_codechars.py sdxl    --only sum --seeds 1,2,3,4 [--strengths 0.75]  (RealVisXL, used)
  python -I tools/textures/hd_select_codechars.py compose --only sum --pick sdxl_st0.75_s2
  <seedvr2 venv python> tools/textures/hd_select_codechars.py pack   (final/<id>_pN.png of every player -> hd_hud/
            columns, select icons from the head crop (BiRefNet, CPU) + codechars.txt; runtime/code_char_art)
Venv: C:/Users/meath/Tools/seedvr2/.venv (torch, diffusers >= 0.36, gguf); HF_HOME=D:/Arcade/AI/hf_cache.
"""
import argparse, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).parent))
import hd_select_art as A                     # noqa: E402
from gpu_lock import gpu_lock                 # noqa: E402

BG_COL, STYLE_COL, PLAYER = 75, 70, 1
GPU_CAP = float(__import__('os').environ.get('GDL_GPU_CAP', '1.0'))   # share of VRAM and GPU time this tool may use (e.g. 0.75 to leave room)


def gpu_place(pipe):
    """Put the denoise pipeline on the GPU within GPU_CAP of VRAM (transformer blocks streamed from RAM when capped)."""
    import torch
    if GPU_CAP >= 0.95:
        return pipe.to('cuda')
    torch.cuda.set_per_process_memory_fraction(GPU_CAP)
    pipe.transformer.enable_group_offload(onload_device=torch.device('cuda'), offload_device=torch.device('cpu'),
                                          offload_type='block_level', num_blocks_per_group=4, use_stream=True)
    pipe.vae.to('cuda')
    return pipe


def duty_cycle():
    """Step callback that idles the GPU so this tool averages GPU_CAP of its time."""
    import time, torch
    last = [time.perf_counter()]
    def cb(pipe, i, t, kw):
        torch.cuda.synchronize(); busy = time.perf_counter() - last[0]
        time.sleep(busy * (1 - GPU_CAP) / GPU_CAP); last[0] = time.perf_counter()
        return kw
    return cb
REF_DIR = ROOT / 'portraits_base/code_characters'
# dir -> (render file glob, appearance that must match the render, archetype pose)
CHARS = {
    'sum': ('*-sum.png',
            'an old wizard with a long white beard, small round spectacles and a kindly lined face; a tall pointed '
            'yellow wizard hat with a wide brim and an orange band; long flowing bright yellow robes with orange '
            'flame-like streaks, a wide orange sash and orange spiked shoulder collar points; holding a tall wooden '
            'staff whose top spreads into carved wooden wings around a glowing blue crystal',
            'standing tall and calm, staff planted beside him, his free hand raised holding a crackling blue magic orb'),
    'gei': ('*-gei.png',
            'the Ice General, a massive broad-shouldered giant with pale lavender-violet muscular bare skin, a carved tan stone '
            'mask-like helm covering his face with glowing red eyes, a riveted gold-bronze breastplate and shoulder armour, heavy '
            'bronze bracers, a wide gold-trimmed belt, a ragged teal-blue loincloth and thick sandy-tan fur boots; an enormous '
            'rectangular frosted ice-white warhammer',
            'standing broad and imposing, the ice warhammer rested over his right shoulder, his other fist clenched at his side, '
            'his whole body visible from head to boots'),
    'get': ('*-get.png',
            'the Town General, Death: a gaunt undead reaper with chalk-white skin and a blood-smeared white skull face with red '
            'eye sockets, under a pointed bright cyan-turquoise hood; a long mane of straight cyan-turquoise hair-like shroud strands '
            'falls from the hood down the front of his body to his ankles; a ragged layered cyan-turquoise feathered shoulder cape; '
            'bare chalk-white bony chest and arms smeared with fresh red blood, white bony hands; a short golden-yellow waist wrap '
            'and baggy puffed golden-yellow harem trousers gathered below the knees, stained with red blood; white bony shins with '
            'bloody red knees and ankles; pointed white bone feet. A tall plain brown wooden scythe pole held upright in his right '
            'hand, its long curved white steel blade at the top pointing outward, splashed with red blood',
            'standing upright, the scythe pole held vertically in his right hand beside him with the blade above his head, his left '
            'bony hand held in front of his chest, his whole body visible from head to feet'),
    'gep': ('*-gep.png',
            'the Sky General, a reptilian cobra-man warlock: a lime-green scaly serpent face with narrow glowing red eyes, a flared '
            'dark-green cobra hood rim framing his head, and a long thin green tongue-like tendril hanging from his chin down over '
            'his chest; bare bright lime-green muscular upper arms; heavy dark grey stone-like gauntlets covering his forearms and '
            'hands; a sleeveless black tunic with three short horizontal gold bars on his right breast and a square gold glyph on '
            'his left breast; a long black robe skirt split at the front with a tan khaki cloth panel on one side; mottled dark grey '
            'leggings and boots. A tall staff with a green upper shaft and brown lower shaft, topped with a large glowing golden-yellow '
            'skull-shaped orb',
            'standing upright, gripping the golden skull staff vertically in his right hand beside him, his left gauntleted hand '
            'held out low at his side, his whole body visible from head to boots'),
}
# the remaining code characters and Pojo (render file, description, pose), tools/textures/codechar_prompts.json
import json as _json                          # noqa: E402
for _k, _v in _json.loads((Path(__file__).with_name('codechar_prompts.json')).read_text(encoding='utf-8')).items():
    CHARS.setdefault(_k, (_v['render'], _v['desc'], _v['pose']))
# --panel: image 1 = the empty P1 panel (nothing pasted), image 2 = an approved code-character panel, image 3 = render
PANEL_STYLE = ROOT / 'build/selart_new/raw/geb_p1.png'
PANEL_PROMPT = ('Image 1 is an empty character-select panel from a dark fantasy arcade game: an ornate gothic silver frame '
                'with the yellow "PLAYER 1" title, a dark purple night sky, a stone castle wall and rocky ground. Image 2 is '
                'a finished panel showing a hero in the target art style. Image 3 is a crude low-polygon 3D game model that '
                'shows only the costume and colours of the new hero: {desc}. Paint this hero into image 1 as a real, fully '
                'painted character in exactly the style of image 2: an ultra-detailed, realistic gothic dark fantasy '
                'painting with lifelike anatomy, a detailed face, real materials (skin, cloth with folds, leather, metal, '
                'wood), dramatic purple moonlight and a soft rim light. Full-body framing like image 2: the head just below '
                'the PLAYER 1 title, the feet on the rocky ground above the bottom silver filigree, facing the viewer, {pose}. '
                'The costume colours and design must match image 3, but do not copy its polygons: no 3D render look. '
                'Keep the silver frame, the PLAYER 1 title, the night sky and the castle unchanged.')
PROMPT = ('Image 1 is a character-select panel from a dark fantasy arcade game: an ornate gothic silver frame with the '
          'yellow "PLAYER 1" title over a dark purple night sky and a stone castle, with a crude low-polygon 3D game '
          'model of a hero standing in it: {desc}. Image 2 is a finished panel of another hero in the target art style. '
          'Redraw image 1 as a stunning, highly detailed, realistic dark fantasy gothic painting in exactly the style, '
          'lighting and rendering quality of image 2: turn the low-polygon model into a real, fully painted character '
          'with lifelike anatomy, a detailed expressive face, realistic flowing cloth with folds, fine textures of skin, '
          'hair, fabric, leather and wood, and dramatic purple moonlight with a soft rim light. Keep the same character, '
          'full-body framing and position: he faces the viewer and looks straight at the camera, {pose}. His costume, '
          'colours, face, hair, beard, headwear and weapon must match image 3 exactly. Keep the silver frame, the '
          'PLAYER 1 title, the night sky and the castle unchanged.')
NEGATIVE = ('blurry, soft, low resolution, jpeg artifacts, deformed anatomy, extra limbs, extra fingers, cropped head, '
            'cropped feet, text changes, watermark, signature, 3d render, low poly, plastic, cartoon, anime, photo, '
            'different costume, different colours')


def inputs(only, panel=False):
    sel, _ = A.catalog()
    bg, _ = A.joined(ROOT / 'hd_hud', sel, BG_COL)
    style, _ = A.joined(ROOT / 'hd_hud', sel, STYLE_COL)
    if panel:
        style = Image.open(PANEL_STYLE).convert('RGB')
    for d, (pat, desc, pose) in CHARS.items():
        if only and d not in only:
            continue
        rf = sorted(REF_DIR.glob(pat))[0]
        r = Image.open(rf).convert('RGBA')
        ref = r.copy(); ref.thumbnail((900, 1500), Image.LANCZOS)
        rb = Image.new('RGBA', (1024, 1536), (110, 110, 118, 255))
        rb.alpha_composite(ref, ((1024 - ref.width) // 2, (1536 - ref.height) // 2))
        # where the P1 heroes stand: feet at y 2380 of 2560, up to 1750 tall, at most 820 wide, centred
        k = min(1750 / r.height, 820 / r.width)
        m = r.resize((round(r.width * k), round(r.height * k)), Image.LANCZOS)
        canvas = bg.convert('RGBA'); canvas.alpha_composite(m, ((canvas.width - m.width) // 2, 2380 - m.height))
        mask = Image.new('L', canvas.size, 0); mask.paste(m.getchannel('A'), ((canvas.width - m.width) // 2, 2380 - m.height))
        if panel:
            canvas, mask = bg.convert('RGBA'), Image.new('L', canvas.size, 255)
        yield d, desc, pose, canvas.convert('RGB'), style, rb.convert('RGB'), mask


def cmd_encode(a):
    import torch
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    out = Path(a.out); (out / 'embeds').mkdir(parents=True, exist_ok=True); (out / 'inputs').mkdir(exist_ok=True)
    with gpu_lock():
        pipe, _ = A.load_base(False)
        pipe.enable_sequential_cpu_offload()
        for d, desc, pose, canvas, style, ref, mask in inputs(a.only, a.panel):
            for n, im in (('canvas', canvas), ('style', style), ('ref', ref), ('mask', mask)):
                im.save(out / 'inputs' / f'{d}_{n}.png')
            conds = []
            for im in (canvas, style, ref):
                w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
                conds.append(pipe.image_processor.resize(im, h, w))
            prompt = (PANEL_PROMPT if a.panel else PROMPT).format(desc=desc, pose=pose)
            with torch.no_grad():
                pe, pm = pipe.encode_prompt(image=conds, prompt=prompt, device='cuda')
                ne, nm = pipe.encode_prompt(image=conds, prompt=NEGATIVE, device='cuda')
            torch.save({'pe': pe.cpu(), 'pm': None if pm is None else pm.cpu(), 'ne': ne.cpu(),
                        'nm': None if nm is None else nm.cpu(), 'prompt': prompt}, out / 'embeds' / f'{d}.pt')
            print('encoded', d, flush=True)


def cmd_denoise(a):
    import torch
    out = Path(a.out); (out / 'raw').mkdir(parents=True, exist_ok=True)
    with gpu_lock():
        pipe, _ = A.load_base(True)
        gpu_place(pipe)
        for d in CHARS:
            if a.only and d not in a.only:
                continue
            e = torch.load(out / 'embeds' / f'{d}.pt')
            imgs = [Image.open(out / 'inputs' / f'{d}_{n}.png') for n in ('canvas', 'style', 'ref')]
            mk = lambda t: None if t is None else t.to('cuda')
            for seed in a.seeds:
                f = out / 'raw' / f'{d}_{a.tag}s{seed}.png'
                if f.exists():
                    continue
                r = pipe(image=imgs, prompt_embeds=mk(e['pe']), prompt_embeds_mask=mk(e['pm']),
                         negative_prompt_embeds=mk(e['ne']), negative_prompt_embeds_mask=mk(e['nm']),
                         true_cfg_scale=a.cfg, num_inference_steps=a.steps, width=A.OUT_W, height=A.OUT_H,
                         callback_on_step_end=duty_cycle(),
                         generator=torch.Generator('cuda').manual_seed(seed)).images[0]
                r.save(f); print('denoised', d, seed, flush=True)


SDXL_PROMPT = ('photorealistic cinematic full body photo of {desc}, high fantasy costume, realistic skin, detailed face, '
               'real hair, fabric, leather and metal, facing the viewer and looking at the camera, {pose}, dark gothic '
               'castle at night behind, moody purple moonlight, dramatic rim lighting, sharp focus, highly detailed')


def cmd_sdxl(a):
    """RealVisXL V5 + ControlNet-Union (Canny 3 + Tile 6) img2img of the canvas, then the 8x hires pass, as
    hd_select_sdxl.py made the current select art. Output raw/<dir>_sdxl_st<strength>_s<seed>.png (896 x 2560)."""
    import torch, cv2
    import hd_select_sdxl as S
    out = Path(a.out); (out / 'raw').mkdir(parents=True, exist_ok=True); (out / 'inputs').mkdir(exist_ok=True)
    with gpu_lock():
        pipe = S.pipe_load()
        for d, desc, pose, canvas, style, ref, mask in inputs(a.only):
            canvas.save(out / 'inputs' / f'{d}_canvas.png'); mask.save(out / 'inputs' / f'{d}_mask.png')
            neg = S.NEG + ', glowing eyes, empty eyes, low poly, polygonal, flat shading'
            prompt = SDXL_PROMPT.format(desc=desc, pose=pose)
            src = canvas.resize(S.RES, Image.LANCZOS)
            for st in a.strengths:
                for seed in a.seeds:
                    f = out / 'raw' / f'{d}_sdxl_st{st}_s{seed}.png'
                    if f.exists():
                        continue
                    g = torch.Generator('cuda')
                    r = pipe(prompt=prompt, negative_prompt=neg, image=src, control_image=[S.canny(src), src],
                             control_mode=[3, 6], controlnet_conditioning_scale=[a.canny, a.tile], strength=st,
                             num_inference_steps=a.steps, guidance_scale=a.cfg_sdxl, width=S.RES[0], height=S.RES[1],
                             generator=g.manual_seed(seed)).images[0]
                    big = r.resize(S.HIRES, Image.LANCZOS)
                    r = pipe(prompt=prompt, negative_prompt=neg, image=big, control_image=[S.canny(big), big],
                             control_mode=[3, 6], controlnet_conditioning_scale=[0.5, 0.6], strength=0.3,
                             num_inference_steps=a.steps, guidance_scale=a.cfg_sdxl, width=S.HIRES[0], height=S.HIRES[1],
                             generator=g.manual_seed(seed)).images[0]
                    r.save(f); print('sdxl', d, st, seed, flush=True)


def cmd_compose(a):
    """The picked seed at 8x with the arcade frame and PLAYER 1 header restored from column 75 (as hd_select_art)."""
    from PIL import ImageFilter
    out = Path(a.out); (out / 'final').mkdir(parents=True, exist_ok=True)
    sel, _ = A.catalog()
    hs = A.heroes()
    S8 = 8; W, H = A.USED_W * S8, (A.COL_H + A.BASE_H) * S8
    hero_p1 = [h for h, c, *_ in hs if c == 'yel']
    def texels(j):
        return np.concatenate([np.asarray(Image.open(ROOT / f'build/hdtex_full/originals/{sel[k]}.png').convert('RGB'), np.float32)[:, :A.USED_W]
                               for k in (j, j + 76)], 0)
    same = np.stack([texels(h) for h in hero_p1]); med = np.median(same, 0)
    shared = (np.abs(same - med).max(-1) < 10).mean(0) >= 0.75
    bgt = texels(BG_COL)
    fm = (shared & (np.abs(bgt - med).max(-1) < 10)).astype(np.float32)
    fm = np.asarray(Image.fromarray((fm * 255).astype(np.uint8)).filter(ImageFilter.MinFilter(3)).resize((W, H), Image.BILINEAR)
                    .filter(ImageFilter.GaussianBlur(S8 * 0.6)), np.float32)[..., None] / 255.0
    bg_img, _ = A.joined(ROOT / 'hd_hud', sel, BG_COL)
    old = np.asarray(bg_img.resize((W, H), Image.LANCZOS), np.float32)
    for d in CHARS:
        if a.only and d not in a.only:
            continue
        new = np.asarray(Image.open(out / 'raw' / f'{d}_{a.pick}.png').convert('RGB').resize((W, H), Image.LANCZOS), np.float32)
        import cv2
        cm = np.asarray(Image.open(out / 'inputs' / f'{d}_mask.png').resize((W, H), Image.BILINEAR), np.float32) / 255.0
        cm = cv2.GaussianBlur(cv2.dilate(cm, np.ones((a.grow * 2 + 1,) * 2, np.uint8)), (0, 0), a.grow * 0.6)[..., None]
        new = new * cm + old * (1 - cm)             # the background stays the untouched column 75 (castle lines up)
        res = (new * (1 - fm) + old * fm).clip(0, 255).astype(np.uint8)
        res = A.real_header(res, bgt[:A.COL_H], PLAYER, S8, layout=med[:A.COL_H])
        Image.fromarray(res).save(out / 'final' / f'{d}_p1_{a.pick}.png', optimize=True)
        print('composed', d, a.pick, flush=True)


def cmd_touchup(a):
    """Repaint one finished panel with an instruction (Qwen-Edit-2511, one image) and keep only rows >= --y0 (896x2560
    units, feathered) of the result, then restore the frame/header from column 75. --stage enc then --stage gen."""
    import torch
    out = Path(a.out); (out / 'touchup').mkdir(parents=True, exist_ok=True)
    src = Image.open(a.src).convert('RGB'); name = Path(a.src).stem
    emb = out / 'touchup' / f'{name}.pt'
    with gpu_lock():
        if a.stage == 'enc':
            from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
            pipe, _ = A.load_base(False); pipe.enable_sequential_cpu_offload()
            w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, src.width / src.height)
            c = [pipe.image_processor.resize(src, h, w)]
            with torch.no_grad():
                pe, pm = pipe.encode_prompt(image=c, prompt=a.prompt, device='cuda')
                ne, nm = pipe.encode_prompt(image=c, prompt=NEGATIVE, device='cuda')
            torch.save({'pe': pe.cpu(), 'pm': None if pm is None else pm.cpu(), 'ne': ne.cpu(),
                        'nm': None if nm is None else nm.cpu(), 'prompt': a.prompt}, emb)
            print('encoded', name, flush=True); return
        pipe, _ = A.load_base(True); gpu_place(pipe)
        e = torch.load(emb); mk = lambda t: None if t is None else t.to('cuda')
        for seed in a.seeds:
            if (out / 'touchup' / f'{name}_s{seed}.png').exists():
                continue
            r = pipe(callback_on_step_end=duty_cycle(), image=[src], prompt_embeds=mk(e['pe']), prompt_embeds_mask=mk(e['pm']),
                     negative_prompt_embeds=mk(e['ne']), negative_prompt_embeds_mask=mk(e['nm']), true_cfg_scale=a.cfg,
                     num_inference_steps=a.steps, width=A.OUT_W, height=A.OUT_H,
                     generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            r.save(out / 'touchup' / f'{name}_raw_s{seed}.png')
            new = np.asarray(r.resize(src.size, Image.LANCZOS), np.float32); old = np.asarray(src, np.float32)
            y = np.arange(src.height, dtype=np.float32)[:, None, None]
            m = np.clip((y - a.y0) / a.feather, 0, 1)
            Image.fromarray((new * m + old * (1 - m)).clip(0, 255).astype(np.uint8)).save(out / 'touchup' / f'{name}_s{seed}.png')
            print('touchup', name, seed, flush=True)


# pack: base class of a code character -> class index of hd_select_art.CLASSES (its select columns)
BASE_CLASS = {'war': 20, 'val': 19, 'wiz': 21, 'dwf': 2, 'kni': 7, 'jes': 6}


def pack_key(name):
    """16-hex pack key of a code-character texture (FNV-1a 64 of a readable name; never an arcade content key)."""
    h = 14695981039346656037
    for c in name.encode('ascii'):
        h = ((h ^ c) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return f'{h:016x}'


def code_index():
    """portraits_base/code_characters/index.csv -> {model dir: (name, base class)} in table order (Pojo has no row)."""
    import csv
    with open(REF_DIR / 'index.csv', encoding='utf-8', newline='') as f:
        return {r['model_dir'].rsplit('/', 1)[1]: (r['name'], r['base_class']) for r in csv.DictReader(f)}


_SEG = None


def figure_mask(img):
    """Foreground (hero) mask of a painted column, 0..255 at the image size: BiRefNet (ZhengPeng7/BiRefNet from the local
    HF cache) on the CPU only, so it never competes with a GPU batch. Needs the seedvr2 venv (torch, transformers)."""
    global _SEG
    import os
    os.environ['CUDA_VISIBLE_DEVICES'] = ''
    import torch
    from transformers import AutoModelForImageSegmentation
    if _SEG is None:
        snap = sorted(Path(os.environ.get('HF_HOME', 'D:/Arcade/AI/hf_cache')).glob('hub/models--ZhengPeng7--BiRefNet/snapshots/*'))[-1]
        _SEG = AutoModelForImageSegmentation.from_pretrained(str(snap), trust_remote_code=True).eval().float()
        torch.set_num_threads(max(1, (os.cpu_count() or 2) // 2))
    x = np.asarray(img.convert('RGB').resize((1024, 1024), Image.BICUBIC), np.float32) / 255.0
    x = (torch.from_numpy(x).permute(2, 0, 1) - torch.tensor([.485, .456, .406])[:, None, None]) / torch.tensor([.229, .224, .225])[:, None, None]
    with torch.no_grad():
        p = _SEG(x[None])[-1].sigmoid()[0, 0].numpy()
    return Image.fromarray((p * 255).astype(np.uint8)).resize(img.size, Image.BILINEAR)


def head_box(mask):
    """[x0, y0, side] square around the hero's head in a column mask: the body axis is the median column of the hips;
    the shoulders are the first row from the top where a band of +-10% of the figure height around it stays at least
    90% filled for 6% of the height (a hat brim or a raised weapon is thinner); the head is the square of 19% of the
    height ending just below them, centred on the run of the mask through the axis (a weapon beside it is skipped)."""
    m = np.asarray(mask) > 127
    W = m.shape[1]
    rows = np.nonzero(m.any(1))[0]
    top, H = int(rows[0]), int(rows[-1] - rows[0])
    hip = m[top + int(0.55 * H): top + int(0.8 * H)]
    cx = int(np.median(np.nonzero(hip)[1]))
    hw = int(0.10 * H)
    fill = m[:, max(0, cx - hw): cx + hw].mean(1)
    run, S = int(0.06 * H), top + int(0.2 * H)
    for y in range(top, top + int(0.5 * H)):
        if (fill[y:y + run] >= 0.9).all():
            S = y
            break
    side = int(0.19 * H)
    centres = []
    for y in range(max(top, S - side), S):
        r = m[y]
        if not r[cx]:
            continue
        a0 = b0 = cx
        while a0 > 0 and r[a0 - 1]:
            a0 -= 1
        while b0 < W - 1 and r[b0 + 1]:
            b0 += 1
        if b0 - a0 < 2 * hw:
            centres.append((a0 + b0) / 2)
    hx = int(np.median(centres)) if centres else cx
    y0 = S + int(0.03 * H) - side
    return [int(min(max(0, hx - side // 2), W - side)), int(max(0, y0)), side]


# Select icon framing (2026-12-02): every code character's head, measured by eye on its P1 painting (896 x 2560, the
# same painting for every player): (top of the head including hair, hood, helmet or crest; chin or jaw; head centre x).
# icon_box frames each the same way: the head fills ICON_HEAD of the square with ICON_HEADROOM above it, centred.
# head_box (figure-height square anchored to the shoulders) cut tall crests and hats (Rat, Cap Head, Punk) and left
# small heads low under a large empty top (Cheerleader); a mask-based head-top search was tried and failed on hats,
# raised weapons and hoods. Very tall headgear is measured from where it starts to matter: Sumner from just above the hat's brim
# (the whole cone would shrink his face to a fifth of the icon). A repainted character needs its row measured again
# (contact sheet: tools/textures/select_icon_sheet.py).
ICON_HEADROOM, ICON_HEAD = 0.11, 0.74
ICON_TOP_MIN = 330          # below the painting's "PLAYER n" header (its digit reaches y ~320)
# A 4th value overrides ICON_HEAD for the big-headed stick figures (Cap Head, Punk): their whole head is 650-750 px,
# framed at 0.74 the icon showed the panel's frame and header and a small face; Punk is measured from the middle of
# the mohawk.
ICON_HEADS = {
    'arv': (360, 640, 450), 'cel': (380, 640, 444), 'css': (366, 650, 440), 'dib': (374, 660, 460),
    'ga2': (400, 640, 450), 'gam': (414, 690, 434), 'geb': (346, 760, 450), 'gec': (360, 830, 460),
    'ged': (370, 790, 460), 'gei': (505, 820, 480), 'gem': (400, 740, 454), 'gep': (350, 680, 490),
    'get': (620, 900, 486), 'kjh': (340, 985, 474, 0.9), 'nin': (360, 660, 454), 'nud': (486, 740, 490),
    'pnk': (480, 1100, 474, 0.86), 'rat': (350, 834, 460), 'riz': (346, 650, 460), 'sch': (366, 660, 454),
    'sjb': (374, 650, 454), 'snm': (740, 960, 460), 'stg': (350, 620, 454), 'stk': (360, 790, 486),
    'sum': (520, 770, 410), 'wtr': (426, 660, 454),
}


def icon_box(d, size=(896, 2560)):
    """[x0, y0, side] of character d's select icon crop from ICON_HEADS, or None when the character has no row."""
    if d not in ICON_HEADS:
        return None
    top, chin, cx, share = (ICON_HEADS[d] + (ICON_HEAD,))[:4]
    W, H = size
    side = min(int(round((chin - top) / share)), W, H)
    y0 = max(ICON_TOP_MIN, int(round(top - ICON_HEADROOM * side)))
    return [int(min(max(0, cx - side // 2), W - side)), int(min(max(0, y0), H - side)), side]


def heads(out, finals):
    """Head box per character (one per painting: every player's column shows the same hero), cached in
    <out>/code_heads.json by the painting's size and mtime; an entry with "manual": true is never recomputed."""
    import json
    path = Path(out) / 'code_heads.json'
    cache = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}
    for d, srcs in finals.items():
        src = srcs[0]
        stamp = f'{src.name} {src.stat().st_size} {int(src.stat().st_mtime)}'
        e = cache.get(d, {})
        if e.get('manual') or e.get('stamp') == stamp:
            continue
        cache[d] = {'stamp': stamp, 'box': head_box(figure_mask(Image.open(src)))}
        print(f'head {d}: {cache[d]["box"]} ({src.name})', flush=True)
    path.write_text(json.dumps(cache, indent=1, sort_keys=True), encoding='utf-8')
    return {d: cache[d]['box'] for d in finals}


def icon_inner(orig):
    """Texel box (x0, y0, x1, y1) inside an arcade select icon's black frame ring: the visible (alpha) box, shrunk by
    one texel on each edge whose line is at least 80% dark (/players/sel/*: visible 28 x 29 texels, a 1-texel ring)."""
    o = np.asarray(orig.convert('RGBA')).astype(int)
    ys, xs = np.nonzero(o[..., 3] > 0)
    x0, y0, x1, y1 = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
    dark = o[..., :3].max(-1) < 24
    if dark[y0, x0:x1].mean() >= 0.8: y0 += 1
    if dark[y1 - 1, x0:x1].mean() >= 0.8: y1 -= 1
    if dark[y0:y1, x0].mean() >= 0.8: x0 += 1
    if dark[y0:y1, x1 - 1].mean() >= 0.8: x1 -= 1
    return int(x0), int(y0), int(x1), int(y1)


def cmd_pack(a):
    """Code-character art -> the HUD pack (a.pack, default hd_hud/) for EVERY player: each <out>/final/<id>_p<N>.png
    (896x2560, hd_codechar_variants.py; the same painting for every player, player N's frame and header) is split as
    hd_select_art compose into player N's 8x select column (1024x2048) and base (1024x512) of the base class (arcade
    alpha, unused right 128 px from the pack image), and the painting's head crop fills player N's small select icon
    /players/sel/<colour>#<class> inside the icon's frame ring (256x256). Everything goes under its own pack key, plus
    codechars.txt ("<dir> <player> <arcade key> <pack key> <colm|base|icon>") that runtime/code_char_art reads.
    Characters or players without a painting are skipped (the game keeps the base class art). CPU only; rerunnable:
    every run replaces the set (with --only, the other characters' rows are kept), so run it again when art lands."""
    sel, icon = A.catalog()
    pack, out = Path(a.pack), Path(a.out)
    S8 = 8
    index = code_index()
    finals = {}
    for d in index:
        if a.only and d not in a.only:
            continue
        got = [g for g in (out / 'final' / f'{d}_p{p}.png' for p in (1, 2, 3, 4)) if g.is_file()]
        if got:
            finals[d] = got
    boxes = heads(out, finals)
    old = pack / 'codechars.txt'
    old_lines = [l for l in old.read_text(encoding='ascii').splitlines() if len(l.split()) >= 4] if old.exists() else []
    keep = [l for l in old_lines if a.only and l.split()[0] not in a.only]
    stale = {l.split()[3] for l in old_lines}
    rows, made = list(keep), {l.split()[3] for l in keep}
    colour_of = {v: k for k, v in A.PLAYER.items()}
    for d, srcs in finals.items():
        name, base = index[d]
        if base not in BASE_CLASS:
            print(f'skip {d}: no select columns for class {base}', flush=True)
            continue
        k = BASE_CLASS[base]
        x, y, side = icon_box(d, Image.open(srcs[0]).size) or boxes[d]
        for src in srcs:
            p = int(src.stem.rsplit('_p', 1)[1])
            colour = colour_of[p]
            col = A.CLASSES[k][0] + A.COLOURS.index(colour)
            full = Image.open(src).convert('RGB')
            assert full.size == (A.USED_W * S8, (A.COL_H + A.BASE_H) * S8), (src, full.size)
            for part, key, y0, h in (('colm', sel[col], 0, A.COL_H), ('base', sel[col + 76], A.COL_H, A.BASE_H)):
                orig = Image.open(ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGBA')
                arr = np.asarray(Image.open(pack / f'{key}.png').convert('RGBA').resize((128 * S8, h * S8), Image.LANCZOS)).copy()
                arr[:, :A.USED_W * S8, :3] = np.asarray(full.crop((0, y0 * S8, A.USED_W * S8, (y0 + h) * S8)))
                arr[:, :A.USED_W * S8, 3] = np.asarray(orig.getchannel('A').resize((128 * S8, h * S8), Image.NEAREST))[:, :A.USED_W * S8]
                alias = pack_key(f'codechar/{d}/p{p}/{part}')
                Image.fromarray(arr, 'RGBA').save(pack / f'{alias}.png', optimize=True)
                rows.append(f'{d} {p} {key} {alias} {part}')
                made.add(alias)
            key = icon.get((colour, k)) or icon[('blu', k)]
            orig = Image.open(ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGBA')
            frame = pack / f'{key}.png'
            ic = Image.open(frame).convert('RGBA') if frame.exists() else orig.resize((32 * S8, 32 * S8), Image.NEAREST)
            sc = ic.width // orig.width
            x0, y0, x1, y1 = (v * sc for v in icon_inner(orig))
            w, h = x1 - x0, y1 - y0                                # the crop keeps the inner box's aspect around the head
            ch = round(side * h / w)
            cy = max(0, min(full.height - ch, y + (side - ch) // 2))
            face = full.crop((x, cy, x + side, cy + ch)).resize((w, h), Image.LANCZOS).convert('RGBA')
            res = ic.copy()
            res.paste(face, (x0, y0))
            res.putalpha(ic.getchannel('A'))
            alias = pack_key(f'codechar/{d}/p{p}/icon')
            res.save(pack / f'{alias}.png', optimize=True)
            rows.append(f'{d} {p} {key} {alias} icon')
            made.add(alias)
            print(f'packed {d} ({name}) P{p}: column {col}, icon {key}', flush=True)
    for k in stale - made:
        (pack / f'{k}.png').unlink(missing_ok=True)
    lines = [l for l in (pack / 'index.txt').read_text(encoding='ascii').splitlines() if l.split()[:1] and l.split()[0] not in stale | made]
    (pack / 'index.txt').write_bytes(''.join(f'{l}\n' for l in lines + [f'{k} png' for k in sorted(made)]).encode('ascii'))
    old.write_bytes(''.join(f'{r}\n' for r in rows).encode('ascii'))
    print(f'{len(rows)} code-character textures for {len(finals)} characters in {pack} (codechars.txt, index.txt)', flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'denoise', 'sdxl', 'compose', 'touchup', 'pack'])
    ap.add_argument('--pack', default=str(ROOT / 'hd_hud'), help='pack: HUD pack folder (index.txt) to write into (reads <out>/final)')
    ap.add_argument('--out', default=str(ROOT / 'build/selart_new'))
    ap.add_argument('--only', type=lambda s: set(s.split(',')), default=None)
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    ap.add_argument('--pick', default='sdxl_st0.75_s1', help='compose: raw file suffix after <dir>_')
    ap.add_argument('--grow', type=int, default=40, help='compose: px the character mask is widened at 8x')
    ap.add_argument('--strengths', type=lambda s: [float(x) for x in s.split(',')], default=[0.75])
    ap.add_argument('--canny', type=float, default=0.6)
    ap.add_argument('--tile', type=float, default=0.35)
    ap.add_argument('--cfg-sdxl', type=float, default=5.0)
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=4.0)
    ap.add_argument('--panel', action='store_true', help='encode: empty panel + approved panel style (no pasted render)')
    ap.add_argument('--tag', default='', help='denoise: raw file prefix after <dir>_, e.g. q_')
    ap.add_argument('--src'); ap.add_argument('--prompt'); ap.add_argument('--stage', choices=['enc', 'gen'])
    ap.add_argument('--y0', type=int, default=1500); ap.add_argument('--feather', type=int, default=160)
    a = ap.parse_args()
    {'encode': cmd_encode, 'denoise': cmd_denoise, 'sdxl': cmd_sdxl, 'compose': cmd_compose, 'touchup': cmd_touchup, 'pack': cmd_pack}[a.phase](a)


if __name__ == '__main__':
    main()
