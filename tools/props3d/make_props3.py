"""Round-3 3D pickup models (audit pass 2026-11-28): replacements for records that read badly in the game.

    blender -b --factory-startup -P tools/props3d/make_props3.py -- OUT_DIR [NAME ...] [--preview] [--views]

Uses the helpers of make_props.py / make_props2.py (same folder) and writes the same per-model files (mesh.bin, albedo,
normal, roughness, metallic, emission, ao). Conventions as before: Blender Z up (game y), silhouette in the XZ plane,
about 2 units tall. Our own procedural art, no game data. The heap / treasure builders live in make_props.py (not touched).

  drumstick  CHICKEN: long roast-chicken leg (the first one read as an orange ball from the game camera)
  ham        HAM: ham on the bone, laid on its side so the long silhouette shows
  boot       BOOSTICON: leather boot, gold cuff and straps, two white feathered wings (replaces the generated boot)
  crossbow   XBOWICON: bulky wooden crossbow (part record on the arcade crossbow mesh)
  invul      INVULICON: bright white-silver cube
  phoenix    PHOENIX_ICON: gold phoenix with broad spread wings, red-orange tips, crest and tail fan
"""
import bpy, bmesh, math, os, sys, random
from mathutils import Vector, noise as mnoise
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_props as mp  # noqa: E402
import make_props2 as m2  # noqa: E402  (its argv parsing is harmless: it only reads the same args)
from make_props import (C, G, m_simple, m_gold, m_steel, m_leather, m_gem, nodes_of, tex_coord, noise, ramp, math_node, mix_rgb,
                        bump, setp, cyl, box, sph, torus, from_bm, lathe, sweep, slab, finish, join, add_mod)
from make_props2 import m_feather, feather, mirror_x, consistent_normals, rod, poly_path, stroke

ARGS = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
OUT = os.path.abspath(ARGS[0] if ARGS else 'props3_out')
WANT = [a for a in ARGS[1:] if not a.startswith('--')]


# ------------------------------------------------------------------ food

def m_roast(name='roast_skin3'):
    """Roast chicken skin, darker and richer than the first one (which read orange in sunlit levels): deep brown to amber,
    crackled creases, golden blisters, charred hollows, a satin fat glaze."""
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    big = noise(nt, 3.0, 5, 0.55, co).outputs['Fac']
    wrk = noise(nt, 7.0, 8, 0.65, co, dist=2.5).outputs['Fac']
    crack = ramp(nt, wrk, [(0.46, G(0)), (0.50, G(1)), (0.54, G(0))])
    blis = noise(nt, 24.0, 4, 0.6, co).outputs['Fac']
    pt = nt.nodes.new('ShaderNodeNewGeometry').outputs['Pointiness']
    cav = ramp(nt, pt, [(0.44, G(1)), (0.51, G(0))])
    col = ramp(nt, big, [(0.25, C(0.32, 0.11, 0.03)), (0.50, C(0.58, 0.24, 0.06)), (0.75, C(0.80, 0.40, 0.10)), (0.92, C(0.92, 0.56, 0.18))])
    col = mix_rgb(nt, ramp(nt, blis, [(0.55, G(0)), (0.80, G(0.5))]), col, C(0.80, 0.52, 0.20))
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', crack, 0.55), col, C(0.15, 0.05, 0.015))
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', cav, 0.8), col, C(0.12, 0.04, 0.01))
    rough = ramp(nt, blis, [(0.3, G(0.60)), (0.8, G(0.36))])
    h = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', blis, 0.6), math_node(nt, 'MULTIPLY', crack, -0.5))
    setp(b, nt, base=col, metal=0, rough=rough, normal=bump(nt, h, 0.55, 0.015))
    return mat


