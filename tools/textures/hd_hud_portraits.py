"""Hall of Legends / Hall of Heroes character portraits (32 x 32, /hiscore/heros and /hiscore/legends) repainted at 8x.

The plain 4x-UltraSharpV2 result of a 32 x 32 face is plastic: posterised skin, halo edges, smeared eyes. Here each
portrait is repainted by SDXL + ControlNet-Tile at 1024 px from a soft 32x base, guided by a per-character prompt, then
colour-locked to the arcade portrait (low frequencies) and reduced to 256 x 256 (8x). Cut-out portraits keep a traced
silhouette from the original alpha. Output: <out>/<key>.png, picked up by hd_hud_pack.py (PORTRAIT_DIR).

Usage (venv with torch/diffusers, HF_HOME holding SDXL base, xinsir tile and the fp16 VAE):
  python tools/textures/hd_hud_portraits.py --catalog build/hdtex_full --out build/hdhud/portraits [--trial]
"""
import argparse, os, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parent))

# key -> subject (the portrait as seen on the arcade texture)
PORTRAITS = {
    '804febfd080fb246': 'young female elf archer, green headband, green eyes, long auburn hair',
    '39482b83e20d8918': 'old dwarf warrior, horned steel helmet, huge white beard, angry shouting',
    '3b61d14be5c14da7': 'falcon-headed warrior, glossy black feathers with fine barbs, polished golden beak, glowing red eyes, steel armour',
    '058ca5bdb5303bfa': 'purple horned demon skull with glowing aura',
    '692945ece279f4d8': 'snarling stone gargoyle demon, cracked grey stone skin, glowing red eyes, long sharp white fangs, red horns, open roaring mouth',
    '8fbbfa385cff1fa0': 'anubis jackal-headed egyptian god, glossy black fur, tall pointed ears, glowing amber eyes, gold and white striped nemes headdress',
    '75783174433bbb98': 'grinning jester, red and green mask, black face paint',
    'ca314d363792624b': 'stern knight, chainmail coif, steel headband',
    '41846b4acb7f47d0': 'medusa, green scaled face, writhing green snake hair, glowing eyes',
    '4a8eabf932501591': 'minotaur, dark brown bull head, white horns, nose ring',
    '06d3d8b34d6ec6e2': 'brutish green ogre, warty textured green skin, deep brow, glowing red eyes, red headband, underbite, two thick curved ivory tusks growing upward from the lower jaw at the corners of the mouth',
    'eaf061aaaf5066fb': 'horned bone skull',
    'bd33f9518957be8d': 'dark-skinned sorceress, long white hair, fierce eyes, gold jewellery',
    'decba53e972ac9c5': 'tigress warrior woman, orange striped feline face, green eyes, green hat',
    '0e88a2ceca41273a': 'unicorn knight, polished silver plate armour horse head, engraved metal, glowing red eyes, gold rivets',
    '455323ee0c721678': 'blonde valkyrie woman, golden winged helmet, fierce expression',
    'ee77fc2e7f7d8984': 'barbarian warrior man, long wild blond hair, scowling',
    '0a72d3b8884e3983': 'small rough carved grey granite rune stone, glowing magenta rune symbol engraved deep in the stone, '
                        'chipped edges, magical item icon',
    '9132d989dc8e1f8b': 'dark-skinned bearded wizard, gold and blue striped egyptian headdress',
}


