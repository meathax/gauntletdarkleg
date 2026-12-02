"""Packs the baked 3D pickup models (tools/props3d/make_props.py output) for the scene renderer.

    python tools/props3d/pack_props.py IN_DIR OUT_PREFIX [--size 512]

Writes OUT_PREFIX.gdlprop (meshes + albedo, format in runtime/scene_render/scene_props.h) and OUT_PREFIX.gdlmat (their
normal / roughness-metallic / emissive maps as a GDLMAT01 pack keyed by the content hash of each albedo exactly as the
renderer uploads it). All content is our own procedural art; no game data is read or written.
"""
import argparse, json, pathlib, struct, sys
import numpy as np
from PIL import Image

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / 'materials'))
import gdlmat  # noqa: E402
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import compact_pack  # noqa: E402

# Which item types (item type record +0x28) each model replaces, and how it sits in place of the arcade draw.
#   flags: 1 replaces the item's camera-facing card, 2 its own 3D icon meshes, 4 turns with the game's yaw of that draw,
#          16 / 32 the model swells / dwindles in a loop (the growth and shrink potions, as their arcade cards do),
#          64 swings about facing the camera instead of turning right round (flat models),
#          128 (with 2) fitted into the replaced meshes' width as well as their height (heaps),
#          512 replaces a camera-facing mesh of more than four triangles, 256 that draw is kept and added over the model
#          as light (the blue potion: flask and moving arcs are one picture)
#   box: the larger of the model's height and its turning diameter, as a fraction of the replaced draw's height
#        (fit = model height / draw height follows from it). The arcade pictures fill only about half to two thirds of
#        their cards, so a box near 0.6 gives the arcade size. spin: radians per second; lift: heights above the lower edge
#   gain: the albedo is multiplied by it. The game lights sunlit levels well above 1 (the shade of path C clips), so a
#         full-range albedo washes out to pale yellow / pink there; 0.72 keeps the hue in Valley and still reads in dark levels
def P(names, box=0.86, spin=1.6, lift=0.03, flags=1, emissive_gain=0.0, rt_emission=0.0, ao=0.6, gain=0.72, **extra):
    return dict(names=names.split(), box=box, spin=spin, lift=lift, flags=flags, emissive_gain=emissive_gain, rt_emission=rt_emission, ao=ao, gain=gain, **extra)
# round 2 extras: fit (written as is instead of derived from box: part records), size (texture size of this record),
# mirror (the baked mesh mirrored across x: a left gauntlet from the right one)