def build_drumstick():
    """Roast chicken leg: a long lumpy teardrop of crisp dark-gold meat, a ragged collar of pulled-back flesh, a long ivory bone
    with a two-lobed knuckle. Long and slender enough that it still reads as a drumstick when the game camera foreshortens it."""
    skin, torn = m_roast(), mp.m_torn_meat()
    bone = m_simple('bone', (0.80, 0.74, 0.60), (0.97, 0.94, 0.84), (0.45, 0.65), scale=14.0, bump_s=0.15)
    prof = [(0, -1.00), (0.12, -0.98), (0.25, -0.91), (0.34, -0.78), (0.39, -0.58), (0.40, -0.36), (0.37, -0.12), (0.31, 0.12),
            (0.24, 0.34), (0.17, 0.52), (0.12, 0.64), (0.10, 0.70)]
    meat = lathe(prof, skin, seg=40)
    for v in meat.data.vertices:
        p = v.co.copy()
        lump = mnoise.noise(p * 2.2 + Vector((3.1, 1.7, 0.4))) * 0.13 + mnoise.noise(p * 6.0 + Vector((0.3, 5.2, 2.2))) * 0.025
        r = math.hypot(p.x, p.y)
        if r > 1e-4:
            k = 1.0 + lump / max(0.22, r)
            v.co.x, v.co.y = p.x * k, p.y * k
        bulge = max(0.0, 1.0 - abs(p.z + 0.30) / 0.7)
        v.co.x += 0.08 * bulge
        v.co.y *= 0.92
    add_mod(meat, 'SUBSURF', levels=1, render_levels=1)
    parts = [meat]
    bm = bmesh.new()
    n, z0 = 36, 0.66
    inner, outer, top = [], [], []
    for k in range(n):
        a = 2 * math.pi * k / n
        jag = 0.05 * math.sin(5 * a + 0.7) + 0.035 * math.sin(11 * a + 2.0) + (0.04 if k % 3 == 0 else 0.0)
        inner.append(bm.verts.new((0.095 * math.cos(a), 0.095 * math.sin(a), z0 + 0.20 + jag)))
        top.append(bm.verts.new((0.15 * math.cos(a), 0.15 * math.sin(a), z0 + 0.12 + jag * 0.7)))
        outer.append(bm.verts.new((0.19 * math.cos(a), 0.18 * math.sin(a), z0 - 0.02)))
    for k in range(n):
        k2 = (k + 1) % n
        bm.faces.new((outer[k], outer[k2], top[k2], top[k]))
        bm.faces.new((top[k], top[k2], inner[k2], inner[k]))
    parts.append(from_bm(bm, 'collar', torn))
    parts.append(cyl(0.095, 0.95, (0, 0, 1.18), bone, verts=18, r2=0.082))
    parts.append(cyl(0.10, 0.10, (0, 0, 1.68), bone, verts=18, r2=0.13))
    parts.append(sph(0.155, (-0.12, 0, 1.80), bone, seg=20, scale=(1.0, 0.95, 0.9)))
    parts.append(sph(0.155, (0.12, 0, 1.80), bone, seg=20, scale=(1.0, 0.95, 0.9)))
    parts.append(sph(0.10, (0, 0, 1.84), bone, seg=16))
    return finish(parts, 'drumstick', tilt=-58, smooth=70)


def build_ham():
    """Ham on the bone, lying on its side: long glazed brown joint, pink cut face with a fat rim and the bone ring, a bone
    sticking out of the narrow end. The first version was turned cut-face-on and read as a ball."""
    skin = m_simple('ham', (0.38, 0.12, 0.04), (0.70, 0.30, 0.10), (0.3, 0.5), scale=7.0, bump_s=0.4, coat=0.5, hi=(0.86, 0.48, 0.18))
    cut = m_simple('hamcut', (0.90, 0.40, 0.44), (1.0, 0.62, 0.64), (0.35, 0.5), scale=6.0, bump_s=0.1)
    fat = m_simple('fat', (0.93, 0.84, 0.72), (1.0, 0.95, 0.88), (0.4, 0.6))
    bone = m_simple('bone', (0.74, 0.70, 0.58), (0.96, 0.94, 0.85), (0.5, 0.7), scale=14.0)
    marrow = m_simple('marrow', (0.5, 0.2, 0.15), (0.7, 0.35, 0.3))
    parts = [lathe([(0.0, -0.55), (0.50, -0.55), (0.60, -0.48), (0.66, -0.20), (0.62, 0.15), (0.48, 0.50), (0.32, 0.78), (0.20, 0.96),
                    (0.13, 1.06), (0, 1.08)], skin, seg=32, subsurf=1),
             cyl(0.53, 0.05, (0, 0, -0.55), fat, verts=32), cyl(0.45, 0.05, (0, 0, -0.575), cut, verts=32),
             cyl(0.12, 0.06, (0, 0, -0.60), bone, verts=14), cyl(0.065, 0.06, (0, 0, -0.61), marrow, verts=12),
             cyl(0.075, 0.55, (0, 0, 1.30), bone, verts=12), sph(0.13, (-0.07, 0, 1.58), bone, seg=12), sph(0.13, (0.07, 0, 1.58), bone, seg=12)]
    o = join(parts, 'ham')
    o.rotation_euler = (math.radians(8), math.radians(-72), 0)        # long axis nearly horizontal, cut face down-left and a little to the viewer
    bpy.ops.object.transform_apply(rotation=True)
    mp.shade_smooth(o, 60)
    return o


