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
REF_DIR = ROOT / 'portraits_base/code_characters'
# dir -> (render file glob, appearance that must match the render, archetype pose)
CHARS = {
    'sum': ('*-sum.png',
            'an old wizard with a long white beard, small round spectacles and a kindly lined face; a tall pointed '
            'yellow wizard hat with a wide brim and an orange band; long flowing bright yellow robes with orange '
            'flame-like streaks, a wide orange sash and orange spiked shoulder collar points; holding a tall wooden '
            'staff whose top spreads into carved wooden wings around a glowing blue crystal',
            'standing tall and calm, staff planted beside him, his free hand raised holding a crackling blue magic orb'),
}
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


def inputs(only):
    sel, _ = A.catalog()
    bg, _ = A.joined(ROOT / 'hd_hud', sel, BG_COL)
    style, _ = A.joined(ROOT / 'hd_hud', sel, STYLE_COL)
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
        yield d, desc, pose, canvas.convert('RGB'), style, rb.convert('RGB'), mask


def cmd_encode(a):
    import torch
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    out = Path(a.out); (out / 'embeds').mkdir(parents=True, exist_ok=True); (out / 'inputs').mkdir(exist_ok=True)
    with gpu_lock():
        pipe, _ = A.load_base(False)
        pipe.enable_sequential_cpu_offload()
        for d, desc, pose, canvas, style, ref, _ in inputs(a.only):
            for n, im in (('canvas', canvas), ('style', style), ('ref', ref)):
                im.save(out / 'inputs' / f'{d}_{n}.png')
            conds = []
            for im in (canvas, style, ref):
                w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
                conds.append(pipe.image_processor.resize(im, h, w))
            prompt = PROMPT.format(desc=desc, pose=pose)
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
        pipe.to('cuda')
        for d in CHARS:
            if a.only and d not in a.only:
                continue
            e = torch.load(out / 'embeds' / f'{d}.pt')
            imgs = [Image.open(out / 'inputs' / f'{d}_{n}.png') for n in ('canvas', 'style', 'ref')]
            mk = lambda t: None if t is None else t.to('cuda')
            for seed in a.seeds:
                f = out / 'raw' / f'{d}_s{seed}.png'
                if f.exists():
                    continue
                r = pipe(image=imgs, prompt_embeds=mk(e['pe']), prompt_embeds_mask=mk(e['pm']),
                         negative_prompt_embeds=mk(e['ne']), negative_prompt_embeds_mask=mk(e['nm']),
                         true_cfg_scale=a.cfg, num_inference_steps=a.steps, width=A.OUT_W, height=A.OUT_H,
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'denoise', 'sdxl', 'compose'])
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
    a = ap.parse_args()
    {'encode': cmd_encode, 'denoise': cmd_denoise, 'sdxl': cmd_sdxl, 'compose': cmd_compose}[a.phase](a)


if __name__ == '__main__':
    main()
