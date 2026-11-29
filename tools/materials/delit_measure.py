"""Measurements behind the de-lit albedo defaults (docs/NEXTGEN_OPTIONS_delit.md section 3).

python -I tools/materials/delit_measure.py DIR scene[,scene...]  [--view 0.83]
Reads DIR/<scene>_{arcade,arcade_nolm,rt_emit_off,rt_emit,rt_high_off,rt_high}.png (delit_gallery.py) and prints, over the
3D view of the light-mapped pixels (where the light map changes the picture):
  L       baked light = arcade / arcade without light maps (linear luminance)
  E       ray-traced emitted light added by the composite (debug view 5), linear
  corr    Pearson correlation of L and E / base (does the traced light land where the baked light already is?)
  share   share of the emitted energy that lands on pixels whose baked light is above 0.6
  clip    share of 3D-view pixels at >= 250 of 255 in any channel
"""
import argparse, pathlib
import numpy as np
from PIL import Image


def lin(p, view):
    a = np.asarray(Image.open(p).convert('RGB'), np.float64) / 255.0
    a = a[: int(a.shape[0] * view)]
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def luma(a):
    return a @ np.array([0.2126, 0.7152, 0.0722])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir'); ap.add_argument('scenes'); ap.add_argument('--view', type=float, default=0.83)
    a = ap.parse_args()
    d = pathlib.Path(a.dir)
    print('scene | lm px | corr(L, E/base) | emitted on L>0.6, auto off -> on | mean luma vs arcade off / on | clipped px arcade / off / on')
    for s in a.scenes.split(','):
        f = lambda k: d / f'{s}_{k}.png'
        A, N = luma(lin(f('arcade'), a.view)), luma(lin(f('arcade_nolm'), a.view))
        E0, E1 = luma(lin(f('rt_emit_off'), a.view)), luma(lin(f('rt_emit'), a.view))
        H0, H1 = lin(f('rt_high_off'), a.view), lin(f('rt_high'), a.view)
        m = (N > 0.01) & (A < N * 0.98)
        L = np.clip(A[m] / N[m], 0, 2)
        irr = E0[m] / np.maximum(N[m], 0.01)
        corr = np.corrcoef(L, irr)[0, 1] if m.sum() > 10 else float('nan')
        hi = L > 0.6
        sh0 = E0[m][hi].sum() / max(E0[m].sum(), 1e-9)
        sh1 = E1[m][hi].sum() / max(E1[m].sum(), 1e-9)
        rel0, rel1 = luma(H0).mean() / A.mean(), luma(H1).mean() / A.mean()
        raw = lambda p: np.asarray(Image.open(p).convert('RGB'))[: int(Image.open(p).height * a.view)]
        clip = lambda p: (raw(p) >= 250).any(-1).mean()
        print(f'{s} | {m.mean():.2f} | {corr:.2f} | {sh0:.2f} -> {sh1:.2f} (emitted total on lm px {E1[m].sum() / max(E0[m].sum(), 1e-9):.2f}x) | '
              f'{rel0:.3f} / {rel1:.3f} | {clip(f("arcade")):.4f} / {clip(f("rt_high_off")):.4f} / {clip(f("rt_high")):.4f}')


if __name__ == '__main__':
    main()
