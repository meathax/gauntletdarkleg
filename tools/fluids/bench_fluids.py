"""GPU cost of the fluid options per scene, water_quality level, size and ray-tracing setting (agent "fluids").

  python -I tools/fluids/bench_fluids.py --exe-dir build/DIR --out OUT.json [--scenes a,b] [--levels off,standard,enhanced,ultra]
         [--sizes 2560x1440,3840x2160] [--rt off,medium] [--frames 120] [--reps 3] [--base-exe-dir DIR]

DIR holds gdl_scene_render.exe (runtime/scene_render standalone build). The scenes are the fluid bench set below: RAM dumps of
build/cinematic-grade-states found by tools/fluids/scan_fluids.py, one or two per fluid type. Every run writes a
GDL_SCENE_GPU_PASSES log; the value is the median frame GPU time of --bench N frames after the first 10, of the smallest repetition
(repetitions are interleaved over the levels so that a busy GPU hits all alike). Reads the pass summariser of tools/perf.
"""
import argparse, json, os, subprocess, sys, tempfile, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT.parents[2] if ROOT.parent.name == 'worktrees' else ROOT
sys.path.insert(0, str(MAIN / 'tools' / 'perf'))
from gpu_passes import summarise  # noqa: E402

DUMPS = MAIN / 'build' / 'cinematic-grade-states'
# fluid bench set: name -> RAM dump (what it shows is in docs/NEXTGEN_OPTIONS_fluids.md section 2)
SCENES = {
    'swamp_water': 'forest/ram/t_48.bin',          # translucent water proper (class 8): swamp, posts, planks
    'web_water': 'web-review/ram/t_62.bin',        # translucent water over wide flat ground (the web level)
    'river_town': 'town/ram/t_184.bin',            # opaque river (WATER, RIVERNEW3): t_40 has no river on screen
    'murky_pool': 'mount/ram/t_176.bin',           # opaque scrolling pool (MURKYWATERNEW) and lava object
    'lava_pit': 'hell/ram/t_64.bin',               # lava pit with heat haze volumes
    'lava_temple': 'temple/ram/t_64.bin',          # lava and tiles in the altar hall
    'lava_battle': 'battle/ram/t_88.bin',          # lava floor of the fortress
    'ice_floor': 'ice/ram/t_80.bin',               # frozen floor and walls
    'ice_pool': 'ice/ram/t_88.bin',                # frozen pool, ice walls
}


def gpu_busy():
    try:
        r = subprocess.run(['nvidia-smi', '--query-gpu=utilization.gpu', '--format=csv,noheader,nounits'], capture_output=True, text=True, timeout=10)
        return int(r.stdout.strip().splitlines()[0])
    except Exception:
        return 0


def wait_idle(limit=30, seconds=120):
    t0 = time.time()
    while time.time() - t0 < seconds and gpu_busy() > limit:
        time.sleep(2.0)


def run(exe_dir, scene, level, size, rt, frames, work):
    wait_idle()
    env = {k: v for k, v in os.environ.items() if not k.startswith('GDL_')}
    env.update({'GDL_SCENE_MATERIALS': '1', 'GDL_SCENE_MATERIAL_MAPS': 'standard', 'GDL_SCENE_MATERIAL_PACK': str(MAIN / 'materials' / 'materials.gdlmat')})
    if level != 'off':
        env['GDL_SCENE_WATER_QUALITY'] = level
    if rt != 'off':
        env['GDL_SCENE_RT'] = rt
    log = Path(tempfile.mktemp(suffix='.csv', dir=work))
    env['GDL_SCENE_GPU_PASSES'] = str(log)
    snap = Path(work) / (scene + '.snap')
    if not snap.exists():
        snap.write_bytes(bytes(824) + (DUMPS / SCENES[scene]).read_bytes())
    cmd = [str(Path(exe_dir) / 'gdl_scene_render.exe'), str(snap), '--disk', str(MAIN / 'roms' / 'gauntdl.img'), '--size', size, '--aspect', '16:9',
           '--out', str(Path(work) / 'x'), '--bench', str(frames)]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace', cwd=str(MAIN), env=env)
    if r.returncode != 0 or not log.exists():
        return None
    s = summarise(log, skip=10)
    log.unlink(missing_ok=True)
    return s['total']['median']


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe-dir', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--scenes', default=','.join(SCENES))
    ap.add_argument('--levels', default='off,standard,enhanced,ultra')
    ap.add_argument('--sizes', default='2560x1440,3840x2160')
    ap.add_argument('--rt', default='off')
    ap.add_argument('--frames', type=int, default=120)
    ap.add_argument('--reps', type=int, default=3)
    a = ap.parse_args()
    work = Path(tempfile.mkdtemp(prefix='gdl_fluids_', dir=str(ROOT / 'build')))
    out = Path(a.out)
    results = json.loads(out.read_text()) if out.exists() else {}
    try:
        for rt in a.rt.split(','):
            for size in a.sizes.split(','):
                for scene in a.scenes.split(','):
                    vals = {lv: [] for lv in a.levels.split(',')}
                    for _ in range(a.reps):
                        for lv in vals:
                            v = run(a.exe_dir, scene, lv, size, rt, a.frames, work)
                            if v is not None:
                                vals[lv].append(v)
                    for lv, v in vals.items():
                        key = f'{size}|rt_{rt}|{scene}|{lv}'
                        results[key] = {'gpu_median_ms': min(v) if v else None, 'reps': v}
                    print(size, 'rt', rt, scene, {lv: (round(min(v), 3) if v else None) for lv, v in vals.items()}, flush=True)
                    out.write_text(json.dumps(results, indent=1))
    finally:
        for f in work.glob('*'):
            f.unlink()
        work.rmdir()


if __name__ == '__main__':
    main()
