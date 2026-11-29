"""Character bio screens (/bioscreens/arc|val|war|wiz) redone at 4x.

Each class screen is a 512 x 384 sheet of four textures (#0 top-left 256 x 256, #1 top-right, #2 / #3 the 256 x 128
banners under them). The 4x-UltraSharpV2 image keeps the parchment and the card frames well, but the four character
figures are tiny and soft and the painted blackletter is mushy. Here, per class:
  - each card's picture (inside its gold frame) is repainted by SDXL + ControlNet-Tile from the arcade texels, with a
    per-hero prompt, and feathered back into the 4x model image;
  - the class title and the two-line hero names are painted out and set again in New Rocker (SIL OFL), in the old
    ink colour with the painted lettering's soft halo (hd_hud_maps.draw);
  - the sheet is split again into its four textures (4x, written to <out>/<key>.png, picked up by hd_hud_pack.py).
The 4x model images are read from --hd4x (kept copies of the pack's UltraSharpV2 result).

Usage (sample venv, HF_HOME as hd_hud_portraits.py):
  python tools/textures/hd_hud_bio.py --catalog build/hdtex_full --out build/hdhud/bio
"""
import argparse, sys
from pathlib import Path
import numpy as np
import cv2
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_hud_maps as MAPS
import hd_hud_portraits as P

CLASSES = {  # class: (keys #0 #1 #2 #3, title, singular, per-card hero description)
    'arc': (('86a6a32377d35438', '3c7754deea16cc2f', 'b9fe776cbdefa1bb', '63d7490ebf002700'), 'ARCHERS', 'ARCHER',
            ('dark-skinned elf archer woman in a yellow and white scarf outfit',
             'elf archer woman in a blue hooded cloak and blue leggings',
             'blonde archer woman in red top, fur skirt and red boots',
             'dark-haired archer woman in a green corset outfit, gold hoop earrings, green headband')),
    'val': (('6a8b1f0d4cfe418c', '1db44697a81b7c18', '1e709ad53c32b3a7', '7330e3c0a6cd0d17'), 'VALKYRIES', 'VALKYRIE',
            ('dark-skinned valkyrie woman in gold armour with a sword and shield',
             'valkyrie woman in blue and silver armour, gold winged helmet, sword',
             'blonde valkyrie woman in red armour, winged helmet, sword and shield',
             'dark-haired valkyrie woman in green armour, sword and shield')),
    'war': (('8d2ce9777f314a55', 'f995b183b2f1f885', '36db82adb07b8fa6', '583cacef2ab6e73f'), 'WARRIORS', 'WARRIOR',
            ('dark-skinned muscular barbarian in yellow loincloth with a huge battle axe',
             'muscular barbarian in a blue chainmail shirt with a huge battle axe',
             'muscular blond barbarian in red belt and loincloth with a huge battle axe',
             'muscular dark-haired barbarian with tiger stripe tattoos, green loincloth, huge battle axe')),
    'wiz': (('d86591e9b9e9b3be', 'c197d95258481e86', '9e041385a649e97d', 'a02916ea30bbf85d'), 'WIZARDS', 'WIZARD',
            ('dark-skinned wizard in yellow and white robes with a gold egyptian headdress and staff',
             'bearded wizard in flowing blue robes with a staff',
             'red-bearded wizard in red robes and fur with a staff',
             'wizard in green robes with a staff casting green magic')),
}
COLOURS = ('YELLOW', 'BLUE', 'RED', 'GREEN')
CARD_X0, CARD_W, CARD_STEP, CARD_Y0, CARD_Y1 = 56, 75, 104, 74, 226     # card picture, sheet texels
TITLE_BOX = (60, 8, 452, 62)
NAME_Y0, NAME_Y1 = 248, 284
NAME_TOP, NAME_SPLIT = 255, 266                 # two name lines (row profile of all four sheets)
STYLE = (', full body fantasy hero standing in a dramatic pose, detailed digital painting, 1990s fantasy video game '
         'character art, sharp focus, crisp detailed face and costume, painted shading')
