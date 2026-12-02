"""Contact sheet of lighting-mood renders: one row per snapshot, one column per tag (for example arcade | moody | dark).

usage: mood_sheet.py OUT.jpg DIR --slugs a,b,c --tags _arcade,_moody,_dark [--w 420] [--max-kb 390] [--crop-hud]
The picture of slug S and tag T is DIR/S T .png. The JPEG quality is lowered until the file is under --max-kb.
"""
import argparse, io, pathlib
from PIL import Image, ImageDraw

ap = argparse.ArgumentParser()
ap.add_argument("out"); ap.add_argument("dir"); ap.add_argument("--slugs", required=True); ap.add_argument("--tags", required=True)
ap.add_argument("--w", type=int, default=420); ap.add_argument("--max-kb", type=int, default=390); ap.add_argument("--crop-hud", action="store_true")
a = ap.parse_args()
slugs, tags = a.slugs.split(","), a.tags.split(",")
cells = []
for s in slugs:
    for t in tags:
        im = Image.open(pathlib.Path(a.dir) / f"{s}{t}.png").convert("RGB")
        if a.crop_hud:
            im = im.crop((0, 0, im.width, int(im.height * 5 / 6)))      # the HUD strip (hidden) is the bottom sixth
        h = int(im.height * a.w / im.width)
        im = im.resize((a.w, h), Image.LANCZOS)
        d = ImageDraw.Draw(im)
        label = f"{s} {t.strip('_')}"
        d.rectangle((0, 0, 7 * len(label) + 8, 14), fill=(0, 0, 0))
        d.text((4, 2), label, fill=(255, 255, 0))
        cells.append(im)
h = cells[0].height
sheet = Image.new("RGB", (a.w * len(tags), h * len(slugs)))
for i, im in enumerate(cells):
    sheet.paste(im, ((i % len(tags)) * a.w, (i // len(tags)) * h))
q = 88
while True:
    buf = io.BytesIO()
    sheet.save(buf, "JPEG", quality=q)
    if buf.tell() <= a.max_kb * 1024 or q <= 40:
        break
    q -= 4
pathlib.Path(a.out).parent.mkdir(parents=True, exist_ok=True)
pathlib.Path(a.out).write_bytes(buf.getvalue())
print(a.out, f"{buf.tell() // 1024} KB q{q}")
