"""GPU and host cost of the light-source options on RAM snapshots (gdl_scene_render --bench with GDL_SCENE_RT_PROFILE=1).
usage: bench_lights.py EXE MAIN_CHECKOUT OUTDIR [REPS=3] [FRAMES=40] [host]
With `host` as the last word only 2560x1440 runs and no light dump is written: the dump costs 0.3 ms and more of host time per
frame, so the host column of a normal run is the dump's, and the light counts of a `host` run are empty.
Every configuration runs REPS times, interleaved (the GPU is shared with other work); the smallest value of each number is
kept. Columns: lights in the list (all / baked / hero / torch-class with flicker), whole-frame GPU ms (best frame),
the ray-tracing passes (sum of the per-pass medians), of which trace and light grid, and the host time of building the light
list (gather + special effects + scene_light_sources.h)."""
import sys, os, json, re, pathlib, subprocess

exe = str(pathlib.Path(sys.argv[1]).resolve()); R = pathlib.Path(sys.argv[2]); out = pathlib.Path(sys.argv[3]).resolve()
reps = int(sys.argv[4]) if len(sys.argv) > 4 else 3
frames = sys.argv[5] if len(sys.argv) > 5 else '40'
out.mkdir(parents=True, exist_ok=True)
seen = {}
for line in open(R / 'build/cinematic-grade-tools/captures.jsonl'):
    c = json.loads(line); seen.setdefault(c['slug'], c['file'])
scenes = ['battle-h3', 'sky-k1', 'town-g5']
modes = {'rt high': {'GDL_SCENE_RT': 'high'}, 'pt high': {'GDL_SCENE_RT': 'high', 'GDL_SCENE_PT': 'high'}}
variants = {'off': {}, 'baked': {'GDL_SCENE_BAKED_LIGHTS': '1'}, 'hero': {'GDL_SCENE_HERO_LIGHT': '2'}, 'flames': {'GDL_SCENE_LIVING_FLAMES': '1'},
            'all': {'GDL_SCENE_BAKED_LIGHTS': '1', 'GDL_SCENE_HERO_LIGHT': '2', 'GDL_SCENE_LIVING_FLAMES': '1'}}
host_only = sys.argv[-1] == 'host'
plan = [(s, '2560x1440', m, v) for s in scenes for m in modes for v in variants] + ([] if host_only else [(s, '3840x2160', m, v) for s in scenes for m in modes for v in ('off', 'all')])
best = {}
for rep in range(reps):
    for key in plan:
        s, size, m, v = key
        snap = out / 'bench.snap'; snap.write_bytes(bytes(824) + (R / seen[s].replace('\\', '/')).read_bytes())
        dump = out / 'bench.lights.txt'
        if dump.exists(): dump.unlink()
        env = dict(os.environ, GDL_SCENE_RT_PROFILE='1', GDL_SCENE_WARM='20', GDL_SCENE_LIGHTS_STEP='0.0166667', **modes[m], **variants[v])
        if not host_only: env['GDL_SCENE_LIGHTS_DUMP'] = str(dump)
        r = subprocess.run([exe, str(snap), '--disk', str(R / 'roms/gauntdl.img'), '--out', str(out / 'bench'), '--size', size, '--aspect', '16:9', '--msaa', '1', '--aniso', '8',
                            '--no-hud', '--draw-distance', 'max', '--shader-cache', str(out / 'shcache'), '--bench', frames], capture_output=True, text=True, env=env)
        text = r.stdout + r.stderr
        def num(pattern):
            mm = re.search(pattern, text)
            return float(mm.group(1)) if mm else float('nan')
        row = {'gpu': num(r'gpu mean [\d.]+ ms, best ([\d.]+) ms'), 'rt': num(r'rt profile:.*sum of medians ([\d.]+)'), 'trace': num(r'rt profile:.* trace ([\d.]+)'),
               'grid': num(r'rt profile:.*light_grid ([\d.]+)'), 'host': num(r'host_lights ([\d.]+)')}
        counts = {'n': 0, 'baked': 0, 'hero': 0, 'flame': 0}
        if dump.exists():
            for line in open(dump):
                k = line.split()[0] if line.split() else '#'
                if k in ('#', 'src', 'inv'): continue
                counts['n'] += 1
                if k.startswith('baked'): counts['baked'] += 1
                if k == 'hero': counts['hero'] += 1
                if k in ('torch', 'baked_torch'): counts['flame'] += 1
        b = best.setdefault(key, dict(row, **counts))
        for k in row:
            if row[k] == row[k] and not (b[k] <= row[k]): b[k] = row[k]
        b.update(counts)
print('scene      size       mode     variant  lights baked hero torch  frame_gpu  rt_passes  trace  grid   host_lights')
for key in plan:
    b = best[key]
    print('%-10s %-10s %-8s %-7s %6d %5d %4d %5d  %9.3f  %9.3f  %5.3f  %5.3f  %6.4f' % (key + (b['n'], b['baked'], b['hero'], b['flame'], b['gpu'], b['rt'], b['trace'], b['grid'], b['host'])))
json.dump({' | '.join(k): v for k, v in best.items()}, open(out / ('bench_host.json' if host_only else 'bench.json'), 'w'), indent=1)
