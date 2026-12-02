"""The same region of several pictures side by side, enlarged (review of one light).
usage: crop_row.py OUT.jpg CX CY HALF_W ZOOM PICTURE [PICTURE ...]
CX, CY: centre in 0..1 of the picture, or KIND `LIGHTS.txt` (hero, torch, baked, ...) to take the first light of that kind
that is on screen in a GDL_SCENE_LIGHTS_DUMP file."""
import sys
from PIL import Image, ImageDraw

out, cx, cy, half, zoom = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), float(sys.argv[5])
pictures = sys.argv[6:]
if not cx.replace('.', '').isdigit():      # a kind of light: the first one of the dump that is on screen
    for l in open(cy):
        q = l.split()
        if q and q[0].startswith(cx) and q[0] not in ('#', 'src', 'inv') and 0.1 < float(q[1]) < 0.9 and 0.1 < float(q[2]) < 0.7 and float(q[3]) > 0:
            cx, cy = q[1:3]
            break
cx, cy = float(cx), float(cy)
tiles = []
for p in pictures:
    im = Image.open(p).convert('RGB')
    x, y = int(cx * im.width), int(cy * im.height)
    x0 = min(max(0, x - half), im.width - 2 * half); y0 = min(max(0, y - half * 9 // 16), im.height - half * 9 // 8)
    t = im.crop((x0, y0, x0 + 2 * half, y0 + half * 9 // 8)).resize((int(2 * half * zoom), int(half * 9 // 8 * zoom)), Image.LANCZOS)
    name = p.replace('\\', '/').split('/')[-1].rsplit('.', 1)[0]
    d = ImageDraw.Draw(t); d.rectangle([0, 0, 8 + 7 * len(name), 14], fill=(0, 0, 0)); d.text((4, 2), name, fill=(255, 255, 80))
    tiles.append(t)
sheet = Image.new('RGB', (sum(t.width for t in tiles), max(t.height for t in tiles)))
x = 0
for t in tiles:
    sheet.paste(t, (x, 0)); x += t.width
sheet.save(out, quality=88)
print(out, sheet.size)
