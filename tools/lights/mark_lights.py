"""Mark the lights of a frame on its picture (placement review of scene_light_sources.h).
usage: mark_lights.py PICTURE LIGHTS.txt OUT.jpg [--range] [--label]
LIGHTS.txt is what GDL_SCENE_LIGHTS_DUMP=FILE wrote for that frame: one line per light of the ray-traced light list,
  kind  x y (0..1 of the picture)  view depth  range on screen (x picture width)  r g b  energy  range  in_front
Marks: baked light = yellow ring with a cross; baked light sitting in an emitter = orange diamond (a torch: with a dot);
hero light = cyan ring; the game's own emitter light = small magenta square (torch class: red); other lights = small white dot.
--range draws each light's reach (2.5 x range) as a thin circle; --label writes energy and range next to the mark;
--inventory also draws every baked light of the level, in the frame's list or not: a small ring at the source, and for a
light that was lifted off its surface a line down to the centre of the pool it was found in (small square)."""
import sys
from PIL import Image, ImageDraw

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = {a for a in sys.argv[1:] if a.startswith('--')}
    picture, lights, out = args[:3]
    im = Image.open(picture).convert('RGB')
    w, h = im.size
    d = ImageDraw.Draw(im)
    counts = {}
    for line in open(lights):
        p = line.split()
        if p and p[0] == 'src' and '--inventory' in flags:
            ax, ay, az, bx, by, bz = (float(v) for v in p[1:7])
            attached = p[7] == '1'
            counts['inventory'] = counts.get('inventory', 0) + 1
            if az > 0.5 and bz > 0.5 and -0.5 < ax < 1.5 and -0.5 < ay < 1.5:
                c = (255, 140, 20) if attached else (255, 235, 40)
                if not attached:
                    d.line([bx * w, by * h, ax * w, ay * h], fill=c, width=1)
                    d.rectangle([bx * w - 2, by * h - 2, bx * w + 2, by * h + 2], outline=c)
                d.ellipse([ax * w - 4, ay * h - 4, ax * w + 4, ay * h + 4], outline=c, width=1)
            continue
        if not p or p[0] in ('#', 'inv', 'src'):
            continue
        kind = p[0]
        x, y, z, sr, r, g, b, energy, rng, front = (float(v) for v in p[1:11])
        counts[kind] = counts.get(kind, 0) + 1
        if front < 0.5 or not (-0.2 < x < 1.2 and -0.2 < y < 1.2):
            continue
        px, py = x * w, y * h
        if '--range' in flags and kind.startswith(('baked', 'hero')):
            rr = min(sr * 2.5 * w, 4 * w)
            d.ellipse([px - rr, py - rr, px + rr, py + rr], outline=(90, 90, 40) if kind != 'hero' else (40, 90, 90), width=1)
        if kind == 'baked':
            d.ellipse([px - 7, py - 7, px + 7, py + 7], outline=(255, 235, 40), width=2)
            d.line([px - 10, py, px + 10, py], fill=(255, 235, 40), width=1)
            d.line([px, py - 10, px, py + 10], fill=(255, 235, 40), width=1)
        elif kind in ('baked_emitter', 'baked_torch'):
            d.polygon([(px, py - 9), (px + 9, py), (px, py + 9), (px - 9, py)], outline=(255, 140, 20))
            d.polygon([(px, py - 8), (px + 8, py), (px, py + 8), (px - 8, py)], outline=(255, 140, 20))
            if kind == 'baked_torch':
                d.ellipse([px - 2, py - 2, px + 2, py + 2], fill=(255, 140, 20))
        elif kind == 'hero':
            d.ellipse([px - 9, py - 9, px + 9, py + 9], outline=(40, 235, 255), width=2)
        elif kind in ('torch', 'emitter'):
            c = (255, 50, 50) if kind == 'torch' else (255, 60, 255)
            d.rectangle([px - 4, py - 4, px + 4, py + 4], outline=c, width=2)
        else:
            d.ellipse([px - 3, py - 3, px + 3, py + 3], fill=(255, 255, 255))
        if '--label' in flags and kind != 'other':
            d.text((px + 11, py - 6), '%.2f r%.0f' % (energy, rng), fill=(255, 255, 255))
    d.rectangle([0, 0, w, 15], fill=(0, 0, 0))
    d.text((4, 2), '  '.join('%s %d' % kv for kv in sorted(counts.items())), fill=(255, 255, 255))
    im.save(out, quality=88)
    print(out, counts)

main()