HEAP = 2 | 4 | 128
PROPS = {
    'key':           P('KEY', 0.9, 2.0, lift=0.14, flags=1 | 64),
    'keyring':       P('KEYRING', 0.62, 2.0, lift=0.14, flags=1 | 64),
    'apple':         P('APPLE', 0.75, 1.4, lift=0.16),
    'gapple':        P('GAPPLE', 0.85, 1.4, lift=0.16),
    'banana':        P('BANANNA', 0.75, 1.6, lift=0.12, flags=1 | 64),     # procedural hand of five (make_props.py)
    'drumstick':     P('CHICKEN', 0.7, 1.4, lift=0.14),
    'ham':           P('HAM', 0.74, 1.4, lift=0.14),
    'steak':         P('STEAK', 0.6, 1.6, lift=0.14, flags=1 | 64),
    'pineapple':     P('PINEAPPLE', 0.72, 1.4, lift=0.10),
    'potion_red':    P('POT_RED', 0.64, 1.2, lift=0.12, emissive_gain=1.2, rt_emission=0.3),
    'potion_blue':   P('POT_BLU', 0.56, 1.2, lift=0.14, flags=512, emissive_gain=1.0, rt_emission=0.3),
    'potion_yellow': P('POT_YEL', 0.66, 1.2, lift=0.10, emissive_gain=1.6, rt_emission=0.4),
    'potion_green':  P('POT_GRE', 0.64, 1.2, lift=0.12, emissive_gain=1.2, rt_emission=0.3),
    'egg':           P('POJOEGG', 0.58, 1.0, lift=0.14),
    'coin_gold':     P('COIN_GOLD', 0.50, 2.4, lift=0.16, flags=1 | 64),
    'coin_silver':   P('COIN_SILVER', 0.50, 2.4, lift=0.16, flags=1 | 64),
    'coin_bronze':   P('COIN_BRONZE', 0.50, 2.4, lift=0.16, flags=1 | 64),
    'hammer':        P('HAMMER_ICON', 1.05, 0.0, lift=0.0, flags=2 | 4, emissive_gain=3.0, rt_emission=0.6),
    'hourglass':     P('TIMEICON', 0.85, 1.2, lift=0.0, emissive_gain=0.8),
}
# Not replaced on purpose. TREAS_* (gold heaps, barrels and bowls of gold): real 3D meshes with their own art per realm; a
# generic heap was smaller and plainer (the rule for them exists: flags 2 | 4 | 128). Animated effects (the effects
# module, runtime/scene_render/scene_pickup_fx.h, owns their draws): GROWPOT, SHRINKPOT, BREATHEF/A/E_ICON, FIREICON,
# LIGHTICON, ACIDICON, ELECICON, MULTIICON, MULTI5ICON, RAPIDFIRE, REFLECTICON.
# ---- round 2 (docs/NEXTGEN_OPTIONS_props.md "Round 2 models"). Part records (1024) replace one draw of the item picked
# by its triangle count (flags bits 16..23) and follow that draw's own frame: 2048 = mapped onto the draw's bounds axis by
# axis, else uniform (fit x the draw's height) on its bottom centre. Items no level places at its start (boss items,
# runes, quest items, character coins, levitation, gold invulnerability) use 1 | 2: their cards, or their icon meshes if
# they have any; their sizes are estimates from the arcade pictures (unverified in a level).
PART, BOX = 1024, 2048
def T(n): return n << 16
AUTO = 1 | 2
PROPS.update({
    # TURBOPUP: green pyramid + two pulsing cups (yellow, red with a T); the k-th 10-triangle draw takes the k-th record
    'turbo_gem':        P('TURBOPUP', spin=0.0, lift=0.0, flags=PART | BOX | T(6), fit=1.1, emissive_gain=1.2, rt_emission=0.3, size=256),
    'turbo_ring':       P('TURBOPUP', spin=0.0, lift=0.0, flags=PART | BOX | T(10), fit=1.0, emissive_gain=3.5, rt_emission=0.6, gain=1.0, size=256),
    'turbo_t':          P('TURBOPUP', spin=0.0, lift=0.0, flags=PART | BOX | T(10), fit=1.0, emissive_gain=2.0, rt_emission=0.4, gain=0.9, size=256),
    # BOOSTICON (extra speed): the winged boot of its arcade card (effects agent keeps its wind / glow around it)
    'wboot':            P('BOOSTICON', 1.0, 1.4, lift=0.04, flags=1, gain=0.95),
    # round 3 (audit 2026-11-28): procedural winged boot replaces the generated 'wboot' (make_props3.py)
    'boot':             P('BOOSTICON', 0.95, 1.4, lift=0.04, flags=1, gain=0.95),
    'crossbow':         P('XBOWICON', spin=0.0, lift=0.0, flags=PART | BOX | T(70), fit=1.0),
    'fire_shield':      P('FW_SHLD_ICON', spin=0.0, lift=0.0, flags=PART | BOX | T(4), fit=1.0, emissive_gain=1.6, rt_emission=0.3),
    'lightning_shield': P('L_SHLD_ICON', spin=0.0, lift=0.0, flags=PART | BOX | T(8), fit=1.0, emissive_gain=1.6, rt_emission=0.3),
    'reflect_shield':   P('RF_SHLD_ICON', spin=0.0, lift=0.0, flags=PART | BOX | T(8), fit=1.0, emissive_gain=0.8),
    'invul':            P('INVULICON', spin=0.0, lift=0.0, flags=PART | BOX | T(10), fit=0.95, emissive_gain=1.6, rt_emission=0.3),
    'invul_gold':       P('INVULGICON', spin=0.0, lift=0.0, flags=PART | BOX | T(10), fit=0.95, emissive_gain=1.6, rt_emission=0.3),
    # HALOICON: two flat 2-triangle draws, the ground shadow and the glowing ring above it; the halo takes the 2nd (the ring)
    # and keeps both arcade draws
    'halo':             P('HALOICON', spin=0.0, lift=-0.5, flags=PART | 256 | T(2) | (2 << 24), fit=0.75, emissive_gain=2.0, rt_emission=0.5, size=256),
    'phoenix':          P('PHOENIX_ICON', spin=0.0, lift=0.0, flags=PART | T(89), fit=2.6, emissive_gain=2.4, rt_emission=0.5, gain=0.92),
    'invis_core':       P('INVISICON', spin=0.0, lift=0.21, flags=PART | 256 | T(42), fit=0.70, emissive_gain=3.0, rt_emission=0.4, gain=0.9, size=256),
    'spectacles':       P('XRAYICON', 0.80, 1.8, lift=0.12, flags=1 | 64, emissive_gain=1.4, rt_emission=0.3, size=256),
    'levit':            P('LEVITICON', 0.70, 1.6, lift=0.12, flags=AUTO | 64, emissive_gain=1.0, size=256),
    'gauntlet_l':       P('BOSSGNTL_ICON', 0.85, 1.4, lift=0.08, flags=AUTO, mirror=1, size=256),
    'gauntlet_r':       P('BOSSGNTR_ICON', 0.85, 1.4, lift=0.08, flags=AUTO, size=256),
    'horn':             P('BOSSHORN_ICON', 0.95, 1.4, lift=0.10, flags=AUTO | 64, size=256),
    'mask':             P('BOSSMASK_ICON', 0.66, 1.4, lift=0.10, flags=AUTO | 64, emissive_gain=1.2, size=256),
    'bosskey':          P('BOSSKEY', 0.80, 1.8, lift=0.10, flags=AUTO | 64, emissive_gain=1.2),
    'obelisk':          P('OBELISK', 0.85, 1.0, lift=0.02, flags=AUTO, emissive_gain=1.6, rt_emission=0.3, size=256),
    'q_bellows':        P('QUEST_BELLOWS', 0.70, 1.4, lift=0.08, flags=AUTO | 64, size=256),
    'q_book':           P('QUEST_BOOK', 0.62, 1.4, lift=0.08, flags=AUTO | 64, emissive_gain=1.2, size=256),
    'q_ice':            P('QUEST_ICE', 0.66, 1.2, lift=0.04, flags=AUTO, emissive_gain=1.4, rt_emission=0.3, size=256),
    'q_javelin':        P('QUEST_JAV', 0.85, 1.4, lift=0.04, flags=AUTO | 64, size=256),
    'q_lamp':           P('QUEST_LAMP', 0.95, 1.4, lift=0.10, flags=AUTO, emissive_gain=1.4, rt_emission=0.3, size=256),
    'q_parchment':      P('QUEST_PARCH', 0.66, 1.4, lift=0.08, flags=AUTO | 64, size=256),
    'q_lantern':        P('QUEST_SLAMP', 0.66, 1.2, lift=0.06, flags=AUTO, emissive_gain=1.6, rt_emission=0.4, size=256),
    'q_soul':           P('QUEST_SOUL', 0.60, 1.2, lift=0.08, flags=AUTO, emissive_gain=1.8, rt_emission=0.5, size=256),
    'q_sword':          P('QUEST_SWORD', 0.85, 1.4, lift=0.04, flags=AUTO | 64, size=256),
})
for _r in ('a1', 'a2', 'a3', 'b1', 'b2', 'b3', 'c1', 'c2', 'c3', 'd1', 'd2', 'd3', 'e1'):
    PROPS['rune_' + _r] = P('RUNE' + _r.upper(), 0.62, 1.2, lift=0.06, flags=AUTO | 64, emissive_gain=1.8, rt_emission=0.4, size=256)
