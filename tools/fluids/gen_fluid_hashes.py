"""Regenerates runtime/scene_render/scene_fluid_hashes.h: the content hashes of the world textures that the material pack
(materials/materials.json) calls water (profile 16) or lava (profile 18), so the renderer finds them without the pack too.
  python -I tools/fluids/gen_fluid_hashes.py        (run after the pack is rebuilt)
"""
import json
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
MAIN = ROOT.parents[2] if ROOT.parent.name == 'worktrees' else ROOT
d = json.load(open(str(MAIN / 'materials' / 'materials.json')))
t = d['textures']
water = sorted(h for h, x in t.items() if x['profile'] == 'water' and x['model'] == 9)
lava = sorted(h for h, x in t.items() if x['profile'] == 'lava' and x['model'] == 9)
extra_water = ['c8e62fcf692d5bc6']   # ice-level pool texture the pack leaves unclassified (blue, same colour as 92d701f42e3d9c1b)
out = ['#pragma once',
       '// Content hashes (material_content_hash) of the world textures the material pack calls water or lava (profiles 16 and 18 of',
       '// tools/materials/profiles.py), so that fluids are found without the pack too. Generated from materials/materials.json by',
       '// tools/fluids/gen_fluid_hashes.py; keep in step with the pack.',
       '#include <cstdint>', '#include <algorithm>', '#include <iterator>', '',
       'namespace gdl::scene_render {', 'namespace fluid_hash {', '']
def arr(name, items):
    out.append('inline constexpr uint64_t %s[] = {' % name)
    line = '   '
    for h in items:
        tok = ' 0x%sull,' % h
        if len(line) + len(tok) > 118:
            out.append(line); line = '   '
        line += tok
    out.append(line); out.append('};'); out.append('')
arr('kWater', sorted(water + extra_water))
arr('kLava', lava)
out.append('inline bool in(const uint64_t* a, size_t n, uint64_t h) { return std::binary_search(a, a + n, h); }')
out.append('inline bool is_water(uint64_t h) { return h && in(kWater, std::size(kWater), h); }')
out.append('inline bool is_lava(uint64_t h) { return h && in(kLava, std::size(kLava), h); }')
out.append('')
out.append('} // namespace fluid_hash'); out.append('} // namespace gdl::scene_render')
open(str(ROOT / 'runtime' / 'scene_render' / 'scene_fluid_hashes.h'), 'w', encoding='utf-8', newline='\n').write('\n'.join(out) + '\n')
print(len(water) + 1, len(lava))
