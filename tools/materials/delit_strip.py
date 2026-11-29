"""Side-by-side strip of renders (left to right), optional crop, written as PNG (palette, to stay small) or JPEG.

python -I tools/materials/delit_strip.py OUT A.png B.png [C.png ...] [--crop x0,y0,x1,y1] [--width W] [--labels a,b,c] [--view 0.83]
--view keeps the top share of the picture (the 3D view above the HUD strip).
"""
import argparse, pathlib
from PIL import Image, ImageDraw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out'); ap.add_argument('inputs', nargs='+')
    ap.add_argument('--crop', default=''); ap.add_argument('--width', type=int, default=0)
    ap.add_argument('--labels', default=''); ap.add_argument('--view', type=float, default=0.83)
    ap.add_argument('--colors', type=int, default=256)
    a = ap.parse_args()
    ims = []
    for p in a.inputs:
        im = Image.open(p).convert('RGB')
        if a.crop:
            im = im.crop(tuple(int(v) for v in a.crop.split(',')))
        elif a.view < 1:
            im = im.crop((0, 0, im.width, int(im.height * a.view)))
        if a.width:
            im = im.resize((a.width, round(im.height * a.width / im.width)), Image.LANCZOS)
        ims.append(im)
    W = sum(i.width for i in ims) + 4 * (len(ims) - 1)
    H = max(i.height for i in ims)
    sheet = Image.new('RGB', (W, H), (0, 0, 0))
    x = 0
    labels = a.labels.split(',') if a.labels else []
    d = ImageDraw.Draw(sheet)
    for k, im in enumerate(ims):
        sheet.paste(im, (x, 0))
        if k < len(labels):
            d.rectangle((x, 0, x + 8 + 7 * len(labels[k]), 14), fill=(0, 0, 0))
            d.text((x + 4, 1), labels[k], fill=(255, 255, 255))
        x += im.width + 4
    out = pathlib.Path(a.out)
    if out.suffix.lower() in ('.jpg', '.jpeg'):
        sheet.save(out, quality=88)
    else:
        sheet.quantize(a.colors, method=Image.MEDIANCUT, dither=Image.FLOYDSTEINBERG).save(out, optimize=True)


if __name__ == '__main__':
    main()