# Select / HUD icons per player colour (/players/sel/<colour>#<class>) that are a different character from the class's
# Hall-of-Legends portrait (user 2026-11-28: the icon must be the player's own hero); same recipe as above.
SELECT_ICONS = {
    'b3cb4a69ceb7a5bc': 'young blonde male elf archer, pointed ears, blue eyes, blue hood with gold trim',   # class 0 blu
    '4cf04ff98731e618': 'young female elf archer, curly blonde hair, blue eyes, red collar',   # class 0 red
    '130c7ea3ba58c69c': 'young dark-skinned female elf archer, black hair, brown eyes, yellow cloak',   # class 0 yel
    '44885bcbacb7bac3': 'dwarf warrior in a closed steel great helm with a narrow visor and blue plume, face hidden',   # class 2 blu
    '08780725de63f50f': 'angry dwarf with a huge bushy orange-red beard, green cap, shouting',   # class 2 gre
    '0840afb991f705cb': 'dark-skinned bald dwarf with a thick black beard and fierce eyes, gold collar',   # class 2 yel
    'af23dec8a328a3fb': 'snarling brown furry gargoyle beast with glowing red eyes and fangs, blue and white hat',   # class 4 blu
    'f57dc89439b0f545': 'snarling brown furry gargoyle beast with glowing red eyes and fangs, red and white hat',   # class 4 red
    '804c5d35bde4f625': 'snarling brown furry gargoyle beast with glowing red eyes and fangs, yellow and white hat',   # class 4 yel
    '088d1fdbdd7a1e21': 'anubis jackal-headed egyptian god, glossy black fur, tall pointed ears, glowing eyes, blue and white striped nemes headdress',   # class 5 blu
    'd80a559bc286e212': 'anubis jackal-headed egyptian god, glossy black fur, tall pointed ears, glowing eyes, green and white striped nemes headdress',   # class 5 gre
    'c4f8ad1f8415ee41': 'anubis jackal-headed egyptian god, glossy black fur, tall pointed ears, glowing eyes, red and white striped nemes headdress',   # class 5 red
    '8845563752f35e6d': 'grinning jester with a black eye mask and wicked grin, blue jester hat',   # class 6 blu
    'e429edb1357f1c91': 'grinning skull-faced jester with a pale bone mask and beige hood, wicked grin',   # class 6 red
    'bfc0f07b3ab1e86b': 'grinning dark-skinned jester with a black eye mask, yellow and black jester hat',   # class 6 yel
    '1489caf4f38c32b2': 'stern bearded knight with steel visor goggles and a brown leather hood',   # class 7 gre
    'c12c95ee7b717c9a': 'blonde bearded viking knight with a silver face mask and goggles, long blonde hair',   # class 7 red
    '4f382774b9f135c7': 'stern dark-skinned knight with a gold and white hood, fierce eyes',   # class 7 yel
    'f575d74d05680400': 'sorceress with flowing red hair and fierce green eyes, blue high collar',   # class 14 blu
    'dde37e399ca285fb': 'sorceress with flowing red hair and fierce eyes, green high collar',   # class 14 gre
    'ea0f91f80132bd86': 'sorceress with long golden blonde hair and fierce eyes, red high collar',   # class 14 red
    'd425a9223c160210': 'tigress warrior woman, orange striped feline face, green eyes, blue hat',   # class 17 blu
    '92c84bef6c99b80d': 'tigress warrior woman, orange striped feline face, green eyes, red hat',   # class 17 red
    '05a50d08219a8738': 'wild valkyrie woman with long dark tangled hair and a gold eye mask',   # class 19 gre
    'f4f22a0a75636167': 'blonde valkyrie woman with long hair and a red headband, fierce expression',   # class 19 red
    'fd80f33cd2ae9224': 'dark-skinned valkyrie woman with braided black hair and a white and gold headdress',   # class 19 yel
    '597bf9691f4fe438': 'barbarian warrior man with long dark hair, a beard and a gold headband, scowling',   # class 20 blu
    '14b7b1e85c622927': 'barbarian warrior man with long wild dark brown hair and stubble, scowling',   # class 20 gre
    '1ef274bb58c03b41': 'dark-skinned bald barbarian warrior man with a black beard, scowling',   # class 20 yel
    '5516e77ab57c9689': 'old wizard with a long grey beard and a gold helmet, stern',   # class 21 blu
    '3d418bf02fb65b8d': 'bald wizard with a green hood, a gold earring and a moustache',   # class 21 gre
    '7a115bb9433a38a6': 'old wizard with a huge white beard and a red headband, fierce',   # class 21 red
}
PORTRAITS.update(SELECT_ICONS)
# per-portrait (strength, control, seed) picked from seed sheets; others use the defaults
RUNE = '0a72d3b8884e3983'
TUNED = {
    '3b61d14be5c14da7': (0.92, 0.35, 7),      # falcon (user pick); dark subjects came out soft at 0.86 / seed 1234
    '692945ece279f4d8': (0.92, 0.35, 42),     # gargoyle
    '06d3d8b34d6ec6e2': (0.92, 0.35, 5),      # ogre: tusks along the mouth like the arcade art
    '0e88a2ceca41273a': (0.92, 0.35, 42),     # unicorn
    '8fbbfa385cff1fa0': (0.97, 0.30, 99),     # jackal: every setting up to 0.92 stayed blurry
}
# colour variants of the dark subjects take their class's tuned settings
for _k, _subj in SELECT_ICONS.items():
    if 'gargoyle' in _subj:
        TUNED[_k] = TUNED['692945ece279f4d8']
    elif 'jackal' in _subj:
        TUNED[_k] = TUNED['8fbbfa385cff1fa0']
