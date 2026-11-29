"""Texture-name census of the fluid-like textures (agent "lavaice"): renders every Nth RAM dump small with GDL_SCENE_FLUID_LOG and
sums the batch lines per texture name.  python -I tools/fluids/scan_names.py --exe EXE --work DIR [--step 8] [--out names.txt]"""
import argparse, glob, os, subprocess, collections
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT.parents[2] if ROOT.parent.name == 'worktrees' else ROOT
ap = argparse.ArgumentParser()
ap.add_argument('--exe', required=True)
ap.add_argument('--work', required=True)
ap.add_argument('--step', type=int, default=8)
ap.add_argument('--out', default='names.txt')
ap.add_argument('--keep', default='SLIME,SLUDGE,GOO,MUD,TAR,ACID,POISON,BLOOD,ELEC,FALL,FOUNT,MURKY,SWAMP,MARSH,LAVA,LAV,ICE,WATER,RIVER,LAKE,POOL,SNOW,FIRE,SEWER,OOZE')
a = ap.parse_args()
work = Path(a.work)
work.mkdir(parents=True, exist_ok=True)
files = sorted(glob.glob(str(MAIN / 'build' / 'cinematic-grade-states' / '*' / 'ram' / '*.bin')))[::a.step]
env = dict(os.environ, GDL_SCENE_MATERIALS='1', GDL_SCENE_MATERIAL_MAPS='standard', GDL_SCENE_WATER_QUALITY='ultra',
           GDL_SCENE_MATERIAL_PACK=str(MAIN / 'materials' / 'materials.gdlmat'))


def one(f):
    p = Path(f)
    name = p.parent.parent.name + '_' + p.stem
    snap, log = work / (name + '.snap'), work / (name + '.log')
    log.unlink(missing_ok=True)
    snap.write_bytes(bytes(824) + p.read_bytes())
    subprocess.run([a.exe, str(snap), '--disk', str(MAIN / 'roms' / 'gauntdl.img'), '--out', str(work / name), '--size', '320x180'],
                   capture_output=True, text=True, env=dict(env, GDL_SCENE_FLUID_LOG=str(log)))
    snap.unlink(missing_ok=True)
    (work / (name + '.png')).unlink(missing_ok=True)
    return name, log


agg = collections.defaultdict(lambda: [0, set(), set(), set()])
with ThreadPoolExecutor(3) as ex:
    for name, log in ex.map(one, files):
        if not log.exists():
            continue
        for line in log.read_text().splitlines():
            f = line.split()
            if len(f) < 17:
                continue
            r = agg[f[2]]
            r[0] += int(f[-1])
            r[1].add(name.split('_')[0])
            r[2].add((f[1], f[4], f[5]))
            r[3].add(name)
kw = a.keep.split(',')
with open(a.out, 'w') as o:
    for k, r in sorted(agg.items()):
        if any(w in k.upper() for w in kw):
            o.write('%s tris=%d levels=%s prof/zw/blend=%s ex=%s\n' % (k, r[0], ','.join(sorted(r[1])), sorted(r[2])[:3], sorted(r[3])[:2]))