for _c, _n in (('falcon', 'FALCON'), ('jackal', 'JACKAL'), ('minotaur', 'MINOTAUR'), ('tigress', 'TIGRESS'), ('goodwiz', 'GOODWIZ')):
    PROPS['coin_' + _c] = P('COIN_' + _n, 0.56, 2.2, lift=0.14, flags=AUTO | 64, size=256)
# ---- realm boss keys (tools/props3d/make_bosskeys.py): one key per realm, matched to that realm's arcade flipbook
# (items/level<X>5 / B6, 32 x 64 pictures). BOSSKEY@<letter> is used in that realm only (scene_props.h by_realm); the plain
# BOSSKEY record above stays for realms without a key flipbook. box / lift = the arcade picture's own rows (top..bottom of
# 64), so the model is exactly as tall as the arcade key and stands where it stood on its card. No kPropRock: the key turns
# right round with its flipbook, as the arcade key does; 8 (kPropTurnBack): their pictures turn with the near side to the
# picture's right (measured, tools/props3d/bosskey_compare.py), the other way from the engine's default.
for _k, (_L, _top, _bot) in {'castle': ('A', 9.5, 53.6), 'mount': ('B', 4.1, 60.5), 'desert': ('C', 1.5, 58.5), 'forest': ('D', 4.1, 58.2),
                             'town': ('G', 1.7, 60.9), 'ice': ('I', 4.4, 56.7), 'dream': ('J', 3.0, 59.1), 'sky': ('K', 3.5, 55.4)}.items():
    PROPS['bosskey_' + _k] = P('BOSSKEY@' + _L, round((_bot - _top) / 64, 3), 1.6, lift=round((64 - _bot) / 64, 3), flags=AUTO | 8,
                               emissive_gain=0.5, rt_emission=0.15, ao=0.8, gain=0.58, size=512)