STYLE = (', close-up head portrait, fantasy video game character art, detailed digital painting, '
         'sharp focus, clean painted shading, crisp eyes, high detail, intricate texture, crisp hard edges')
NEG = ('blurry, smeared, plastic, posterized, jpeg artifacts, noise, deformed face, extra eyes, text, watermark, '
       'signature, frame, photo, 3d render')
SIZE, OUT_SCALE = 1024, 8


def gblur(a, s):
    import cv2
    b = cv2.GaussianBlur(np.ascontiguousarray(a, np.float32), (0, 0), s, borderType=cv2.BORDER_REPLICATE)
    return b.reshape(a.shape)


def rsz(a, wh, m=Image.LANCZOS):
    return np.dstack([np.asarray(Image.fromarray(a[..., i].astype(np.float32), 'F').resize(wh, m), np.float32)
                      for i in range(a.shape[2])])


def bleed(rgba):
    """Fill transparent texels with nearby colour so the edges do not pull the background in."""
    rgb = rgba[..., :3].astype(np.float32); a = (rgba[..., 3:4] > 0).astype(np.float32)
    if a.all():
        return rgb
    acc, w = rgb * a, a.copy()
    for s in (1, 2, 4, 8):
        acc, w = acc + gblur(rgb * a, s) * (1 - a), w + gblur(a, s) * (1 - a)
    return np.where(a > 0, rgb, acc / np.maximum(w, 1e-4))


def colour_lock(out, src, sigma=1.0):
    """High frequencies from the repaint, colour and tone from the arcade portrait."""
    h, w = out.shape[:2]
    src_low = rsz(gblur(src, sigma), (w, h), Image.BICUBIC)
    return np.clip(out - gblur(out, sigma * w / src.shape[1]) + src_low, 0, 255)


def load_pipe():
    import torch
    from diffusers import StableDiffusionXLControlNetImg2ImgPipeline, ControlNetModel, AutoencoderKL
    dt = torch.float16
    cn = ControlNetModel.from_pretrained('xinsir/controlnet-tile-sdxl-1.0', torch_dtype=dt)
    vae = AutoencoderKL.from_pretrained('madebyollin/sdxl-vae-fp16-fix', torch_dtype=dt)
    snap = sorted((Path(os.environ['HF_HOME']) / 'hub/models--stabilityai--stable-diffusion-xl-base-1.0/snapshots').iterdir())[-1]
    pipe = StableDiffusionXLControlNetImg2ImgPipeline.from_pretrained(snap, controlnet=cn, vae=vae, torch_dtype=dt,
                                                                      variant='fp16').to('cuda')
    pipe.set_progress_bar_config(disable=True)
    return pipe


def framed_rect(src_rgba):
    """Opaque rectangle with a dark one-texel border (most portraits): (x0, y0, x1, y1) inclusive, else None."""
    a = src_rgba[..., 3]
    ys, xs = np.nonzero(a > 0)
    x0, y0, x1, y1 = xs.min(), ys.min(), xs.max(), ys.max()
    sub = src_rgba[y0:y1 + 1, x0:x1 + 1]
    edge = np.concatenate([sub[0, :, :3], sub[-1, :, :3], sub[:, 0, :3], sub[:, -1, :3]])
    return (x0, y0, x1, y1) if (sub[..., 3] == 255).all() and edge.mean() < 40 else None


