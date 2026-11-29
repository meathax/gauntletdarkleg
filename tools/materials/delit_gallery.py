"""Renders the eight standard scenes for the de-lit albedo review and measures them (docs/NEXTGEN_OPTIONS_delit.md).

python -I tools/materials/delit_gallery.py --play EXE --render EXE --out DIR [--size 2560x1440] [--configs a,b] [--scenes a,b]
                                           [--env KEY=VALUE ...] [--tag NAME]

Streams (gdl_scene_play, static view: one capture shown ~120 times, the last of `--frames` pictures is kept) and RAM snapshots
(gdl_scene_render with GDL_SCENE_WARM so the temporal ray-tracing history settles). Writes DIR/<scene>_<config>[_tag].png.
"""
import argparse, os, pathlib, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
STREAMS = {'sky': 'build/rtgi-evidence/sky.gdlscene', 'castle': 'build/trailer-edit/take-castle_4p/game.gdlscene',
           'mount': 'build/trailer-edit/take-mount/game.gdlscene'}
STREAM_SCENES = {'sky_deck': ('sky', 127.0), 'sky_combat': ('sky', 145.0), 'dungeon_torch': ('castle', 62.0),
                 'treasury': ('castle', 159.0), 'lava_cavern': ('mount', 142.4)}
# RAM snapshots: 824 zero bytes + the RAM image of build/cinematic-grade-states (castle-a2, ice-i2, temple-e2)
SNAP_SCENES = {'castle': 'build/cinematic-grade-states/castle/ram/t_96.bin', 'ice': 'build/cinematic-grade-states/ice/ram/t_88.bin',
               'temple': 'build/cinematic-grade-states/temple/ram/t_64.bin'}
CONFIGS = {   # name -> (play args, renderer environment)
    'arcade': ([], {}),
    'arcade_nolm': (['--no-lightmaps'], {}),          # measurement: base texels without the baked light
    'rt_high_off': (['--rt', 'high'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_DELIT': 'off'}),
    'rt_high': (['--rt', 'high'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_DELIT': 'auto'}),
    'rt_high_strong': (['--rt', 'high'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_DELIT': 'strong'}),
    'pt_high_off': (['--rt', 'high', '--pt', 'high'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_PT': 'high', 'GDL_SCENE_DELIT': 'off'}),
    'pt_high': (['--rt', 'high', '--pt', 'high'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_PT': 'high', 'GDL_SCENE_DELIT': 'auto'}),
    'pt_high_strong': (['--rt', 'high', '--pt', 'high'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_PT': 'high', 'GDL_SCENE_DELIT': 'strong'}),
    # debug view 5: the emitted (dynamic + emissive-surface) light alone, as the composite adds it
    'rt_emit_off': (['--rt', 'high', '--rt-debug', '5'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_DELIT': 'off'}),
    'rt_emit': (['--rt', 'high', '--rt-debug', '5'], {'GDL_SCENE_RT': 'high', 'GDL_SCENE_DELIT': 'auto'}),
}
RATE = 7200
WARM = 150


def run(cmd, env):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding='utf-8', errors='replace', cwd=str(ROOT), env=env)
    if r.returncode != 0:
        raise SystemExit(f'failed: {" ".join(map(str, cmd))}\n{r.stdout[-1500:]}\n{r.stderr[-1500:]}')
    return r.stdout + r.stderr


def base_env(extra):
    env = {k: v for k, v in os.environ.items() if not k.startswith('GDL_SCENE_')}
    env.update(extra)
    return env


def render_stream(exe, scene, cfg, size, out, extra_env, frames=4):
    stream, t1 = STREAM_SCENES[scene]
    n = WARM + frames
    t0 = t1 - n / RATE
    args, env = CONFIGS[cfg]
    prefix = out.with_suffix('')
    for f in prefix.parent.glob(prefix.name + '_0*.png'):
        f.unlink()
    rt_debug = '--rt-debug' in args
    cmd = [exe, ROOT / STREAMS[stream], '--disk', ROOT / 'roms/gauntdl.img', '--rate', RATE, '--no-interp', '--render', f'{t0:.4f}:{t1:.4f}',
           '--size', size, '--aspect', '16:9', '--frames', prefix, '--frames-from', f'{t1 - frames / RATE - 0.0005:.4f}',
           '--frames-max', frames] + args
    log = run(cmd, base_env({**env, **extra_env}))
    pics = sorted(prefix.parent.glob(prefix.name + '_0*.png'))
    if not pics:
        raise SystemExit(f'no frames for {scene} {cfg}\n{log[-800:]}')
    pics[-1].replace(out)
    for f in pics[:-1]:
        f.unlink()
    return log


def render_snap(exe, scene, cfg, size, out, extra_env, work):
    snap = work / f'{scene}.snap'
    if not snap.exists():
        snap.write_bytes(bytes(824) + (ROOT / SNAP_SCENES[scene]).read_bytes())
    args, env = CONFIGS[cfg]
    cmd = [exe, snap, '--disk', ROOT / 'roms/gauntdl.img', '--size', size, '--aspect', '16:9', '--out', out.with_suffix('')]
    e = {**env, **extra_env, 'GDL_SCENE_WARM': '60'}
    return run(cmd, base_env(e))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--play', required=True); ap.add_argument('--render', required=True); ap.add_argument('--out', required=True)
    ap.add_argument('--size', default='2560x1440')
    ap.add_argument('--configs', default='arcade,rt_high_off,rt_high,pt_high_off,pt_high')
    ap.add_argument('--scenes', default=','.join(list(STREAM_SCENES) + list(SNAP_SCENES)))
    ap.add_argument('--env', action='append', default=[])
    ap.add_argument('--tag', default='')
    ap.add_argument('--skip-existing', action='store_true')
    a = ap.parse_args()
    a.play, a.render = (str(pathlib.Path(x).resolve()) for x in (a.play, a.render))
    out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
    extra = dict(kv.split('=', 1) for kv in a.env)
    for scene in a.scenes.split(','):
        for cfg in a.configs.split(','):
            name = out / f'{scene}_{cfg}{"_" + a.tag if a.tag else ""}.png'
            if a.skip_existing and name.exists():
                continue
            if scene in STREAM_SCENES:
                log = render_stream(a.play, scene, cfg, a.size, name, extra)
            else:
                if '--rt-debug' in CONFIGS[cfg][0]:
                    continue                      # the snapshot tool has no debug-view switch
                log = render_snap(a.render, scene, cfg, a.size, name, extra, out)
            delit = [l for l in log.splitlines() if 'de-lit' in l]
            print(f'{scene} {cfg}: {name.name} {delit[-1] if delit else ""}', flush=True)


if __name__ == '__main__':
    main()
