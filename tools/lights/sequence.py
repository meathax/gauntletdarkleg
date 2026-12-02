"""Consecutive frames from one RAM snapshot with the lights' development clock running, and how much the picture
moves from frame to frame (scene_light_sources.h: flicker, fades and the budgeted inventory need time to pass).
usage: sequence.py EXE SNAPSHOT.bin DISK.img OUTDIR TAG FIRST COUNT [k=v ...] [-- extra tool args]
Frame n of a run is the same whatever the run's length (the renderer is deterministic), so frame n is rendered as the
last frame of a run with GDL_SCENE_WARM=n. Environment: GDL_SCENE_LIGHTS_STEP defaults to 1/60 s.
Prints the mean absolute difference of consecutive pictures (levels of 255, 3D window) and, per kind of light in the
dump, the energy swing, the largest energy step between two frames and the largest wander on screen of its lights."""
import sys, os, pathlib, subprocess
from PIL import Image, ImageChops, ImageStat

exe, snapshot, disk, out, tag, first, count = sys.argv[1:8]
rest = sys.argv[8:]
extra = []
if '--' in rest:
    i = rest.index('--'); extra = rest[i + 1:]; rest = rest[:i]
env = dict(os.environ, GDL_SCENE_LIGHTS_STEP='0.0166667')
size = '960x540'
for kv in rest:
    k, v = kv.split('=', 1)
    if k == 'SIZE': size = v
    else: env[k] = v
out = pathlib.Path(out).resolve(); out.mkdir(parents=True, exist_ok=True)
exe = str(pathlib.Path(exe).resolve())
snap = out / (tag + '.snap'); snap.write_bytes(bytes(824) + pathlib.Path(snapshot).read_bytes())
frames, energy = [], {}
for n in range(int(first), int(first) + int(count)):
    e = dict(env, GDL_SCENE_WARM=str(n), GDL_SCENE_LIGHTS_DUMP=str(out / ('%s_%03d.lights.txt' % (tag, n))))
    name = out / ('%s_%03d' % (tag, n))
    r = subprocess.run([exe, str(snap), '--disk', disk, '--out', str(name), '--size', size, '--aspect', '16:9', '--msaa', '1', '--aniso', '8',
                        '--no-hud', '--draw-distance', 'max', '--shader-cache', str(out / 'shcache')] + extra, capture_output=True, text=True, env=e)
    if r.returncode: print('frame', n, 'failed', (r.stderr or r.stdout)[-300:]); sys.exit(1)
    frames.append(str(name) + '.png')
    if os.path.exists(e['GDL_SCENE_LIGHTS_DUMP']):
        index = 0
        for line in open(e['GDL_SCENE_LIGHTS_DUMP']):
            p = line.split()
            if p and p[0] not in ('#', 'src', 'inv'):
                energy.setdefault((p[0], index), []).append((float(p[8]), float(p[1]), float(p[2])))
                index += 1
snap.unlink()
diffs = []
prev = None
for f in frames:
    im = Image.open(f).convert('RGB')
    im = im.crop((0, 0, im.width, int(im.height * 0.83)))        # the 3D window (the HUD band is empty with --no-hud)
    if prev is not None: diffs.append(sum(ImageStat.Stat(ImageChops.difference(im, prev)).mean) / 3)
    prev = im
print('%s: %d frames, consecutive difference mean %.3f max %.3f' % (tag, len(frames), sum(diffs) / max(1, len(diffs)), max(diffs or [0])))
# per light of the list (the list order is fixed in a still frame): swing of its energy and of its place on screen
kinds = {}
for (kind, index), v in sorted(energy.items()):
    en = [x[0] for x in v]
    swing = 100.0 * (max(en) - min(en)) / max(1e-6, max(en) + min(en))
    step = max(abs(a[0] - b[0]) / max(1e-6, a[0]) for a, b in zip(en and v[1:], v[:-1])) * 100.0 if len(v) > 1 else 0.0
    move = max(max(x[1] for x in v) - min(x[1] for x in v), max(x[2] for x in v) - min(x[2] for x in v))
    kinds.setdefault(kind, []).append((swing, step, move))
for kind, v in sorted(kinds.items()):
    print('  %-14s %2d lights: energy swing +-%.1f %% (largest +-%.1f %%), largest step between frames %.2f %%, largest wander %.4f of the picture' %
          (kind, len(v), sum(x[0] for x in v) / len(v), max(x[0] for x in v), max(x[1] for x in v), max(x[2] for x in v)))
