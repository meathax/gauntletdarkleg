"""Character-select heroes re-rendered realistic with SDXL (RealVisXL V5.0 + xinsir ControlNet-Union promax).

Pilot / comparison tool next to hd_select_art.py (Qwen-Image-Edit-2511). Input: the joined column + base of a hero
from build/selart/inputs/<i>_col.png (made by hd_select_art.py encode, the pack's 4x image). The pose and silhouette
are held by Canny edges (union mode 3) and the colour layout by Tile (mode 6); img2img at `strength` re-renders the
rest. Output: build/selart/sdxl/<i>_st<strength>_s<seed>.png at RES.

  python -I tools/textures/hd_select_sdxl.py [--only 52] [--strengths 0.75] [--seeds 1] [--hires 0.3]
Without --only every hero column. The hires pass (896 x 2560, 8x) refines the first pass at low strength.
"""
import argparse, os, sys
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_select_art as A

RES = (640, 1824)                                   # 112:320 portrait, multiples of 8, ~1.17 MP
HIRES = (896, 2560)                                 # 8x of the 112 x 320 texels: second, low-strength pass
# realistic description per class (A.CLASSES index); True: a human face, so glowing eyes are kept out
REAL = {
    0: ('young female elf archer with pointed ears, a hooded tunic, a bow and arrows', True),
    2: ('stocky bearded dwarf warrior with a helmet raising a huge steel war hammer', True),
    3: ('female warrior wearing a black falcon-head mask with a yellow beak, large feathered wings, holding a broad sword overhead', True),
    4: ('hulking furry horned gargoyle beast with fangs and red eyes, wearing a tall pointed coloured hat, holding a lit bomb', False),
    5: ('jackal-headed Anubis warrior with a black canine head, tall ears, a striped Egyptian nemes headdress and a magical aura', False),
    6: ('grinning harlequin jester with a painted face and a pointed jester hat, holding a lit bomb', True),
    7: ('armoured knight in a steel helmet and chainmail swinging a spiked flail, with a heraldic shield', True),
    9: ('medusa gorgon woman with green scaled skin and a mass of living green snakes for hair, muscular body in scale armour', False),
    10: ('muscular minotaur with a bull head, white horns and red eyes, raising a huge battle axe', False),
    11: ('huge green-skinned ogre with tusks and red eyes, shouldering a giant spiked wooden club', False),
    14: ('sorceress woman with a magic staff and a sparkling magic aura around her', True),
    17: ('tigress warrior woman with orange striped tiger fur and a feline face, a feathered hat and a crossbow', False),
    18: ('unicorn knight in ornate polished silver plate armour with a horse-head helm and a horn, holding a heraldic shield', False),
    19: ('valkyrie warrior woman in armour with a sword and a shield', True),
    20: ('muscular barbarian warrior with long hair and a bare chest, holding a glowing double-bladed battle axe', True),
    21: ('old bearded wizard in long ornate robes casting a glowing magic spell', True),
}
PROMPT = ('photorealistic cinematic full body photo of a {desc}, high fantasy costume, realistic skin, detailed face, '
          'real hair, fabric, leather and metal, dramatic rim lighting, misty night, sharp focus, highly detailed')
NEG = ('cartoon, anime, painting, illustration, drawing, 3d render, cgi, video game, plastic skin, doll, blurry, soft, '
       'lowres, jpeg artifacts, deformed, disfigured, bad anatomy, extra limbs, extra fingers, bad hands, cross-eyed, '
       'text, watermark, signature, frame, border')


def pipe_load():
    import torch
    from huggingface_hub import snapshot_download
    from diffusers import StableDiffusionXLControlNetUnionImg2ImgPipeline, ControlNetUnionModel, AutoencoderKL
    cn_dir = snapshot_download('xinsir/controlnet-union-sdxl-1.0', revision='801a4a3fa3d4c936f4feea95b98607bc6726f80c')
    import shutil, tempfile
    # the promax weights ship with config_promax.json: load them as a model folder of their own
    d = Path(tempfile.gettempdir()) / 'cn_union_promax'; d.mkdir(exist_ok=True)
    for src, dst in (('config_promax.json', 'config.json'), ('diffusion_pytorch_model_promax.safetensors', 'diffusion_pytorch_model.safetensors')):
        if not (d / dst).exists():
            try:
                os.link(Path(cn_dir) / src, d / dst)
            except OSError:
                shutil.copyfile(Path(cn_dir) / src, d / dst)
    cn = ControlNetUnionModel.from_pretrained(d, torch_dtype=torch.float16)
    vae = AutoencoderKL.from_pretrained(snapshot_download('madebyollin/sdxl-vae-fp16-fix', revision='207b116dae70ace3637169f1ddd2434b91b3a8cd'), torch_dtype=torch.float16)
    base = snapshot_download('SG161222/RealVisXL_V5.0', revision='ac93e0dda1f6d448cae19bbfab8c5e720a5e48bc')
    p = StableDiffusionXLControlNetUnionImg2ImgPipeline.from_pretrained(base, controlnet=cn, vae=vae, variant='fp16', torch_dtype=torch.float16)
    return p.to('cuda')