FONT = MAPS.FONTS / 'NewRocker-Regular.ttf'


def sheet(paths):
    ims = [np.asarray(Image.open(p).convert('RGBA')) for p in paths]
    s = ims[0].shape[0] // 256
    out = np.zeros((384 * s, 512 * s, 4), np.uint8)
    for im, (x, y) in zip(ims, ((0, 0), (256, 0), (0, 256), (256, 256))):
        out[y * s:y * s + im.shape[0], x * s:x * s + im.shape[1]] = im
    return out


def split(sh, s):
    return [sh[y * s:(y + h) * s, x * s:(x + 256) * s] for x, y, h in ((0, 0, 256), (256, 0, 256), (0, 256, 128), (256, 256, 128))]


# title ink boxes (sheet texels, read off each class sheet) and the name lines' centres / cap height
TITLES = {'arc': (135, 17, 352, 55), 'val': (128, 18, 381, 56), 'war': (115, 14, 365, 56), 'wiz': (128, 16, 350, 58)}
NAME_CY, NAME_H = (259.5, 272.5), 12.5


def fitted_box(text, cx, cy, h):
    """Box of `text` centred at (cx, cy) whose ink height is h at the font's natural proportions."""
    from PIL import ImageFont
    f = ImageFont.truetype(str(FONT), 400)
    x0, y0, x1, y1 = f.getbbox(text)
    w = h * (x1 - x0) / (y1 - y0)
    hb = h / 1.3                                       # hd_hud_maps.text_mask lets ink run 1.3 x the box height
    return (int(round(cx - w / 2)), int(round(cy - hb / 2)), int(round(cx + w / 2)), int(round(cy + hb / 2)))


