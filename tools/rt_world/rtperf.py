"""A/B of the ray-traced passes (acceleration structures, trace, denoise, composite; GPU ms from gdl_scene_play's own timestamps)
between builds on the stream scenes, alternating runs, min over repetitions (the machine is shared: contention only adds).
python -I rtperf.py OUT.json size reps gi scene,scene name=builddir ...   (build=NAME=DIR with gdl_scene_play.exe; GDL_ROOT = checkout with build/ streams and roms/)"""
import json, pathlib, re, subprocess, sys, os, statistics
W = pathlib.Path(__file__).resolve().parent
import os
D = pathlib.Path(os.environ.get('GDL_ROOT') or W.parents[1])   # the checkout that holds build/ streams and roms/
STREAMS = {'sky': 'build/rtgi-evidence/sky.gdlscene', 'castle': 'build/trailer-edit/take-castle_4p/game.gdlscene', 'mount': 'build/trailer-edit/take-mount/game.gdlscene'}
SCENES = {'sky_deck': ('sky', 127.0), 'sky_combat': ('sky', 145.0), 'dungeon_torch': ('castle', 62.0), 'treasury': ('castle', 159.0), 'lava_cavern': ('mount', 142.4)}
out, size, reps, gi, scenes = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4], sys.argv[5].split(',')
builds = [b.split('=') for b in sys.argv[6:]]
res = {}
pat = re.compile(r'acceleration structures ([\d.]+) / ([\d.]+), trace ([\d.]+) / ([\d.]+), denoise ([\d.]+) / ([\d.]+), composite ([\d.]+) / ([\d.]+); instances mean (\d+)')
for sc in scenes:
    stream, t1 = SCENES[sc]
    runs = {n: [] for n, _ in builds}
    for rep in range(reps):
        for n, dirn in builds:
            env = {k: v for k, v in os.environ.items() if not k.startswith('GDL_')}
            env['GDL_SCENE_RT_CHURN'] = '1'
            cmd = [str(pathlib.Path(dirn) / 'gdl_scene_play.exe'), str(D / STREAMS[stream]), '--disk', str(D / 'roms/gauntdl.img'), '--rate', '60', '--render', f'{t1 - 2.0:.3f}:{t1:.3f}',
                   '--size', size, '--aspect', '16:9', '--rt', 'high', '--rt-gi', gi]
            r = subprocess.run(cmd, capture_output=True, text=True, env=env)
            m = pat.search(r.stdout)
            ch = re.search(r'per displayed frame: mean ([\d.]+), 99th ([\d.]+), max (\d+); frames with a change ([\d.]+)%', r.stdout)
            if m:
                v = [float(x) for x in m.groups()]
                runs[n].append({'as': v[0], 'trace': v[2], 'denoise': v[4], 'composite': v[6], 'rt_total': v[0] + v[2] + v[4] + v[6], 'instances': v[8],
                                'churn_mean': float(ch.group(1)) if ch else None, 'churn_frames_pct': float(ch.group(4)) if ch else None})
    for n, _ in builds:
        rr = runs[n]
        if not rr:
            continue
        best = min(rr, key=lambda x: x['rt_total'])
        res[f'{sc}|{n}'] = {'best': best, 'rt_total_all': [x['rt_total'] for x in rr], 'as_all': [x['as'] for x in rr]}
        print(sc, n, 'rt_total min %.3f (all %s) as %.3f trace %.3f denoise %.3f comp %.3f inst %.0f churn %s' % (best['rt_total'], [round(x['rt_total'], 2) for x in rr], best['as'], best['trace'], best['denoise'], best['composite'], best['instances'], best['churn_mean']), flush=True)
    pathlib.Path(out).write_text(json.dumps(res, indent=1))
