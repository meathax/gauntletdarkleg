"""Shots of the lava / ice / goo surfaces (agent "lavaice"): before (water off), after ultra, after ultra + RT high, optional zoom crops.

  python -I tools/fluids/shots_lavaice.py --exe EXE --out DIR --scenes lava_pit,ice_pool [--modes before,ultra,rt] [--size 1600x900]
         [--crop name=x0,y0,x1,y1] [--env KEY=VAL ...] [--shader FILE] [--t SECONDS]
Scene names: SCENES below (RAM dumps of build/cinematic-grade-states). JPEG under 400 KB (quality lowered until it fits).
"""
import argparse, io, os, subprocess, tempfile
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT.parents[2] if ROOT.parent.name == 'worktrees' else ROOT
DUMPS = MAIN / 'build' / 'cinematic-grade-states'
SCENES = {
    'lava_pit': 'hell/ram/t_64.bin', 'lava_pit2': 'hell/ram/t_56.bin', 'lava_temple': 'temple/ram/t_64.bin', 'lava_battle': 'battle/ram/t_88.bin',
    'lava_mount': 'mount/ram/t_176.bin', 'lava_mount2': 'mount/ram/t_88.bin', 'lava_forest': 'forest/ram/t_64.bin',
    'ice_floor': 'ice/ram/t_80.bin', 'ice_pool': 'ice/ram/t_88.bin', 'ice_176': 'ice/ram/t_176.bin', 'ice_40': 'ice/ram/t_40.bin',
    'ice_152': 'ice/ram/t_152.bin', 'ice_160': 'ice/ram/t_160.bin', 'ice_184': 'ice/ram/t_184.bin', 'ice_224': 'ice/ram/t_224.bin',
    'castle_144': 'castle/ram/t_144.bin', 'slime_bonus': 'bonus/ram/t_280.bin', 'slime_bonus2': 'bonus/ram/t_328.bin', 'slime_sky': 'sky/ram/state_4011.bin',
    'ice_river': 'ice/ram/t_120.bin', 'marsh_forest': 'forest/ram/t_64.bin', 'lava_hellrev': 'hell-review/ram/t_58.bin', 'lava_hellrev2': 'hell-review/ram/t_82.bin', 'river_town': 'town/ram/t_184.bin',
}


def render(exe, scene, mode, size, work, extra_env, shader, t):
    env = {k: v for k, v in os.environ.items() if not k.startswith('GDL_')}
    env.update({'GDL_SCENE_MATERIALS': '1', 'GDL_SCENE_MATERIAL_MAPS': 'standard', 'GDL_SCENE_MATERIAL_PACK': str(MAIN / 'materials' / 'materials.gdlmat')})
    if mode in ('ultra', 'rt'):
        env['GDL_SCENE_WATER_QUALITY'] = 'ultra'
    elif mode in ('enhanced', 'standard'):
        env['GDL_SCENE_WATER_QUALITY'] = mode
    if mode == 'rt':
        env['GDL_SCENE_RT'] = 'high'
    if shader:
        env['GDL_SCENE_SHADER_FILE'] = shader
    env.update(extra_env)
    name = scene if scene.endswith('.bin') is False else Path(scene).stem
    src = SCENES.get(scene, scene)
    snap = Path(work) / (scene + '.snap')
    if not snap.exists():
        snap.write_bytes(bytes(824) + (DUMPS / src).read_bytes())
    out = Path(work) / ('r_' + scene + '_' + mode)
    w, h = size.split('x')
    cmd = [str(Path(exe).resolve()), str(snap), '--disk', str(MAIN / 'roms' / 'gauntdl.img'), '--size', size, '--aspect', '16:9', '--out', str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace', cwd=str(MAIN), env=env)
    png = Path(str(out) + '.png')
    if not png.exists():
        raise SystemExit('render failed %s %s: %s' % (scene, mode, (r.stdout + r.stderr)[-600:]))
    return png, r.stdout + r.stderr


def jpeg(img, path, limit=400 * 1024 - 2048):
    for q in (92, 88, 84, 80, 75, 70, 64, 58, 50):
        b = io.BytesIO()
        img.convert('RGB').save(b, 'JPEG', quality=q, optimize=True)
        if b.tell() <= limit:
            break
    Path(path).write_bytes(b.getvalue())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--scenes', required=True)
    ap.add_argument('--modes', default='before,ultra,rt')
    ap.add_argument('--size', default='1600x900')
    ap.add_argument('--crop', action='append', default=[])
    ap.add_argument('--env', action='append', default=[])
    ap.add_argument('--shader')
    ap.add_argument('--suffix', default='')
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='lavaice_'))
    extra = dict(e.split('=', 1) for e in a.env)
    for scene in a.scenes.split(','):
        for mode in a.modes.split(','):
            png, log = render(a.exe, scene, mode, a.size, work, extra, a.shader, 0)
            im = Image.open(png)
            tag = {'before': 'before', 'ultra': 'after_ultra', 'rt': 'after_ultra_rt_high'}.get(mode, mode)
            jpeg(im, out / ('%s_%s%s.jpg' % (scene, tag, a.suffix)))
            for c in a.crop:
                cn, box = c.split('=', 1)
                x0, y0, x1, y1 = [int(v) for v in box.split(',')]
                cr = im.crop((x0, y0, x1, y1))
                cr = cr.resize((cr.width * 3, cr.height * 3), Image.LANCZOS)
                jpeg(cr, out / ('%s_%s_%s%s.jpg' % (scene, tag, cn, a.suffix)))
            png.unlink(missing_ok=True)
            for l in log.splitlines():
                if 'fluids drawn' in l:
                    print(scene, mode, l.strip())
    for f in work.glob('*'):
        f.unlink(missing_ok=True)
    work.rmdir()


if __name__ == '__main__':
    main()
