"""(rt_world, docs/raytracing.md section 15) Camera pan sequence: render frames at FPS Hz over [t0,t1] with RT world off / nearby / full and measure, per frame, the
error against `full` (the reference with the whole level) and the temporal pop (frame-to-frame change of that error).
usage: pan.py EXE OUTDIR STREAM t0 t1 [--fps 20] [--cfg high/medium] [--debug N] [--modes off,nearby,full]"""
import argparse, pathlib, subprocess, sys, json
import numpy as np
from PIL import Image
import os
R = pathlib.Path(os.environ.get('GDL_ROOT') or pathlib.Path(__file__).resolve().parents[2])   # the checkout that holds build/ streams and roms/
STREAMS = {
    'sky': R / 'build/rtgi-evidence/sky.gdlscene',
    'w160': R / 'build/agent_world/stream/world160.gdlscene',
    'castle': R / 'build/trailer-edit/take-castle_4p/game.gdlscene',
    'mount': R / 'build/trailer-edit/take-mount/game.gdlscene',
    'desert': R / 'build/trailer-edit/take-desert/game.gdlscene',
    'forest': R / 'build/trailer-edit/take-forest/game.gdlscene',
    'ice': R / 'build/trailer-edit/take-ice/game.gdlscene',
    'battle': R / 'build/trailer-edit/take-battle/game.gdlscene',
}
ap = argparse.ArgumentParser()
ap.add_argument('exe'); ap.add_argument('out'); ap.add_argument('stream'); ap.add_argument('t0', type=float); ap.add_argument('t1', type=float)
ap.add_argument('--fps', type=float, default=20); ap.add_argument('--cfg', default='high/medium'); ap.add_argument('--debug', default='0')
ap.add_argument('--modes', default='off,nearby,full'); ap.add_argument('--size', default='1280x720'); ap.add_argument('--tag', default=''); ap.add_argument('--aspect', default='16:9'); ap.add_argument('--extra', default='')
a = ap.parse_args()
out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
d, g = a.cfg.split('/')
tag = a.tag or f'{a.stream}_{a.t0:g}'
n_frames = int((a.t1 - a.t0) * a.fps) + 2
frames = {}
for mode in a.modes.split(','):
    pre = out / f'{tag}_{mode}_f'
    for f in out.glob(pre.name + '_*.png'): f.unlink()
    cmd = [str(pathlib.Path(a.exe).resolve()), str(STREAMS[a.stream]), '--disk', str(R / 'roms/gauntdl.img'), '--rate', str(a.fps), '--render',
           f'{a.t0}:{a.t1}', '--size', a.size, '--aspect', a.aspect, '--rt', d, '--rt-gi', g, '--rt-world', mode, '--frames', str(pre),
           '--frames-max', str(n_frames)]
    if a.debug != '0': cmd += ['--rt-debug', a.debug]
    cmd += a.extra.split()
    r = subprocess.run(cmd, capture_output=True, text=True)
    fs = sorted(out.glob(pre.name + '_*.png'))
    frames[mode] = fs
    line = [l.strip() for l in r.stdout.splitlines() if 'ray-traced world' in l]
    print(mode, len(fs), 'frames', line[0][:160] if line else '', flush=True)

def load(p):
    im = Image.open(p).convert('RGB')
    return np.asarray(im.crop((0, 0, im.width, int(im.height * 0.83))), dtype=np.float32)

ref_mode = 'full' if 'full' in frames else list(frames)[-1]
n = min(len(v) for v in frames.values())
res = {}
for mode, fs in frames.items():
    err, diffs, bad, mx, cov, covr = [], [], [], [], [], []
    prev = None
    for k in range(n):
        im = load(fs[k])
        ref = load(frames[ref_mode][k])
        d=np.abs(im - ref).max(axis=2)
        cov.append(float((255-im.mean(axis=2)).mean())); covr.append(float((255-ref.mean(axis=2)).mean()))
        err.append(float(np.abs(im - ref).mean())); bad.append(float((d>6).mean()*100)); mx.append(float(d.max()))
        if prev is not None: diffs.append(float(np.abs(im - prev).mean()))
        prev = im
    diffs = np.array(diffs)
    # pop: change of the frame difference beyond its running median (a camera pan changes the picture smoothly)
    med = np.convolve(np.pad(diffs, 2, mode='edge'), np.ones(5) / 5, mode='valid')[:len(diffs)]
    pop = np.abs(diffs - med)
    res[mode] = {'err_vs_ref_mean': float(np.mean(err)), 'err_vs_ref_max': float(np.max(err)), 'frame_diff_mean': float(diffs.mean()),
                 'pop_max': float(pop.max()), 'pop_p95': float(np.percentile(pop, 95)), 'pop_mean': float(pop.mean()),
                 'bad_step_max': float(np.max(np.abs(np.diff(bad)))) if len(bad)>1 else 0.0, 'err_step_max': float(np.max(np.abs(np.diff(err)))) if len(err)>1 else 0.0, 'cov_ratio_mean': float(np.mean(np.array(cov)/np.maximum(covr,1e-6))), 'cov_ratio_min': float(np.min(np.array(cov)/np.maximum(covr,1e-6))), 'bad_pct_mean': float(np.mean(bad)), 'bad_pct_max': float(np.max(bad)), 'maxpix': float(np.max(mx)), 'bad': [round(b,3) for b in bad], 'err': [round(e, 3) for e in err], 'diffs': [round(x, 3) for x in diffs.tolist()]}
    print(f"{mode}: error vs {ref_mode} mean {np.mean(err):.3f} max {np.max(err):.3f}; frame diff mean {diffs.mean():.3f}; pop max {pop.max():.3f} p95 {np.percentile(pop, 95):.3f} mean {pop.mean():.3f}; covratio mean {np.mean(np.array(cov)/np.maximum(covr,1e-6)):.4f} min {np.min(np.array(cov)/np.maximum(covr,1e-6)):.4f}; step_bad {(np.max(np.abs(np.diff(bad))) if len(bad)>1 else 0):.3f}% step_err {(np.max(np.abs(np.diff(err))) if len(err)>1 else 0):.3f}; px>6 {np.mean(bad):.3f}% max {np.max(bad):.3f}% maxpix {np.max(mx):.0f}")
(out / f'{tag}_pan.json').write_text(json.dumps(res))
