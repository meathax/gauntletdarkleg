"""Review sheet: render (fit) + candidate panels at full height. python -I cand_sheet.py OUT id [id ...]"""
import sys, glob
from pathlib import Path
from PIL import Image, ImageDraw
R = Path('build/selart_new/raw'); B = Path('portraits_base/code_characters')
H, W = 900, 315
rows = []
for d in sys.argv[2:]:
    ims = []
    rf = sorted(B.glob(f'*-{d}.png'))
    if rf:
        r = Image.open(rf[0]).convert('RGBA'); r.thumbnail((W, H)); c = Image.new('RGB', (W, H), (40, 40, 48)); c.paste(r, ((W - r.width) // 2, (H - r.height) // 2), r); ims.append((c, d))
    for f in sorted(R.glob(f'{d}_q_s*.png')):
        ims.append((Image.open(f).convert('RGB').resize((W, H), Image.LANCZOS), f.stem))
    rows.append(ims)
n = max(len(r) for r in rows); out = Image.new('RGB', (W * n, H * len(rows)), 'black'); dr = ImageDraw.Draw(out)
for y, r in enumerate(rows):
    for x, (im, t) in enumerate(r):
        out.paste(im, (x * W, y * H)); dr.text((x * W + 4, y * H + 4), t, fill='yellow')
out.save(sys.argv[1], quality=85)
