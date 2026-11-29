"""Flow alignment proof: patch the scroll table of the swamp snapshot (slot 0 = S1_SEA3V2) and the game time to make a consecutive pair
whose texture scroll goes in a chosen direction, render the pair with --t, and measure the motion of the ripple component."""
import os, struct, subprocess, sys, json
import numpy as np
from PIL import Image
import pathlib
ROOT = pathlib.Path(__file__).resolve().parents[2]
MAIN = str(ROOT.parents[2] if ROOT.parent.name == 'worktrees' else ROOT).replace(chr(92), '/')   # the main checkout holds the dumps, pack and disk
WT = str(ROOT).replace(chr(92), '/')
EXE = os.environ.get('GDL_SCENE_RENDER_EXE', WT + '/build/agent_fluids/sr2/gdl_scene_render.exe')
OUT = os.environ.get('GDL_FLOW_DIR', WT + '/build/agent_fluids/flow')
os.makedirs(OUT, exist_ok=True)
ram = bytearray(open(f'{MAIN}/build/cinematic-grade-states/forest/ram/t_48.bin', 'rb').read())
TAB, TIME, DT = 0x23FE60, 0x21CF58, 0x21CF5C
def f32(off, be):
    return struct.unpack('>f' if be else '<f', bytes(ram[off:off + 4]))[0]
be = abs(f32(TAB, True) - 1.0) < 1e-3
le = abs(f32(TAB, False) - 1.0) < 1e-3
print('table scale u', f32(TAB, True), f32(TAB, False), 'time', f32(TIME, True), f32(TIME, False), 'be' if be else 'le' if le else '??')
BE = be
def setf(off, v): ram[off:off + 4] = struct.pack('>f' if BE else '<f', v)
gt = f32(TIME, BE)
print('game time', gt, 'offsets slot 0', f32(TAB + 4, BE), f32(TAB + 12, BE))
def make(name, du, dv, dt):
    a = bytes(824) + bytes(ram)
    open(f'{OUT}/{name}_a.snap', 'wb').write(a)
    b = bytearray(ram)
    ou, ov = f32(TAB + 4, BE), f32(TAB + 12, BE)
    b[TAB + 4:TAB + 8] = struct.pack('>f' if BE else '<f', ou + du)
    b[TAB + 12:TAB + 16] = struct.pack('>f' if BE else '<f', ov + dv)
    b[TIME:TIME + 4] = struct.pack('>f' if BE else '<f', gt + dt)
    open(f'{OUT}/{name}_b.snap', 'wb').write(bytes(824) + bytes(b))
if __name__ == '__main__':
    dt = 0.5
    cases = {'u': (0.4, 0.0), 'v': (0.0, 0.4), 'neg_u': (-0.4, 0.0), 'neg_v': (0.0, -0.4)}
    env = dict(os.environ)
    env.update({'GDL_SCENE_MATERIALS': '1', 'GDL_SCENE_MATERIAL_MAPS': 'high', 'GDL_SCENE_MATERIAL_PACK': MAIN + '/materials/materials.gdlmat', 'GDL_SCENE_FLUID_LOG': OUT + '/log.txt'})
    for nm, (du, dv) in cases.items():
        make(nm, du, dv, dt)
        for mode in (1, 2):
            e = dict(env, GDL_SCENE_WATER_QUALITY='ultra', GDL_SCENE_FLUID_DEBUG=str(mode))
            r = subprocess.run([EXE, f'{OUT}/{nm}_a.snap', f'{OUT}/{nm}_b.snap', '--t', '0,0.25,0.5,0.75,1', '--disk', MAIN + '/roms/gauntdl.img', '--out', f'{OUT}/{nm}_m{mode}', '--size', '1280x720', '--aspect', '16:9'],
                               capture_output=True, text=True, env=e, cwd=WT)
            print(nm, mode, r.returncode)
