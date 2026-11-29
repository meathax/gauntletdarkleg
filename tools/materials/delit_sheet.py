"""Contact sheet of de-lit textures for review: original | auto | strong per texture.

python -I tools/materials/delit_sheet.py DUMP_DIR AUTO_DIR STRONG_DIR OUT.png [--max N] [--cell PX]
DUMP_DIR is a GDL_SCENE_DUMP_TEXTURES folder; AUTO_DIR / STRONG_DIR are outputs of gdl_delit_test --dump.
"""
import argparse, pathlib, struct
import numpy as np
from PIL import Image, ImageDraw


def read(path):
    b = pathlib.Path(path).read_bytes()
    w, h = struct.unpack('<II', b[:8])
    return np.frombuffer(b[8:8 + w * h * 4], np.uint8).reshape(h, w, 4)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dump'); ap.add_argument('auto'); ap.add_argument('strong'); ap.add_argument('out')
    ap.add_argument('--max', type=int, default=48); ap.add_argument('--cell', type=int, default=128)
    ap.add_argument('--cols', type=int, default=4)
    a = ap.parse_args()
    names = sorted(p.name for p in pathlib.Path(a.auto).glob('*.rgba'))
    # largest textures first: they carry the most painted shading
    names.sort(key=lambda n: -read(pathlib.Path(a.dump) / n).size)
    names = names[:a.max]
    c = a.cell
    rows = (len(names) + a.cols - 1) // a.cols
    sheet = Image.new('RGB', (a.cols * (3 * c + 8), rows * (c + 14)), (40, 40, 40))
    d = ImageDraw.Draw(sheet)
    for i, n in enumerate(names):
        x0, y0 = (i % a.cols) * (3 * c + 8), (i // a.cols) * (c + 14)
        for k, folder in enumerate((a.dump, a.auto, a.strong)):
            p = pathlib.Path(folder) / n
            px = read(p if p.exists() else pathlib.Path(a.dump) / n)
            im = Image.fromarray(px[..., :3].copy()).resize((c, c), Image.NEAREST)
            sheet.paste(im, (x0 + k * c, y0 + 12))
        d.text((x0 + 2, y0), n[:16], fill=(220, 220, 220))
    sheet.save(a.out)


if __name__ == '__main__':
    main()