def canny(im):
    import cv2
    g = cv2.GaussianBlur(np.asarray(im.convert('L')), (0, 0), 1.2)
    e = cv2.Canny(g, 40, 110)
    return Image.fromarray(np.dstack([e] * 3))


ICON_PROMPT = ('photorealistic cinematic close-up head and shoulders portrait photo of a {desc}, realistic skin, detailed '
               'face, real hair, fabric, leather and metal, dramatic rim lighting, sharp focus, highly detailed')


def icons(pipe, out, strength, seed):
    """The small select icons (/players/sel/<colour>#<class>, 32 x 32) re-rendered with the same model and
    descriptions as their hero columns, so faces and finish match; the 1-texel frame is kept from the pack. 8x."""
    import torch
    _, icon = A.catalog()
    out.mkdir(parents=True, exist_ok=True)
    for (cl, k), key in sorted(icon.items()):
        f = out / f'{key}.png'
        if f.exists() or k not in REAL:
            continue
        desc, human = REAL[k]
        neg = NEG + (', glowing eyes, empty eyes' if human else '')
        p = ROOT / 'hd_hud' / f'{key}.png'
        src = Image.open(p if p.exists() else ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGB').resize((1024, 1024), Image.LANCZOS)
        r = pipe(prompt=ICON_PROMPT.format(desc=desc), negative_prompt=neg, image=src, control_image=[canny(src), src],
                 control_mode=[3, 6], controlnet_conditioning_scale=[0.6, 0.4], strength=strength, num_inference_steps=40,
                 guidance_scale=5.0, width=1024, height=1024, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r = np.asarray(r.resize((256, 256), Image.LANCZOS)).copy()
        ring = np.asarray(src.resize((256, 256), Image.LANCZOS))
        r[:8], r[-8:], r[:, :8], r[:, -8:] = ring[:8], ring[-8:], ring[:, :8], ring[:, -8:]
        orig = Image.open(ROOT / f'build/hdtex_full/originals/{key}.png').convert('RGBA')
        alpha = np.asarray(orig.getchannel('A').resize((256, 256), Image.NEAREST))
        Image.fromarray(np.dstack([r, alpha]), 'RGBA').save(f, optimize=True)
        print('icon', cl, k, key, flush=True)


def main():
    import torch
    ap = argparse.ArgumentParser()
    ap.add_argument('--only', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--hires', type=float, default=0.3)
    ap.add_argument('--out', default=str(ROOT / 'build/selart/sdxl'))
    ap.add_argument('--icons', type=float, default=0, help='re-render the small select icons at this strength instead')
    ap.add_argument('--strengths', type=lambda s: [float(x) for x in s.split(',')], default=[0.7])
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1])
    ap.add_argument('--canny', type=float, default=0.7)
    ap.add_argument('--tile', type=float, default=0.35)
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=5.0)
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    pipe = pipe_load()
    sel, _ = A.catalog()
    if a.icons:
        icons(pipe, out, a.icons, a.seeds[0])
        return
    cls = {i: k for i, cl, k, d in A.heroes()}
    for i in (a.only or sorted(cls)):
        desc, human = REAL[cls[i]]
        neg = NEG + (', glowing eyes, green eyes glow, empty eyes' if human else '')
        img, _ = A.joined(ROOT / 'hd_hud', sel, i)
        src = img.resize(RES, Image.LANCZOS)
        ce = canny(src)
        for st in a.strengths:
            for seed in a.seeds:
                f = out / f'{i}_st{st}_s{seed}.png'
                g = torch.Generator('cuda')
                if not f.exists():
                    r = pipe(prompt=PROMPT.format(desc=desc), negative_prompt=neg, image=src, control_image=[ce, src],
                             control_mode=[3, 6], controlnet_conditioning_scale=[a.canny, a.tile], strength=st,
                             num_inference_steps=a.steps, guidance_scale=a.cfg, width=RES[0], height=RES[1],
                             generator=g.manual_seed(seed)).images[0]
                    r.save(f); print('sdxl', i, st, seed, flush=True)
                h = out / f'{i}_st{st}_s{seed}_hires.png'
                if a.hires and not h.exists():
                    big = Image.open(f).convert('RGB').resize(HIRES, Image.LANCZOS)
                    r = pipe(prompt=PROMPT.format(desc=desc), negative_prompt=neg, image=big, control_image=[canny(big), big],
                             control_mode=[3, 6], controlnet_conditioning_scale=[0.5, 0.6], strength=a.hires,
                             num_inference_steps=a.steps, guidance_scale=a.cfg, width=HIRES[0], height=HIRES[1],
                             generator=g.manual_seed(seed)).images[0]
                    r.save(h); print('hires', i, st, seed, flush=True)


if __name__ == '__main__':
    main()
