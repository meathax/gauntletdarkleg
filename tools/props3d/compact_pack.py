r"""Lossless size reduction of a 3D pickup-model pack (runtime/scene_render/scene_props.h), in place or to --out.

    python -I tools/props3d/compact_pack.py [--src assets/props3d/props3d] [--out PREFIX]

PREFIX.gdlprop: version 1 (raw RGBA8 albedo) -> version 2 (each albedo a lossless WebP, decoded again here and
required to give the same bytes). Meshes, names and fields are copied unchanged; a version 2 pack is left as it is.
PREFIX.gdlmat: the height / emissive map (map 2) is dropped from entries that cannot use it (emissive_gain,
rt_emission and height_scale all 0): the shader multiplies its emissive channel by emissive_gain and uses its height
only with height_scale, and the renderer binds a neutral (0.5, 0) stand-in for an absent map. Every other byte of the
entries stays the same. The same rules are what tools/props3d/pack_props.py writes for new packs.
"""
import argparse, io, pathlib, struct, sys

import numpy as np
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/materials'))
import gdlmat  # noqa: E402


def webp_lossless(rgba, w, h):
    """RGBA8 bytes -> lossless WebP bytes whose decode is bit-exact (asserted)."""
    b = io.BytesIO()
    Image.frombytes('RGBA', (w, h), bytes(rgba)).save(b, 'WEBP', lossless=True, quality=100, method=6, exact=True)
    data = b.getvalue()
    back = Image.open(io.BytesIO(data)); back.load()
    assert back.size == (w, h) and back.convert('RGBA').tobytes() == bytes(rgba), 'WebP round trip is not exact'
    return data


def he_unused(e):
    """True when an entry's map 2 cannot change a pixel (see the module text)."""
    return e.emissive_gain == 0.0 and e.rt_emission == 0.0 and e.height_scale == 0.0


def compact_prop(data):
    assert data[:8] == b'GDLPROP1', 'not a GDLPROP1 pack'
    version, count = struct.unpack_from('<II', data, 8)
    if version == 2:
        return data
    assert version == 1
    out = bytearray(data[:8] + struct.pack('<II', 2, count)); o = 16
    for _ in range(count):
        names, = struct.unpack_from('<I', data, o)
        nv, ni = struct.unpack_from('<II', data, o + 4 + 16 * names + 16)
        end = o + 4 + 16 * names + 24 + nv * 32 + ni * 4
        w, h = struct.unpack_from('<II', data, end)
        out += data[o:end + 8]
        px = data[end + 8:end + 8 + w * h * 4]
        assert len(px) == w * h * 4, 'truncated prop pack'
        webp = webp_lossless(px, w, h)
        out += struct.pack('<I', len(webp)) + webp
        o = end + 8 + w * h * 4
    assert o == len(data), 'trailing bytes after the last prop'
    return bytes(out)


def compact_mat(path_in, path_out):
    entries, dropped = [], 0
    for d in gdlmat.read_pack(path_in):
        maps = dict(d['maps'])
        e = gdlmat.Entry(d['hash'], d['w'], d['h'], d['mips'], maps, d['cls'], d['profile'], d['normal_strength'],
                         d['height_scale'], d['emissive_gain'], d['rough_bias'], d['tint'], d['rt_emission'],
                         d['metallic_force'], d['roughness_force'], d['flags'], d['mesh_type_mask'])
        if gdlmat.MAP_HE in maps and he_unused(e):
            del maps[gdlmat.MAP_HE]; dropped += 1
        entries.append(e)
    gdlmat.write_pack(path_out, entries)
    return dropped, len(entries)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--src', type=pathlib.Path, default=ROOT / 'assets/props3d/props3d')
    ap.add_argument('--out', type=pathlib.Path, help='output prefix (default: rewrite --src)')
    a = ap.parse_args()
    out = a.out or a.src
    prop_in, mat_in = a.src.with_suffix('.gdlprop'), a.src.with_suffix('.gdlmat')
    before = prop_in.stat().st_size, mat_in.stat().st_size
    prop = compact_prop(prop_in.read_bytes())
    tmp = out.with_suffix('.gdlmat.tmp')
    dropped, total = compact_mat(str(mat_in), str(tmp))
    out.with_suffix('.gdlprop').write_bytes(prop)
    tmp.replace(out.with_suffix('.gdlmat'))
    after = out.with_suffix('.gdlprop').stat().st_size, out.with_suffix('.gdlmat').stat().st_size
    print(f'gdlprop {before[0]:,} -> {after[0]:,} bytes; gdlmat {before[1]:,} -> {after[1]:,} bytes '
          f'({dropped} of {total} unused height/emissive maps dropped)')


if __name__ == '__main__':
    main()