# ------------------------------------------------------------------ power-ups

def loft(stations, mat, seg=24):
    """Smooth closed solid through elliptical sections. station = (cx, cz, tx, tz, a, b): centre in the XZ plane, unit tangent
    (tx, tz), half extent a along the in-plane normal (-tz, tx), half extent b along y. End rings are capped."""
    bm = bmesh.new()
    rings = []
    for cx, cz, tx, tz, a, b in stations:
        nx, nz = -tz, tx
        ring = []
        for k in range(seg):
            th = 2 * math.pi * k / seg
            ring.append(bm.verts.new((cx + a * math.cos(th) * nx, b * math.sin(th), cz + a * math.cos(th) * nz)))
        rings.append(ring)
    for r0, r1 in zip(rings, rings[1:]):
        for k in range(seg):
            k2 = (k + 1) % seg
            bm.faces.new((r0[k], r0[k2], r1[k2], r1[k]))
    for ring, flip in ((rings[0], True), (rings[-1], False)):
        c = bm.verts.new(tuple(sum(v.co[i] for v in ring) / seg for i in range(3)))
        for k in range(seg):
            k2 = (k + 1) % seg
            bm.faces.new((c, ring[k2], ring[k]) if flip else (c, ring[k], ring[k2]))
    return from_bm(bm, 'loft', mat)


def build_boot():
    """BOOSTICON: a winged boot. A solid lofted leather boot (shaft, ankle bend, long foot with a rounded toe), flat sole and heel,
    a gold cuff and two straps with a buckle, a white feathered wing on each side of the ankle sweeping back and up. Toe to +X."""
    leather = m_leather()
    dark = m_simple('sole', (0.12, 0.07, 0.04), (0.28, 0.17, 0.09), (0.55, 0.8), scale=10.0, bump_s=0.3)
    gold = m_gold('gold', (0.96, 0.72, 0.20))
    white = m_feather('feather', root=(0.84, 0.86, 0.90), tip=(1.0, 1.0, 1.0), axis='X', span=1.0)
    st = []
    for z, a in ((1.40, 0.35), (1.22, 0.34), (1.04, 0.33), (0.86, 0.32), (0.70, 0.31), (0.58, 0.31)):
        st.append((0.0, z, 0.0, -1.0, a, 0.30))
    for k, phi in enumerate((180, 202, 225, 247, 270)):
        r = math.radians(phi)
        st.append((0.35 + 0.35 * math.cos(r), 0.55 + 0.35 * math.sin(r), -math.sin(r), math.cos(r), 0.31 - 0.07 * (k + 1) / 5, 0.30))
    for x, a, b in ((0.55, 0.23, 0.30), (0.75, 0.21, 0.29), (0.95, 0.19, 0.27), (1.12, 0.16, 0.24), (1.24, 0.11, 0.19), (1.31, 0.05, 0.10), (1.33, 0.01, 0.03)):
        st.append((x, 0.20, 1.0, 0.0, a, b))
    parts = [loft(st, leather, seg=24)]
    parts.append(box((1.48, 0.64, 0.07), (0.60, 0, -0.03), dark, bevel=0.03))                                # sole
    parts.append(box((0.36, 0.62, 0.20), (-0.02, 0, -0.01), dark, bevel=0.04))                               # heel
    parts.append(torus(0.355, 0.07, (0, 0, 1.40), gold, rot=(0, 0, 0), seg=40, mseg=10))                     # cuff
    parts.append(torus(0.335, 0.045, (0.0, 0, 1.08), gold, rot=(0, 0, 0), seg=40, mseg=8))                  # strap
    parts.append(torus(0.325, 0.045, (0.0, 0, 0.74), gold, rot=(0, 0, 0), seg=40, mseg=8))                  # lower strap
    parts.append(box((0.10, 0.12, 0.20), (0.335, 0, 1.08), gold, bevel=0.02))                                # buckle
    for side in (-1, 1):                                                                                      # a wing each side of the ankle
        fs = []
        for k in range(8):
            a = math.radians(12 + k * 9.0)                                                                    # angle above horizontal, backwards
            f = feather(1.45 - 0.09 * k, 0.18, white, thick=0.04, curl=0.09)
            f.rotation_euler = (0, -(math.pi - a), 0)
            f.rotation_euler = (0, -(math.pi - a), math.radians(-side * 20))
            f.location = (-0.10, side * (0.37 + 0.016 * (k % 2)), 0.62 + 0.05 * k)
            fs.append(f)
        parts.append(join(fs, 'wing'))
    return finish(parts, 'boot', smooth=45)


