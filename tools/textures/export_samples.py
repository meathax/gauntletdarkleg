"""Extract original texture samples from a retained scene snapshot for SR comparison."""
import argparse
import json
import sys
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/scene_export'))
from export_scene import Snap, Textures, G_MODEL_BASE

p = argparse.ArgumentParser()
p.add_argument('--snapshot', type=Path, required=True)
p.add_argument('--disk', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
a = p.parse_args()
s = Snap(a.snapshot)
t = Textures(s, a.disk)
a.out.mkdir(parents=True, exist_ok=True)
rows = []
for m in range(t.nmodels):
    base = s.u32(G_MODEL_BASE + 4*m)
    if not s.ok(base, 0x68):
        continue
    name = t.model_name(m)
    # Keep originals for inspection; classification must precede a production pack.
    count = min(s.i32(base + 0x64), 4096)
    images = []
    for i in range(count):
        tid = (m << 16) | i
        value = t.rgba(tid)
        if value is None:
            continue
        w, h, rgba = value
        image = Image.frombytes('RGBA', (w,h), rgba)
        filename = f'{m:02d}_{i:04d}.png'
        image.save(a.out / filename)
        rows.append(dict(file=filename, model_name=name, **t.info(tid)))
        images.append((filename,image))
    for page in range(0,len(images),80):
        subset = images[page:page+80]
        sheet = Image.new('RGB',(1000,((len(subset)+9)//10)*120),(35,35,40))
        draw = ImageDraw.Draw(sheet)
        for n,(filename,im) in enumerate(subset):
            x,y=(n%10)*100,(n//10)*120
            im.thumbnail((96,96),Image.Resampling.NEAREST)
            sheet.paste(im,(x,y),im)
            draw.text((x,y+98),filename,fill='white')
        sheet.save(a.out / f'contact_{m:02d}_{page//80}.png')
    print(m,name,len(images),flush=True)
(a.out/'manifest.json').write_text(json.dumps(dict(snapshot=str(a.snapshot),textures=rows,errors=dict(t.errors)),indent=2),encoding='utf-8')
