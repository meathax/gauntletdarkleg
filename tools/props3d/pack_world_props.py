"""Packs the optional high-poly 3D world props (barrels, explosive/poison barrels, chests) baked by make_props.py.

    python tools/props3d/pack_world_props.py IN_DIR assets/props3d/world_props [--size 512]

Writes OUT_PREFIX.gdlprop and OUT_PREFIX.gdlmat (separate from props3d.gdlprop so players can toggle world props
independently of pickup models). All meshes and PBR maps are our own procedural Blender art.
"""
import argparse, json, pathlib, struct, sys
import numpy as np
from PIL import Image

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / 'materials'))
import gdlmat  # noqa: E402
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import compact_pack  # noqa: E402

ICON = 2 | 4 | 128          # kPropIconMesh | kPropGameYaw | kPropFitBox (any barrel tri count across realms)
PART, BOX, WORLD = 1024, 2048, 4096
def T(n): return n << 16

def P(names, fit=1.0, lift=0.0, flags=WORLD | ICON, emissive_gain=0.0, rt_emission=0.0, ao=0.55, gain=0.88, size=512):
    return dict(names=names.split(), fit=fit, spin=0.0, lift=lift, flags=flags,
                emissive_gain=emissive_gain, rt_emission=rt_emission, ao=ao, gain=gain, size=size)

WORLD_PROPS = {
    'barrel':           P('BAROBJ', fit=1.02, flags=WORLD | ICON, ao=0.72, gain=0.56, size=512),
    'barrel_explosive': P('BAREXP', fit=1.02, flags=WORLD | ICON, emissive_gain=2.6, rt_emission=0.45, ao=0.65, gain=0.64, size=512),
    'barrel_poison':    P('BARPOI', fit=1.02, flags=WORLD | ICON, emissive_gain=2.4, rt_emission=0.50, ao=0.65, gain=0.62, size=512),
    'chest_body':       P('CHEST',  fit=1.0,  flags=WORLD | PART | BOX | T(12), emissive_gain=0.8, rt_emission=0.12, ao=0.72, gain=0.58, size=512),
    'chest_lid':        P('CHEST',  fit=1.0,  flags=WORLD | PART | BOX | T(20), ao=0.72, gain=0.58, size=512),
    'chest_gold_body':  P('CHESTG', fit=1.0,  flags=WORLD | PART | BOX | T(10), emissive_gain=1.1, rt_emission=0.18, ao=0.65, gain=0.66, size=512),
    'chest_gold_lid':   P('CHESTG', fit=1.0,  flags=WORLD | PART | BOX | T(20), ao=0.65, gain=0.66, size=512),
}


def load(path, size, mode):
    im = Image.open(path).convert(mode)
    if im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return np.asarray(im)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src'); ap.add_argument('out'); ap.add_argument('--size', type=int, default=512)
    a = ap.parse_args()
    src = pathlib.Path(a.src); out = pathlib.Path(a.out)
    selected = {n: cfg for n, cfg in WORLD_PROPS.items() if (src / n / 'mesh.bin').exists()}
    assert selected, f'no baked world props found in {src}'
    blob = bytearray(b'GDLPROP1' + struct.pack('<II', 2, len(selected)))
    entries, report = [], {}
    for name, cfg in selected.items():
        d = src / name
        mesh = (d / 'mesh.bin').read_bytes()
        assert mesh[:8] == b'GDLPMSH1'
        nv, ni = struct.unpack_from('<II', mesh, 8)
        verts = mesh[16:16 + nv * 32]; idx = mesh[16 + nv * 32:16 + nv * 32 + ni * 4]
        size = int(cfg.get('size', a.size))
        rgb = load(d / 'albedo.png', size, 'RGB')
        if (d / 'ao.png').exists():
            ao = load(d / 'ao.png', size, 'L').astype(np.float32) / 255.0
            rgb = np.clip(rgb.astype(np.float32) * (1.0 - cfg.get('ao', 0.55) * (1.0 - ao))[:, :, None], 0, 255).astype(np.uint8)
        rgb = np.clip(rgb.astype(np.float32) * cfg.get('gain', 0.88), 0, 255).astype(np.uint8)
        rgba = np.concatenate([rgb, np.full(rgb.shape[:2] + (1,), 255, np.uint8)], 2)
        w = h = size
        blob += struct.pack('<I', len(cfg['names']))
        for n in cfg['names']:
            blob += n.encode('ascii')[:16].ljust(16, b'\0')
        blob += struct.pack('<fffIII', cfg['fit'], cfg['spin'], cfg['lift'], cfg['flags'], nv, ni) + verts + idx
        webp = compact_pack.webp_lossless(rgba.tobytes(), w, h)
        blob += struct.pack('<III', w, h, len(webp)) + webp
        nrm = load(d / 'normal.png', size, 'RGB').astype(np.float32) / 255.0
        rough = load(d / 'rough.png', size, 'L').astype(np.float32) / 255.0
        metal = load(d / 'metal.png', size, 'L').astype(np.float32) / 255.0
        emis = load(d / 'emis.png', size, 'L').astype(np.float32) / 255.0
        levels = gdlmat.mip_count(w, h)
        maps = {gdlmat.MAP_NORMAL: (gdlmat.FMT_BC5, gdlmat.pack_bc5_chain(nrm[:, :, 0], nrm[:, :, 1], levels)),
                gdlmat.MAP_RM: (gdlmat.FMT_BC5, gdlmat.pack_bc5_chain(rough, metal, levels))}
        hsh = gdlmat.content_hash(rgba.tobytes(), w, h)
        has_emis = float(emis.max()) > 0.05
        if has_emis:
            maps[gdlmat.MAP_HE] = (gdlmat.FMT_BC5, gdlmat.pack_bc5_chain(np.full_like(rough, 0.5), emis, levels))
        if all(e.hash != hsh for e in entries):
            entries.append(gdlmat.Entry(hsh, w, h, levels, maps, cls=0, profile=0, normal_strength=1.0, height_scale=0.0,
                                        emissive_gain=cfg['emissive_gain'] if has_emis else 0.0, rough_bias=0.0,
                                        rt_emission=cfg['rt_emission'] if has_emis else 0.0))
        report[name] = dict(vertices=nv, triangles=ni // 3, hash=f'{hsh:016x}', rough=round(float(rough.mean()), 3),
                            metal=round(float(metal.mean()), 3), emissive_max=round(float(emis.max()), 3))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.with_suffix('.gdlprop').write_bytes(bytes(blob))
    gdlmat.write_pack(str(out.with_suffix('.gdlmat')), entries)
    print(json.dumps(report, indent=1))


if __name__ == '__main__':
    main()