def m_phoenix_feather(name='pfeather', base=(0.96, 0.78, 0.16), tip=(0.96, 0.26, 0.05), glow=1.4, span=1.0):
    """Phoenix feathers: gold near the body, red-orange tips (distance from the body axis along x), emissive tips."""
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(co, sep.inputs['Vector'])
    ax = math_node(nt, 'ABSOLUTE', sep.outputs['X'])
    az = math_node(nt, 'ABSOLUTE', math_node(nt, 'SUBTRACT', sep.outputs['Z'], 0.35))
    far = math_node(nt, 'MAXIMUM', math_node(nt, 'MULTIPLY', ax, 1.0 / span), math_node(nt, 'MULTIPLY', az, 0.9))
    g = noise(nt, 70.0, 3, 0.5, co).outputs['Fac']
    c = ramp(nt, far, [(0.30, C(*base)), (0.62, C(0.97, 0.52, 0.10)), (0.95, C(*tip))])
    c = mix_rgb(nt, math_node(nt, 'MULTIPLY', g, 0.22), c, C(0.55, 0.28, 0.04))
    em = ramp(nt, far, [(0.45, G(0.0)), (0.95, G(1.0))])
    setp(b, nt, base=c, metal=0.0, rough=ramp(nt, g, [(0.3, G(0.40)), (0.8, G(0.62))]),
         normal=bump(nt, g, 0.35, 0.01), emis=c, emis_strength=math_node(nt, 'MULTIPLY', em, glow))
    return mat


def build_phoenix():
    """PHOENIX_ICON: gold phoenix seen from the front: small body, round head with a hooked beak and a three-plume crest, broad
    wings spread in a shallow V of overlapping feathers (gold into red-orange tips), a long fanned tail dropping below.
    Wingspan about 2x its height, as the arcade's flat bird (7 wide, 1.6 high)."""
    pf = m_phoenix_feather()
    gold = m_gold('pgold', (0.93, 0.55, 0.10))
    gem = m_gem('pbeak', (1.0, 0.45, 0.05), 1.6)
    parts = [lathe([(0, -0.30), (0.10, -0.20), (0.17, 0.0), (0.16, 0.22), (0.10, 0.40), (0, 0.46)], gold, seg=20, subsurf=1)]      # body
    parts.append(sph(0.115, (0, -0.04, 0.58), gold, scale=(1.0, 1.0, 1.05), seg=18))                                              # head
    beak = cyl(0.05, 0.16, (0, -0.15, 0.56), gem, rot=(math.pi / 2 + 0.25, 0, 0), verts=10, r2=0.006)
    parts.append(beak)
    for ang, ln in ((-24, 0.30), (0, 0.42), (24, 0.30)):                                                                           # crest
        f = feather(ln, 0.045, pf, thick=0.02, curl=0.0)
        f.rotation_euler = (0, -math.radians(90 - ang * 0.8), 0); f.location = (0.0, 0.0, 0.64)
        parts.append(f)
    for side in (-1, 1):
        fs = []
        for k in range(11):                                                                                                         # primaries to coverts
            a = math.radians(-6 + k * 7.2)                                                                                          # outer feather low, inner high
            ln = 1.02 - 0.035 * k if k < 6 else 0.80 - 0.07 * (k - 6)
            f = feather(ln, 0.12 + 0.005 * k, pf, thick=0.03, curl=0.10)
            f.rotation_euler = (0, -a, 0); f.location = (0.10, 0.012 * (k % 3), 0.32 + 0.022 * k)
            fs.append(f)
        o = join(fs, 'wing')
        if side < 0: mirror_x(o)
        parts.append(o)
    for k in range(7):                                                                                                              # tail fan
        a = math.radians(-90 + (k - 3) * 11)
        f = feather(0.95 - 0.04 * abs(k - 3), 0.085, pf, thick=0.03, curl=0.0)
        f.rotation_euler = (0, -a, 0); f.location = (0, 0.0 + 0.008 * k, -0.20)
        parts.append(f)
    return finish(parts, 'phoenix', smooth=40)


