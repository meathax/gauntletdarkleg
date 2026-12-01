"""sheet.py OUT.jpg IMG... [--cols 2] [--w 960]: labelled contact sheet."""
import sys, pathlib
from PIL import Image, ImageDraw
args = [x for x in sys.argv[1:]]; cols = 2; w = 960
if '--cols' in args: i = args.index('--cols'); cols = int(args[i+1]); del args[i:i+2]
if '--w' in args: i = args.index('--w'); w = int(args[i+1]); del args[i:i+2]
out, imgs = args[0], args[1:]
ims = []
for p in imgs:
    im = Image.open(p).convert('RGB'); h = int(im.height * w / im.width); im = im.resize((w, h), Image.LANCZOS)
    ImageDraw.Draw(im).text((6, 4), pathlib.Path(p).stem, fill=(255, 255, 0)); ims.append(im)
rows = (len(ims) + cols - 1) // cols; h = ims[0].height
sh = Image.new('RGB', (w * cols, h * rows))
for i, im in enumerate(ims): sh.paste(im, ((i % cols) * w, (i // cols) * h))
sh.save(out, quality=85)