def diffuse(pipe, rgb, subject, strength, cs, seed):
    import torch
    h, w = rgb.shape[:2]
    tw, th = SIZE, int(round(SIZE * h / w / 8)) * 8
    base = rsz(gblur(rgb, 0.6), (tw, th), Image.BICUBIC)                     # soft base: no 1x pixel blocks to copy
    im = Image.fromarray(np.clip(base + .5, 0, 255).astype(np.uint8))
    g = torch.Generator('cuda').manual_seed(seed)
    out = pipe(prompt=subject + STYLE, negative_prompt=NEG, image=im, control_image=im, strength=strength,
               num_inference_steps=40, guidance_scale=6.0, controlnet_conditioning_scale=cs,
               width=tw, height=th, generator=g).images[0]
    return np.asarray(out, np.float32)


def repaint(pipe, src_rgba, subject, strength, cs, lock, seed=1234):
    n = src_rgba.shape[0] * OUT_SCALE
    S = OUT_SCALE
    r = framed_rect(src_rgba)
    if r:                                  # repaint the picture inside the frame, redraw the frame crisp
        x0, y0, x1, y1 = r
        inner = src_rgba[y0 + 1:y1, x0 + 1:x1, :3].astype(np.float32)
        o = diffuse(pipe, inner, subject, strength, cs, seed)
        if lock:
            o = colour_lock(o, inner, lock)
        o = rsz(o, (inner.shape[1] * S, inner.shape[0] * S))
        out = np.zeros((n, n, 4), np.float32)
        border = np.concatenate([src_rgba[y0, x0:x1 + 1, :3], src_rgba[y1, x0:x1 + 1, :3],
                                 src_rgba[y0:y1 + 1, x0, :3], src_rgba[y0:y1 + 1, x1, :3]]).astype(np.float32).mean(0)
        out[y0 * S:(y1 + 1) * S, x0 * S:(x1 + 1) * S, :3] = border
        out[y0 * S:(y1 + 1) * S, x0 * S:(x1 + 1) * S, 3] = 255
        out[(y0 + 1) * S:y1 * S, (x0 + 1) * S:x1 * S, :3] = o
        return np.clip(out, 0, 255).round().astype(np.uint8)
    rgb = bleed(src_rgba)                  # cut-out: whole picture, smooth silhouette from the arcade alpha
    o = diffuse(pipe, rgb, subject, strength, cs, seed)
    if lock:
        o = colour_lock(o, rgb, lock)
    o = rsz(o, (n, n))
    al = np.asarray(Image.fromarray(src_rgba[..., 3]).resize((n, n), Image.BICUBIC), np.float32)
    al = np.clip((gblur(al, S * 0.35) - 128) * 1.5 + 128, 0, 255)
    return np.dstack([np.clip(o, 0, 255), al]).round().astype(np.uint8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--catalog', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--trial', action='store_true', help='strength/control variants for a few portraits')
    ap.add_argument('--strength', type=float, default=0.86)
    ap.add_argument('--cs', type=float, default=0.35)
    ap.add_argument('--lock', type=float, default=0.0)
    ap.add_argument('--keys', nargs='*', help='only these portraits')
    ap.add_argument('--seeds', nargs='*', type=int, help='write <key>__s<strength>_<seed>.png variants')
    ap.add_argument('--hd4x', type=Path, default=Path('build/hdhud/model4x_keep'),
                    help='4x model images (the rune stone keeps their glyph)')
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    pipe = load_pipe()
    src = lambda k: np.asarray(Image.open(a.catalog / 'originals' / f'{k}.png').convert('RGBA'))
    if a.trial:
        for k in ('ee77fc2e7f7d8984', '39482b83e20d8918', '455323ee0c721678', '41846b4acb7f47d0', 'eaf061aaaf5066fb'):
            for st, cs, lk in ((0.72, 0.45, 1.2), (0.8, 0.4, 1.2), (0.86, 0.35, 1.2), (0.86, 0.35, 0)):
                Image.fromarray(repaint(pipe, src(k), PORTRAITS[k], st, cs, lk), 'RGBA').save(
                    a.out / f'{k}__s{st}_c{cs}_l{lk}.png')
                print(k, st, cs, lk, flush=True)
        return
    for k, subject in PORTRAITS.items():
        if a.keys and k not in a.keys:
            continue
        if k == RUNE:
            hd = np.asarray(Image.open(a.hd4x / f'{k}.png').convert('RGBA'))
            for sd in (a.seeds or [7]):
                Image.fromarray(rune_stone(pipe, src(k), hd, seed=sd), 'RGBA').save(
                    a.out / (f'{k}__{sd}.png' if a.seeds else f'{k}.png'))
            print(k, flush=True)
            continue
        st, cs, seed = TUNED.get(k, (a.strength, a.cs, 1234))
        if a.seeds:
            for sd in a.seeds:
                Image.fromarray(repaint(pipe, src(k), subject, a.strength, a.cs, a.lock, sd), 'RGBA').save(
                    a.out / f'{k}__s{a.strength}_{sd}.png')
                print(k, sd, flush=True)
            continue
        Image.fromarray(repaint(pipe, src(k), subject, st, cs, a.lock, seed), 'RGBA').save(a.out / f'{k}.png')
        print(k, flush=True)



