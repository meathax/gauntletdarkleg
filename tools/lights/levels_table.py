"""Light counts per snapshot from the dumps GDL_SCENE_LIGHTS_DUMP wrote (one *.lights.txt per snapshot).
usage: levels_table.py DIR SUFFIX   (file names are <snapshot><SUFFIX>.lights.txt)
Columns: the level's inventory (baked lights), of which sitting in an emitter; pools found and why pools were dropped
(flat = no falloff, wide = flat fill, small, blocked = other geometry in the way, daylight = white / cool / daylit level,
merged = same source); median baked level and bright share of the light-mapped area; objects and texels read and the
host time of reading them; then the frame's list: all lights, baked, hero, lights that flicker."""
import sys, re, pathlib

d, suffix = pathlib.Path(sys.argv[1]), sys.argv[2]
print('snapshot    inventory in_emitter pools flat wide small blocked daylight merged  median bright  objects  texels  read_ms | list baked hero flicker')
tot = [0, 0]
for f in sorted(d.glob('*' + suffix + '.lights.txt')):
    lines = open(f).read().splitlines()
    h = lines[0]
    def g(name, cast=int):
        m = re.search(r'\b' + name + r' ([\d.]+)', h)
        return cast(m.group(1)) if m else 0
    kinds = [l.split()[0] for l in lines if l and l.split()[0] not in ('#', 'src', 'inv')]
    baked = sum(k.startswith('baked') for k in kinds); hero = kinds.count('hero'); flick = sum(k in ('torch', 'baked_torch') for k in kinds)
    print('%-11s %9d %10d %5d %4d %4d %5d %7d %8d %6d  %6.2f %6.2f  %7d %7d %8.1f | %4d %5d %4d %7d' %
          (f.name[:-len(suffix + '.lights.txt')], g('inventory'), g('attached'), g('pools'), g('flat'), g('big'), g('small'), g('blocked'), g('sunlit'), g('merged'),
           g('median', float), g('bright', float), g('scanned'), g('texels'), g('scan_ms', float), len(kinds), baked, hero, flick))
    tot[0] += g('inventory'); tot[1] += 1
print('%d snapshots, %d baked lights in all' % (tot[1], tot[0]))