def labels(c1, cl, title, singular):
    """[(text, box, ink, removal mask)] in sheet texels, like hd_hud_maps.plan."""
    out = []
    def ink(m):
        px = c1[..., :3][m].astype(np.float32)
        lum = px @ np.float32([0.299, 0.587, 0.114])
        return np.median(px[lum <= np.percentile(lum, 40)], 0)
    tb = TITLES[cl]
    m = MAPS.ink_mask(c1, tb)
    cy, hb = (tb[1] + tb[3]) / 2, (tb[3] - tb[1]) / 1.3 / 2
    out.append((title, (tb[0], round(cy - hb), tb[2], round(cy + hb)), ink(m), m))
    for i, colour in enumerate(COLOURS):
        cx = CARD_X0 + CARD_W / 2 + CARD_STEP * i
        m = MAPS.ink_mask(c1, (int(cx) - 50, NAME_Y0, int(cx) + 50, NAME_Y1))
        m[:NAME_TOP] = False                                    # rows above: the card frame's base and shadow
        col = ink(m)
        for text, cy in zip((colour, singular), NAME_CY):
            out.append((text, fitted_box(text, cx, cy, NAME_H), col, m))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--catalog', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--hd4x', type=Path, default=Path('build/hdhud/model4x_keep'))
    ap.add_argument('--classes', nargs='*', default=list(CLASSES))
    ap.add_argument('--strength', type=float, default=0.55)
    ap.add_argument('--cs', type=float, default=0.5)
    ap.add_argument('--seed', type=int, default=1234)
    ap.add_argument('--no-repaint', action='store_true', help='lettering only (quick check)')
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    MAPS.TITLE_FONT = FONT                                      # titles and names are all capitals: TITLE_FONT
    pipe = None if a.no_repaint else P.load_pipe()
    for cl in a.classes:
        keys, title, singular, heroes = CLASSES[cl]
        c1 = sheet([a.catalog / 'originals' / f'{k}.png' for k in keys])
        c4 = sheet([a.hd4x / f'{k}.png' for k in keys]).copy()
        S = c4.shape[0] // 384
        if pipe is not None:
            for i, desc in enumerate(heroes):
                x0 = CARD_X0 + CARD_STEP * i
                crop = c1[CARD_Y0:CARD_Y1, x0:x0 + CARD_W, :3].astype(np.float32)
                h, w = crop.shape[:2]
                cache = a.out.parent / (a.out.name + '_cards') / f'{cl}_{i}_s{a.strength}_{a.seed}.png'
                if cache.exists():
                    o = np.asarray(Image.open(cache).convert('RGB'), np.float32)
                else:
                    o = None
                tw, th = 512, int(round(512 * h / w / 8)) * 8
                import torch
                if o is None:
                    # start from the sharp 4x model picture, not the blurred texels: img2img keeps the base's softness
                    reg4 = c4[CARD_Y0 * S:CARD_Y1 * S, x0 * S:(x0 + CARD_W) * S, :3].astype(np.float32)
                    base = P.rsz(reg4, (tw, th), Image.LANCZOS)
                    im = Image.fromarray(np.clip(base + .5, 0, 255).astype(np.uint8))
                    g = torch.Generator('cuda').manual_seed(a.seed)
                    o = np.asarray(pipe(prompt=desc + STYLE, negative_prompt=P.NEG, image=im, control_image=im,
                                        strength=a.strength, num_inference_steps=40, guidance_scale=6.0,
                                        controlnet_conditioning_scale=a.cs, width=tw, height=th, generator=g).images[0],
                                   np.float32)
                    cache.parent.mkdir(parents=True, exist_ok=True)
                    Image.fromarray(np.clip(o + .5, 0, 255).astype(np.uint8)).save(cache)
                o = P.rsz(o, (w * S, h * S))
                f = np.ones((h * S, w * S), np.float32)               # feather into the frame's inner edge
                e = 2 * S
                ramp = np.clip(np.arange(w * S, dtype=np.float32) / e, 0, 1)
                f *= np.minimum(ramp, ramp[::-1])[None, :]
                ramp = np.clip(np.arange(h * S, dtype=np.float32) / e, 0, 1)
                f *= np.minimum(ramp, ramp[::-1])[:, None]
                reg = c4[CARD_Y0 * S:CARD_Y1 * S, x0 * S:(x0 + CARD_W) * S, :3].astype(np.float32)
                c4[CARD_Y0 * S:CARD_Y1 * S, x0 * S:(x0 + CARD_W) * S, :3] = np.clip(
                    reg * (1 - f[..., None]) + o * f[..., None], 0, 255).round().astype(np.uint8)
                print(cl, i, flush=True)
        labs = labels(c1, cl, title, singular)
        m = np.zeros(c1.shape[:2], np.uint8)
        lum = c1[..., :3].astype(np.float32) @ np.float32([0.299, 0.587, 0.114])
        for j, (*_, lm) in enumerate(labs):
            if j:                                                    # names: every trace of the old ink
                m |= lm.astype(np.uint8)
                continue
            paper = np.percentile(lum[cv2.dilate(lm.astype(np.uint8), np.ones((9, 9), np.uint8)) > 0], 90)
            m |= (lm & (lum < 0.42 * paper)).astype(np.uint8)       # title: letter cores, its soft shadow stays
        m4 = cv2.resize(cv2.dilate(m, np.ones((3, 3), np.uint8)), (c4.shape[1], c4.shape[0]), interpolation=cv2.INTER_NEAREST)
        c4[..., :3] = cv2.inpaint(np.ascontiguousarray(c4[..., :3]), m4, 3 * S, cv2.INPAINT_TELEA)
        c4 = MAPS.draw(c4, labs, scale=S)
        for k, piece in zip(keys, split(c4, S)):
            Image.fromarray(np.ascontiguousarray(piece), 'RGBA').save(a.out / f'{k}.png', optimize=True)
        print(cl, 'done', flush=True)


if __name__ == '__main__':
    main()