# ---- heaps (build/agent_heaps): replace the arcade treasure meshes (one type-11 mesh on the item node), fitted into their box
HEAP = 2 | 4 | 128
PROPS.update({
    'treas_gold':  P('TREAS_GOLD', spin=0.0, lift=0.0, flags=HEAP, fit=1.12, gain=0.95, ao=0.5, size=1024),
    'treas_misc1': P('TREAS_MISC1', spin=0.0, lift=0.0, flags=HEAP, fit=1.12, gain=0.95, ao=0.5, emissive_gain=1.0, rt_emission=0.2, size=1024),
    'treas_misc2': P('TREAS_MISC2', spin=0.0, lift=0.0, flags=HEAP, fit=1.12, gain=0.95, ao=0.5, emissive_gain=1.0, rt_emission=0.2, size=1024),
    'treas_misc3': P('TREAS_MISC3', spin=0.0, lift=0.0, flags=HEAP, fit=1.12, gain=0.95, ao=0.5, size=1024),
    'treas_misc4': P('TREAS_MISC4', spin=0.0, lift=0.0, flags=HEAP, fit=1.12, gain=0.95, ao=0.5, size=1024),
})
SOURCE = {'gauntlet_l': 'gauntlet', 'gauntlet_r': 'gauntlet'}      # record -> folder, for a second record of one baked model
# ---- world items: barrels (BAROBJ / BARPOI) and chests (CHEST / CHESTG) are NOT replaced (user, 2026-11-29): the arcade meshes
# are drawn with their HD textures. The kPropWorld models make_props.py can still bake ('barrel', 'chest_body', 'chest_lid') stay out.
WORLD = 4096


