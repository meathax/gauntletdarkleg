"""Edge screening: renders every gameplay snapshot from several look-out cameras and scores hard black-void boundaries.
usage: screen.py OUTDIR [--slugs a,b] [--size 480x270] [--env K=V ...] [--keep]
Writes OUTDIR/scores.csv (slug, view, void_frac, hard_edge_px_frac) and keeps PNGs of views whose hard_edge fraction exceeds --flag."""
import argparse, json, os, pathlib, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from PIL import Image
R = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument('out'); ap.add_argument('--slugs', default=''); ap.add_argument('--size', default='480x270')
ap.add_argument('--env', nargs='*', default=[]); ap.add_argument('--flag', type=float, default=0.002)
ap.add_argument('--exe', default=str(R / 'build/edgefog/gdl_scene_render.exe')); ap.add_argument('--jobs', type=int, default=4)
ap.add_argument('--views', default='')
a = ap.parse_args()
out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
VIEWS = {'px': '150,0,0', 'nx': '-150,0,0', 'pf': '0,0,150', 'nf': '0,0,-150',
         'h0': '0,-25,-30,0,-8', 'h90': '0,-25,-30,90,-8', 'h180': '0,-25,-30,180,-8', 'h270': '0,-25,-30,270,-8'}
if a.views: VIEWS = {k: v for k, v in VIEWS.items() if k in a.views.split(',')}
seen = {}
for line in open(R / 'build/cinematic-grade-tools/captures.jsonl'):
    c = json.loads(line); seen.setdefault(c['slug'], c['file'])
want = [s for s in a.slugs.split(',') if s] or [s for s in seen if not s.startswith('test')]
env = dict(os.environ, GDL_SCENE_SKY='2'); env.update(dict(e.split('=', 1) for e in a.env))
rows = []

def score(png):
    im = np.asarray(Image.open(png).convert('RGB')).astype(np.int16)[:224]  # bottom sixth of the tool output is a black letterbox
    lum = (im[..., 0] * 3 + im[..., 1] * 6 + im[..., 2]) // 10
    void = lum < 10
    bright = lum > 45
    # hard boundary: void pixel with bright neighbour 1px away (any of 4 directions)
    nb = np.zeros_like(void)
    nb[1:] |= bright[:-1]; nb[:-1] |= bright[1:]; nb[:, 1:] |= bright[:, :-1]; nb[:, :-1] |= bright[:, 1:]
    return void.mean(), (void & nb).mean()

def job(s):
    snap = out / (s + '.snap')
    snap.write_bytes(bytes(824) + (R / seen[s].replace('\\', '/')).read_bytes())
    res = []
    for v, cam in VIEWS.items():
        pre = out / f'{s}_{v}'
        r = subprocess.run([a.exe, str(snap), '--disk', str(R / 'roms/gauntdl.img'), '--out', str(pre), '--size', a.size, '--aspect', '16:9',
                            '--msaa', '4', '--aniso', '8', '--no-hud', '--draw-distance', 'max', '--cam', cam],
                           capture_output=True, text=True, env=env)
        png = pathlib.Path(str(pre) + '.png')
        if not png.exists(): res.append((s, v, -1, -1)); continue
        vf, he = score(png)
        res.append((s, v, vf, he))
        if he <= a.flag: png.unlink()
    snap.unlink()
    return res

with ThreadPoolExecutor(a.jobs) as ex:
    for r in ex.map(job, want):
        rows += r
        print(' '.join(f'{v}:{he*1000:.1f}' for _, v, vf, he in r), '<-', r[0][0], flush=True)
with open(out / 'scores.csv', 'w') as f:
    f.write('slug,view,void,hard\n')
    for s, v, vf, he in rows: f.write(f'{s},{v},{vf:.4f},{he:.5f}\n')
