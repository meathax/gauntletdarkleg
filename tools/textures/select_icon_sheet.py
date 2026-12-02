"""Contact sheet of every select / HUD face icon in the HUD pack (2026-12-02): the base heroes' /players/sel/<col>#<class>
icons (hd_select_art.catalog) and the code characters' icons (hd_hud/codechars.txt rows of kind "icon"), all colours.
  python -I tools/textures/select_icon_sheet.py OUT.png [--pack hd_hud] [--size 128] [--guides]
--guides draws the framing targets of hd_select_codechars.icon_box (head top line and centre axis) over each icon.
"""
import argparse, sys
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).parent))
import hd_select_art as A                     # noqa: E402



def entries(pack):
    _, icon = A.catalog()
    names = {k: desc.split(',')[0] for k, (_, desc) in A.CLASSES.items()}
    out = [(f'{names.get(k, k)} {cl}', pack / f'{key}.png') for (cl, k), key in sorted(icon.items(), key=lambda e: (e[0][1], e[0][0]))]
    rows = (pack / 'codechars.txt').read_text(encoding='ascii').splitlines() if (pack / 'codechars.txt').exists() else []
    for r in rows:
        f = r.split()
        if len(f) >= 5 and f[4] == 'icon':
            out.append((f'{f[0]} p{f[1]}', pack / f'{f[3]}.png'))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--pack', default=str(ROOT / 'hd_hud'))
    ap.add_argument('--size', type=int, default=128)
    ap.add_argument('--cols', type=int, default=16)
    ap.add_argument('--guides', action='store_true')
    a = ap.parse_args()
    items = [(n, p) for n, p in entries(Path(a.pack)) if p.exists()]
    s, lab = a.size, 14
    rows = (len(items) + a.cols - 1) // a.cols
    sheet = Image.new('RGB', (a.cols * s, rows * (s + lab)), (40, 40, 40))
    d = ImageDraw.Draw(sheet)
    for i, (n, p) in enumerate(items):
        x, y = (i % a.cols) * s, (i // a.cols) * (s + lab)
        im = Image.open(p).convert('RGBA').resize((s, s), Image.LANCZOS)
        bg = Image.new('RGBA', im.size, (40, 40, 40, 255)); bg.alpha_composite(im)
        sheet.paste(bg.convert('RGB'), (x, y + lab))
        d.text((x + 2, y + 1), n, fill=(255, 255, 0))
        if a.guides:
            d.line([(x, y + lab + int(s * 0.12)), (x + s - 1, y + lab + int(s * 0.12))], fill=(0, 255, 255))
            d.line([(x + s // 2, y + lab), (x + s // 2, y + lab + s - 1)], fill=(255, 0, 255))
    sheet.save(a.out)
    print(f'{len(items)} icons -> {a.out}')


if __name__ == '__main__':
    main()
