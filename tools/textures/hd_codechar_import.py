"""Import externally painted 9:16 code-character portraits (2026-12-02).

Finds the panel strip in the 9:16 image (finalize_panel's search: best match of the top 15% against the empty P1
panel, around the centred 7:20 window) and saves it at its NATIVE resolution as raw/<id>_<tag>.png, so the
4x finish (hd_codechar_finish.py <id>=<tag>) works from real pixels instead of a pre-stretched copy.
The source files are kept under build/selart_new/external/.
  python -I tools/textures/hd_codechar_import.py --tag ag ga2=PATH css=PATH ...
"""
import argparse, shutil
from pathlib import Path
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SEL = ROOT / 'build/selart_new'


def strip_box(gen, bg):
    gw, gh = gen.size
    tw = round(gh * 896 / 2560); top = round(gh * 0.15); ex = (gw - tw) // 2
    ref = np.asarray(bg.resize((tw, gh), Image.LANCZOS), np.float32)[:top]
    g = np.asarray(gen, np.float32)
    best = None
    for x0 in range(max(0, ex - 10), min(gw - 10, ex + 11)):
        for w in range(tw - 10, tw + 11):
            if x0 + w > gw:
                continue
            c = np.asarray(Image.fromarray(g[:top, x0:x0 + w].astype(np.uint8)).resize((tw, top), Image.LANCZOS), np.float32)
            d = float(np.abs(c - ref).mean())
            if best is None or d < best[0]:
                best = (d, x0, w)
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--tag', default='ag')
    ap.add_argument('pairs', nargs='+')
    a = ap.parse_args()
    bg = Image.open(SEL / 'inputs/bg_p1_yel.png').convert('RGB')
    (SEL / 'external').mkdir(exist_ok=True)
    for p in a.pairs:
        d, src = p.split('=', 1)
        keep = SEL / 'external' / f'{d}_{a.tag}_9x16{Path(src).suffix}'
        if Path(src).resolve() != keep.resolve():
            shutil.copyfile(src, keep)
        gen = Image.open(keep).convert('RGB')
        mae, x0, w = strip_box(gen, bg)
        gen.crop((x0, 0, x0 + w, gen.height)).save(SEL / 'raw' / f'{d}_{a.tag}.png')
        print(f'{d}: strip x={x0}..{x0 + w} of {gen.width} (w {w}, top MAE {mae:.1f}) -> raw/{d}_{a.tag}.png', flush=True)


if __name__ == '__main__':
    main()
