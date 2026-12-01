"""Edge / horizon review loader: renders every gameplay snapshot (build/cinematic-grade-tools/captures.jsonl) headless, with an optional free camera.
usage: render_all.py OUTDIR [--slugs a,b] [--cam R,U,F[,yaw,pitch,roll,zoom]] [--size 960x540] [--sky 2] [--exe EXE]
Camera pose is relative to the snapshot's own camera, in its space: x right, y down(?)/up as the game's view space, z forward; yaw/pitch/roll degrees."""
import argparse, json, os, pathlib, subprocess
R = pathlib.Path(__file__).resolve().parents[2]
ap = argparse.ArgumentParser()
ap.add_argument('out'); ap.add_argument('--slugs', default=''); ap.add_argument('--cam', default='')
ap.add_argument('--size', default='960x540'); ap.add_argument('--sky', default='2'); ap.add_argument('--dd', default='max')
ap.add_argument('--exe', default=str(R / 'build/edgefog/gdl_scene_render.exe')); ap.add_argument('--tag', default='')
a = ap.parse_args()
out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
seen = {}
for line in open(R / 'build/cinematic-grade-tools/captures.jsonl'):
    c = json.loads(line); seen.setdefault(c['slug'], c['file'])
want = [s for s in a.slugs.split(',') if s] or list(seen)
env = dict(os.environ, GDL_SCENE_SKY=a.sky)
for s in want:
    snap = out / (s + '.snap'); snap.write_bytes(bytes(824) + (R / seen[s].replace('\\', '/')).read_bytes())
    cmd = [a.exe, str(snap), '--disk', str(R / 'roms/gauntdl.img'), '--out', str(out / (s + a.tag)),
           '--size', a.size, '--aspect', '16:9', '--msaa', '4', '--aniso', '8', '--no-hud', '--draw-distance', a.dd]
    if a.cam: cmd += ['--cam', a.cam]
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    snap.unlink()
    if 'not available' in r.stderr + r.stdout: print('SKY SHADER FAILED:', [l for l in (r.stderr + r.stdout).splitlines() if 'error' in l][:3])
    print(s, r.returncode, (r.stderr.strip().splitlines() or [''])[-1])