def rune_stone(pipe, src_rgba, hd_rgba, strength=0.85, cs=0.35, seed=7):
    """Rune stone 0a72d3b8884e3983: the model cannot keep a 16-texel glyph, so only the stone is repainted (glyph
    painted out first) and the glyph from the 4x pack image (hd_rgba) is laid back on top with a soft glow."""
    import cv2
    n = src_rgba.shape[0] * OUT_SCALE
    hd = rsz(hd_rgba.astype(np.float32), (n, n))
    r, g, b = hd[..., 0], hd[..., 1], hd[..., 2]
    glyph = np.clip(((r + b) / 2 - g - 60) / 60, 0, 1) * (hd[..., 3] / 255)        # magenta ink
    glyph = cv2.GaussianBlur(glyph, (0, 0), 0.8)
    rgb = bleed(src_rgba).copy()
    s = src_rgba[..., :3].astype(np.float32)
    ink = ((s[..., 0] + s[..., 2]) / 2 - s[..., 1]) > 60
    grey = np.median(s[~ink & (src_rgba[..., 3] > 0)], 0)
    rgb[ink] = grey                                                                  # glyph out before the repaint
    stone = diffuse(pipe, rgb, 'rough carved grey granite stone block, chipped edges, natural rock texture', strength, cs, seed)
    stone = rsz(stone, (n, n))
    col = np.float32([235, 0, 215])
    cut = np.clip((glyph - 0.45) / 0.3, 0, 1)
    groove = np.clip(cv2.GaussianBlur(cut, (0, 0), OUT_SCALE * 0.35) * 1.6, 0, 1)    # carved: dark lip round the strokes
    glow = cv2.GaussianBlur(cut, (0, 0), OUT_SCALE * 1.1)
    out = stone * (1 - 0.55 * groove[..., None])
    out = out + col * 0.35 * glow[..., None]                                        # light spill on the stone
    core = col + (255 - col) * 0.3 * np.clip((glyph - 0.75) / 0.25, 0, 1)[..., None]   # bright centre line
    out = out * (1 - cut[..., None]) + core * cut[..., None]
    al = np.asarray(Image.fromarray(src_rgba[..., 3]).resize((n, n), Image.BICUBIC), np.float32)
    al = np.clip((gblur(al, OUT_SCALE * 0.35) - 128) * 1.5 + 128, 0, 255)
    return np.dstack([np.clip(out, 0, 255), al]).round().astype(np.uint8)


if __name__ == '__main__':
    main()
