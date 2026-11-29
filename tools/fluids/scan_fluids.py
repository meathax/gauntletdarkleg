"""Finds the recorded scenes that show fluids (agent "fluids", docs/NEXTGEN_OPTIONS_fluids.md section 2).

  python -I tools/fluids/scan_fluids.py --exe DIR/gdl_scene_render.exe [--out build/fluids_scan.json] [--from EARLIER.json] [--workers 3]

Renders RAM dumps of build/cinematic-grade-states (627 dumps) at 480x270 with water_quality ultra and the material pack on, with
GDL_SCENE_FLUID_LOG, and records per dump: batches of water-profile textures drawn translucent (water proper) and opaque
(rivers, moats, frozen surfaces), lava-profile batches, and what the renderer drew (lava, ice and opaque-water batches, heat haze
volumes). About 4 s a dump with three workers; --from re-scans only the dumps that showed a fluid in an earlier result (the first
pass for 627 dumps took 44 minutes). The renderer is the build of runtime/scene_render with scene_fluids.inl (older builds ignore
the log). In an agent worktree the dumps, the pack and the disk image are taken from the main checkout.
"""
import argparse, glob, json, os, re, subprocess, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT.parents[2] if ROOT.parent.name == 'worktrees' else ROOT


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', required=True)
    ap.add_argument('--out', default=str(ROOT / 'build' / 'fluids_scan.json'))
    ap.add_argument('--from', dest='prev', help='an earlier result: scan only the dumps that showed any fluid')
    ap.add_argument('--workers', type=int, default=3)
    ap.add_argument('--work', default=str(ROOT / 'build' / 'fluids_scan_tmp'))
    a = ap.parse_args()
    work = Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env.update({'GDL_SCENE_MATERIALS': '1', 'GDL_SCENE_MATERIAL_MAPS': 'standard', 'GDL_SCENE_WATER_QUALITY': 'ultra',
                'GDL_SCENE_MATERIAL_PACK': str(MAIN / 'materials' / 'materials.gdlmat')})
    files = sorted(glob.glob(str(MAIN / 'build' / 'cinematic-grade-states' / '*' / 'ram' / '*.bin')))
    if a.prev:
        keep = {d['name'] for d in json.load(open(a.prev))
                if d.get('water_opaque') or d.get('water_translucent') or d.get('lava_opaque') or d.get('lava_b') or d.get('ice_b')}
        files = [f for f in files if Path(f).parent.parent.name + '_' + Path(f).stem in keep]

    def one(f):
        p = Path(f)
        name = p.parent.parent.name + '_' + p.stem
        snap, log = work / (name + '.snap'), work / (name + '.log')
        snap.write_bytes(bytes(824) + p.read_bytes())          # gdl_port snapshot = 824 zero bytes + the RAM image
        e = dict(env, GDL_SCENE_FLUID_LOG=str(log))
        r = subprocess.run([a.exe, str(snap), '--disk', str(MAIN / 'roms' / 'gauntdl.img'), '--out', str(work / name), '--size', '480x270'],
                           capture_output=True, text=True, env=e)
        snap.unlink()
        (work / (name + '.png')).unlink(missing_ok=True)
        txt = r.stdout + r.stderr
        d = {'name': name, 'rc': r.returncode, 'water_opaque': 0, 'water_translucent': 0, 'lava_opaque': 0, 'lava_translucent': 0}
        m = re.search(r'fluids drawn: (\d+) lava batches, (\d+) ice batches, heat haze (\d+) pass\(es\) over (\d+)', txt)
        if m:
            d.update(zip(['lava_b', 'ice_b', 'haze', 'haze_vol'], map(int, m.groups())))
        w = re.search(r'(\d+) water batches', txt)
        if w:
            d['water_b'] = int(w.group(1))
        if log.exists():
            for line in log.read_text().splitlines():
                fl = line.split()
                if len(fl) < 10:
                    continue
                prof, zw = int(fl[1]), int(fl[4])      # columns: hash profile name mesh_type zwrite blend lightmapped class ...
                if prof == 16:
                    d['water_opaque' if zw else 'water_translucent'] += 1
                if prof == 18:
                    d['lava_opaque' if zw else 'lava_translucent'] += 1
            log.unlink()
        return d

    t0 = time.time()
    with ThreadPoolExecutor(a.workers) as ex:
        res = list(ex.map(one, files))
    Path(a.out).write_text(json.dumps(res, indent=1))
    print(len(res), 'dumps in %.0f s' % (time.time() - t0))
    for d in res:
        if d.get('water_opaque') or d.get('water_translucent') or d.get('lava_opaque') or d.get('water_b'):
            print(d)


if __name__ == '__main__':
    main()
