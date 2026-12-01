"""Resize a code character inside its approved painting so it matches the others' height (2026-12-02: Sumner ~15% small).
The painted frame and PLAYER header are inpainted away first (they would otherwise be scaled into ghost curls);
hd_codechar_variants.py puts the real frame and header back on top afterwards.
  python -I tools/textures/hd_codechar_rescale.py sum --scale 1.17 --anchor 0.92
Writes build/selart_new/approved/<id>_p1.png and points the manifest at it (the old source is kept).
"""
import argparse, json
from pathlib import Path
import cv2
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SEL = ROOT / 'build/selart_new'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('id'); ap.add_argument('--scale', type=float, required=True)
    ap.add_argument('--anchor', type=float, default=0.92, help='fixed row as a fraction of the height (the feet line)')
    a = ap.parse_args()
    mf = SEL / 'code_characters_manifest.json'; man = json.loads(mf.read_text(encoding='utf-8'))
    e = next(x for x in man if x['id'] == a.id)
    src = np.asarray(Image.open(e['p1_output_path']).convert('RGB').resize((896, 2560), Image.LANCZOS))
    H, W = src.shape[:2]
    pan = np.asarray(Image.open(SEL / 'inputs/bg_p1_yel.png').convert('RGB'), np.float32)
    mx, mn = pan.max(-1), pan.min(-1)
    frame = ((mx > 110) & ((mx - mn) < 0.3 * mx + 12)).astype(np.uint8)
    frame[:, :28] = 1; frame[:, W - 30:] = 1
    s = src.astype(np.float32); yellow = ((s[..., 0] > 150) & (s[..., 1] > 140) & (s[..., 2] < 90)).astype(np.uint8)
    yellow[int(0.13 * H):] = 0                                           # only the PLAYER header text
    hole = cv2.dilate(np.maximum(frame, yellow), np.ones((25, 25), np.uint8))
    clean = cv2.inpaint(np.ascontiguousarray(src[..., ::-1]), hole * 255, 9, cv2.INPAINT_TELEA)[..., ::-1]
    k, cy, cx = a.scale, a.anchor * H, W / 2
    M = np.float32([[k, 0, cx - k * cx], [0, k, cy - k * cy]])
    out = cv2.warpAffine(np.ascontiguousarray(clean[..., ::-1]), M, (W, H), flags=cv2.INTER_LANCZOS4,
                         borderMode=cv2.BORDER_REFLECT)[..., ::-1]
    dst = SEL / 'approved' / f'{a.id}_p1.png'; dst.parent.mkdir(exist_ok=True)
    keep = SEL / 'approved' / f'{a.id}_p1_before_rescale.png'
    if not keep.exists():
        Image.fromarray(src).save(keep)
    Image.fromarray(out).save(dst, optimize=True)
    e['p1_output_path'] = str(dst); e['notes'] = (e.get('notes', '') + f' | rescaled x{k} about row {a.anchor}').strip(' |')
    tmp = mf.with_suffix('.tmp'); tmp.write_text(json.dumps(man, indent=2, ensure_ascii=False), encoding='utf-8'); tmp.replace(mf)
    print('rescaled', a.id, k)


if __name__ == '__main__':
    main()