def build_crossbow():
    """XBOWICON, frame of the arcade crossbow mesh (as make_props2.build_crossbow): thick banded wooden stock, heavy wooden
    prod limbs with steel tips and gold bands, string, nut, trigger, stirrup. The first version had thin steel limbs that
    disappeared next to the arcade's bulky wooden bow (and next to its glowing bolt)."""
    wood, steel, gold, leather = mp.m_wood(), m_steel(), m_gold('trim', (0.92, 0.66, 0.20)), m_leather()
    string = m_simple('string', (0.55, 0.48, 0.36), (0.80, 0.74, 0.60), (0.7, 0.85))
    z0 = 0.80
    parts = []
    parts.append(box((0.58, 2.10, 0.40), (0, -0.70, z0 - 0.20), wood, bevel=0.07))
    parts.append(box((0.70, 0.95, 0.52), (0, 0.55, z0 - 0.36), wood, rot=(math.radians(-14), 0, 0), bevel=0.09))
    parts.append(box((0.60, 0.30, 0.74), (0, 0.98, z0 - 0.56), wood, rot=(math.radians(-10), 0, 0), bevel=0.09))
    parts.append(box((0.14, 1.85, 0.06), (0, -0.78, z0 + 0.01), steel, bevel=0.02))
    for y in (-1.55, -0.95, -0.30, 0.25):
        parts.append(box((0.62, 0.11, 0.44), (0, y, z0 - 0.20), gold, bevel=0.025))
    parts.append(box((0.60, 0.30, 0.50), (0, -1.78, z0 - 0.18), steel, bevel=0.06))
    parts.append(torus(0.20, 0.045, (0, -2.05, z0 - 0.22), steel, rot=(0, 0, 0), seg=16, mseg=8))
    for sd in (-1, 1):
        arm = sweep(lambda t, sd=sd: (sd * (0.12 + 2.03 * t), -1.70 - 0.35 * math.sin(math.pi * t * 0.85) + 0.25 * t * t, z0 - 0.08),
                    lambda t: 0.19 * (1 - 0.50 * t) + 0.04, wood, steps=22, seg=12, squash=0.62)
        parts.append(arm)
        for t in (0.25, 0.55):                                                                              # gold bands on the limbs
            x = sd * (0.12 + 2.03 * t); y = -1.70 - 0.35 * math.sin(math.pi * t * 0.85) + 0.25 * t * t
            parts.append(sph(0.17 * (1 - 0.5 * t) + 0.06, (x, y, z0 - 0.08), gold, scale=(0.5, 0.5, 0.42), seg=12))
        parts.append(sph(0.11, (sd * 2.15, -1.61, z0 - 0.08), steel, seg=10))
        parts.append(rod((sd * 2.12, -1.61, z0 - 0.04), (0.0, -0.52, z0 + 0.04), 0.03, string))
    parts.append(box((0.34, 0.18, 0.16), (0, -0.52, z0 + 0.05), steel, bevel=0.03))
    parts.append(box((0.10, 0.16, 0.45), (0, 0.10, z0 - 0.62), steel, rot=(math.radians(25), 0, 0), bevel=0.02))
    parts.append(box((0.62, 0.55, 0.06), (0, 0.55, z0 - 0.08), leather, rot=(math.radians(-14), 0, 0), bevel=0.02))
    return finish(parts, 'crossbow', smooth=35)


def build_invul():
    """INVULICON: the same silver reliquary cube as make_props2 but a bright white-silver body: the arcade's cube is nearly white
    and the first version rendered as beige grey (gain 0.72 on a mid-grey steel). Pack it with gain 1.0."""
    orig = m2.m_steel
    m2.m_steel = lambda name='steel', dark=None, light=None: orig(name, (0.82, 0.84, 0.88), (0.99, 0.99, 1.0))
    try:
        return m2.build_invul(False)()
    finally:
        m2.m_steel = orig


MODELS = {'drumstick': build_drumstick, 'ham': build_ham, 'boot': build_boot, 'phoenix': build_phoenix,
          'crossbow': build_crossbow, 'invul': build_invul}


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, fn in MODELS.items():
        if WANT and name not in WANT: continue
        mp.reset()
        try:
            obj = fn()
        except Exception as e:
            import traceback; traceback.print_exc()
            print(f'PROP {name}: FAILED {e}', flush=True); continue
        consistent_normals(obj)
        mp.unwrap(obj)
        d = os.path.join(OUT, name); os.makedirs(d, exist_ok=True)
        mp.bake_all(obj, d)
        nv, nt = mp.export_mesh(obj, os.path.join(d, 'mesh.bin'))
        print(f'PROP {name}: {nv} vertices, {nt} triangles', flush=True)
        if '--preview' in ARGS or '--views' in ARGS:
            sc = bpy.context.scene
            sc.view_settings.view_transform = 'Standard'
            if '--views' in ARGS: mp.views(obj, d)
            else: mp.preview(obj, os.path.join(d, 'preview.png'))


if __name__ == '__main__': main()