def load(path, size, mode):
    im = Image.open(path).convert(mode)
    if im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return np.asarray(im)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src'); ap.add_argument('out'); ap.add_argument('--size', type=int, default=256)
    ap.add_argument('--gain', default='', help='albedo gain overrides, name=value,...')
    ap.add_argument('--set', default='', help='per-model overrides, name.field=value,... (box, lift, spin, gain, flags)')
    ap.add_argument('--only', default='', help='pack these models only (comma separated); default: every model whose folder exists')
    ap.add_argument('--names', default='', help='test packs: model=ITEMTYPE,... puts a model in place of another item type (to look at a model whose own item no level places)')
    a = ap.parse_args()
    for kv in filter(None, a.names.split(',')):
        PROPS[kv.split('=')[0]]['names'] = kv.split('=')[1].split('+')
    for kv in filter(None, a.set.split(',')):
        k, v = kv.split('='); n, f = k.split('.')
        PROPS[n][f] = int(v) if f == 'flags' else float(v)
    for n in list(PROPS):
        if (a.only and n not in a.only.split(',')) or not (pathlib.Path(a.src) / SOURCE.get(n, n) / 'mesh.bin').exists():
            if not a.only: print('pack: no model folder for', n, file=sys.stderr)
            del PROPS[n]
    for kv in filter(None, a.gain.split(',')):
        PROPS[kv.split('=')[0]]['gain'] = float(kv.split('=')[1])
    src = pathlib.Path(a.src); out = pathlib.Path(a.out)
    blob = bytearray(b'GDLPROP1' + struct.pack('<II', 2, len(PROPS)))
    entries, report = [], {}
    for name, cfg in PROPS.items():
        d = src / SOURCE.get(name, name)
        mesh = (d / 'mesh.bin').read_bytes()
        assert mesh[:8] == b'GDLPMSH1'
        nv, ni = struct.unpack_from('<II', mesh, 8)
        verts = mesh[16:16 + nv * 32]; idx = mesh[16 + nv * 32:16 + nv * 32 + ni * 4]
        if cfg.get('mirror'):                      # across x: positions and normals, and the triangle winding
            vv = np.frombuffer(verts, np.float32).reshape(nv, 8).copy(); vv[:, 0] *= -1; vv[:, 3] *= -1; verts = vv.tobytes()
            ii = np.frombuffer(idx, np.uint32).reshape(-1, 3)[:, ::-1].copy(); idx = ii.tobytes()
        size = int(cfg.get('size', a.size))
        rgb = load(d / 'albedo.png', size, 'RGB')
        if (d / 'ao.png').exists():
            # painted-in cavity shading, as the game's own textures carry it (keeps small models readable at a distance)
            ao = load(d / 'ao.png', size, 'L').astype(np.float32) / 255.0
            rgb = np.clip(rgb.astype(np.float32) * (1.0 - cfg.get('ao', 0.6) * (1.0 - ao))[:, :, None], 0, 255).astype(np.uint8)
        rgb = np.clip(rgb.astype(np.float32) * cfg.get('gain', 1.0), 0, 255).astype(np.uint8)
        rgba = np.concatenate([rgb, np.full(rgb.shape[:2] + (1,), 255, np.uint8)], 2)
        w = h = size
        blob += struct.pack('<I', len(cfg['names']))
        for n in cfg['names']:
            blob += n.encode('ascii')[:16].ljust(16, b'\0')
        xyz = np.frombuffer(verts, np.float32).reshape(nv, 8)[:, :3]
        height = float(xyz[:, 1].max() - xyz[:, 1].min())
        cx, cz = 0.5 * (xyz[:, 0].max() + xyz[:, 0].min()), 0.5 * (xyz[:, 2].max() + xyz[:, 2].min())   # the loader's turning axis
        turn = 2.0 * float(np.hypot(xyz[:, 0] - cx, xyz[:, 2] - cz).max())
        fit = cfg['fit'] if 'fit' in cfg else cfg['box'] * height / max(height, turn)
        blob += struct.pack('<fffIII', fit, cfg['spin'], cfg['lift'], cfg['flags'], nv, ni) + verts + idx
        webp = compact_pack.webp_lossless(rgba.tobytes(), w, h)          # version 2: lossless WebP albedo
        blob += struct.pack('<III', w, h, len(webp)) + webp
        # maps: normal xy, roughness / metallic, height / emissive
        nrm = load(d / 'normal.png', size, 'RGB').astype(np.float32) / 255.0
        rough = load(d / 'rough.png', size, 'L').astype(np.float32) / 255.0
        metal = load(d / 'metal.png', size, 'L').astype(np.float32) / 255.0
        emis = load(d / 'emis.png', size, 'L').astype(np.float32) / 255.0
        levels = gdlmat.mip_count(w, h)
        maps = {gdlmat.MAP_NORMAL: (gdlmat.FMT_BC5, gdlmat.pack_bc5_chain(nrm[:, :, 0], nrm[:, :, 1], levels)),
                gdlmat.MAP_RM: (gdlmat.FMT_BC5, gdlmat.pack_bc5_chain(rough, metal, levels))}
        hsh = gdlmat.content_hash(rgba.tobytes(), w, h)
        has_emis = float(emis.max()) > 0.05
        if has_emis:   # without emission the map is unused (gain 0, flat height): the renderer's neutral stand-in is used
            maps[gdlmat.MAP_HE] = (gdlmat.FMT_BC5, gdlmat.pack_bc5_chain(np.full_like(rough, 0.5), emis, levels))
        if all(e.hash != hsh for e in entries): entries.append(gdlmat.Entry(hsh, w, h, levels, maps, cls=0, profile=0, normal_strength=1.0, height_scale=0.0,
                                    emissive_gain=cfg['emissive_gain'] if has_emis else 0.0, rough_bias=0.0,
                                    rt_emission=cfg['rt_emission'] if has_emis else 0.0))
        report[name] = dict(fit=round(fit, 3), vertices=nv, triangles=ni // 3, hash=f'{hsh:016x}', rough=round(float(rough.mean()), 3),
                            metal=round(float(metal.mean()), 3), emissive_max=round(float(emis.max()), 3))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.with_suffix('.gdlprop').write_bytes(bytes(blob))
    gdlmat.write_pack(str(out.with_suffix('.gdlmat')), entries)
    print(json.dumps(report, indent=1))


if __name__ == '__main__':
    main()
