"""Compare make_bosskeys.py turntables with the arcade's boss-key flipbooks.

    python tools/props3d/bosskey_compare.py RENDER_DIR KEY_FRAMES_JSON OUT_DIR [--originals DIR]

KEY_FRAMES_JSON: {"/items/levelA5": [[index, texture_key, w, h, n_dirs], ...], ...} (20+ pictures per pack, in order).
RENDER_DIR/bosskey_<name>/turn_NN.png: N turntable pictures (N a multiple of 20), 64 x 128.
For each key: the best phase (render step offset) for the arcade's picture order, silhouette IoU per picture at the
arcade's 32 x 64, and a sheet: arcade row over model row (4x), every other picture.
"""
import json, sys, glob, os
import numpy as np
from PIL import Image

PACK = {'castle': 'levelA5', 'mount': 'levelB6', 'desert': 'levelC5', 'forest': 'levelD5', 'town': 'levelG5',
        'ice': 'levelI5', 'dream': 'levelJ5', 'sky': 'levelK5'}


def main():
    rd, kf, out = sys.argv[1], sys.argv[2], sys.argv[3]
    orig = sys.argv[sys.argv.index('--originals') + 1] if '--originals' in sys.argv else 'build/hdtex_full/originals'
    frames = json.load(open(kf))
    os.makedirs(out, exist_ok=True)
    report = {}
    sheets = []
    for name, pack in PACK.items():
        files = sorted(glob.glob(os.path.join(rd, f'bosskey_{name}', 'turn_*.png')))
        if not files: continue
        fr = frames['/items/' + pack][:20]
        arc = [Image.open(os.path.join(orig, f'{k}.png')).convert('RGBA') for _, k, *_ in fr]
        A = [np.asarray(a)[..., 3] > 100 for a in arc]
        mod = [Image.open(f).convert('RGBA') for f in files]
        M = [np.asarray(m.resize((32, 64), Image.BOX))[..., 3] > 100 for m in mod]
        n = len(M); step = n // 20
        best = None
        for off in range(n * 2):
            sg = 1 if off < n else -1
            ious = []
            for f in range(20):
                a, m = A[f], M[(off + sg * f * step) % n]
                ious.append((a & m).sum() / max(1, (a | m).sum()))
            s = float(np.mean(ious))
            if best is None or s > best[0]: best = (s, off, ious, sg)
        s, off, ious, sg = best
        report[name] = {'mean_iou': round(s, 3), 'offset': off % n, 'direction': sg, 'n': n, 'iou': [round(x, 2) for x in ious]}
        print(f'{name:7s} mean IoU {s:.3f} dir {sg:+d} offset {off % n}/{n}  min {min(ious):.2f} @ {int(np.argmin(ious))}')
        Z = 3; cols = list(range(0, 20, 2))
        sh = Image.new('RGB', (len(cols) * 32 * Z, 2 * 64 * Z), (38, 38, 56))
        for i, f in enumerate(cols):
            a = arc[f].resize((32 * Z, 64 * Z), Image.BICUBIC)
            m = mod[(off + sg * f * step) % n].resize((32 * Z, 64 * Z), Image.LANCZOS)
            sh.paste(a, (i * 32 * Z, 0), a); sh.paste(m, (i * 32 * Z, 64 * Z), m)
        sh.save(os.path.join(out, f'cmp_{name}.png')); sheets.append(sh)
    json.dump(report, open(os.path.join(out, 'report.json'), 'w'), indent=1)


if __name__ == '__main__': main()
