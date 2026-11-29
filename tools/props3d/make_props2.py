"""Round-2 3D pickup models (power-ups, quest items, runes, character coins), procedural, baked like make_props.py.

    blender -b --factory-startup -P tools/props3d/make_props2.py -- OUT_DIR [NAME ...] [--preview] [--views] [--emblems DIR]

Uses the helpers, materials, bake and export of make_props.py (same folder; same output files per model). Everything is
our own procedural art. Coin emblems are height maps made from our own SDXL relief pictures (--emblems DIR, files
em_<name>.png, grey = height); no game texture is read. Model conventions as in make_props.py: Blender Z up (game y), the
picture side of flat things faces -Y / +Y (game z), about 2 units tall.

Part records (crossbow, shields, cubes) are authored in the frame of the arcade draw they replace (measured with
GDL_SCENE_PROPS_LOG=3; build/pickups2/models/inv2): Blender x = game x, Blender y = game z, Blender z = game y.
"""
import bpy, bmesh, math, os, sys, random
from mathutils import Vector, noise as mnoise
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_props as mp  # noqa: E402
from make_props import (C, G, m_simple, m_gold, m_steel, m_iron, m_wood, m_leather, m_gem, nodes_of, tex_coord, noise, ramp,
                        math_node, mix_rgb, bump, setp, done, cyl, box, sph, torus, from_bm, lathe, sweep, slab, blob, finish, join,
                        add_mod, assign)

ARGS = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
OUT = os.path.abspath(ARGS[0] if ARGS else 'props2_out')
EMBLEMS = os.path.abspath(ARGS[ARGS.index('--emblems') + 1]) if '--emblems' in ARGS else ''
WANT = [a for a in ARGS[1:] if not a.startswith('--') and os.path.abspath(a) != EMBLEMS]


# ------------------------------------------------------------------ materials

def m_glow(name, col, strength=4.0, core=None, rough=0.25):
    """Bright emissive inlay (glyphs, lenses, flame enamel): albedo = the light colour, emission on."""
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    n = noise(nt, 18.0, 3, 0.5, co).outputs['Fac']
    hi = core or tuple(min(1.0, c * 0.7 + 0.3) for c in col)
    c = ramp(nt, n, [(0.3, C(*col)), (0.8, C(*hi))])
    setp(b, nt, base=c, metal=0.0, rough=rough, emis=c, emis_strength=strength)
    return mat


def m_stone(name='stone', dark=(0.30, 0.30, 0.31), light=(0.58, 0.57, 0.55), tint=None):
    lo = dark if tint is None else tuple(d * t for d, t in zip(dark, tint))
    hi = light if tint is None else tuple(l * t for l, t in zip(light, tint))
    return m_simple(name, lo, hi, (0.70, 0.92), 0.0, 5.0, 0.7, 30.0, hi=tuple(min(1.0, h * 1.12) for h in hi))


def m_feather(name='feather', root=(0.80, 0.82, 0.86), tip=(0.97, 0.97, 0.99), axis='X', span=1.0, sign=1.0):
    """Wing feathers: white with a cool grey towards the root, fine vane grain along the feather."""
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(co, sep.inputs['Vector'])
    along = math_node(nt, 'MULTIPLY', sep.outputs[axis], sign / span)
    g = noise(nt, 60.0, 3, 0.5, co).outputs['Fac']
    m = nt.nodes.new('ShaderNodeMapping'); nt.links.new(co, m.inputs['Vector']); m.inputs['Scale'].default_value = (90.0, 90.0, 6.0)
    vane = noise(nt, 1.0, 2, 0.4); nt.links.new(m.outputs['Vector'], vane.inputs['Vector'])
    c = ramp(nt, along, [(0.0, C(*root)), (0.75, C(*tip))])
    c = mix_rgb(nt, math_node(nt, 'MULTIPLY', vane.outputs['Fac'], 0.25), c, C(root[0] * 0.75, root[1] * 0.78, root[2] * 0.85))
    setp(b, nt, base=c, metal=0.0, rough=ramp(nt, g, [(0.3, G(0.55)), (0.8, G(0.75))]),
         normal=bump(nt, math_node(nt, 'ADD', vane.outputs['Fac'], math_node(nt, 'MULTIPLY', g, 0.3)), 0.35, 0.01))
    return mat


def m_mirror(name='mirror'):
    return m_simple(name, (0.80, 0.82, 0.86), (0.95, 0.96, 0.98), (0.10, 0.20), 1.0, 3.0, 0.02, 120.0, hi=(1.0, 1.0, 1.0))


def m_enamel(name, col, glow=0.0):
    lightc = tuple(min(1.0, c * 0.5 + 0.45) for c in col)
    return m_simple(name, tuple(c * 0.55 for c in col), col, (0.12, 0.22), 0.0, 9.0, 0.08, 60.0, hi=lightc,
                    emis=col if glow else None, emis_strength=glow, coat=1.0)


def m_parch(name='parchment'):
    return m_simple(name, (0.66, 0.52, 0.32), (0.92, 0.82, 0.60), (0.75, 0.9), 0.0, 6.0, 0.25, 40.0, hi=(0.97, 0.90, 0.72))


def m_ice(name='ice', col=(0.55, 0.82, 1.0), glow=1.2):
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    vor = nt.nodes.new('ShaderNodeTexVoronoi'); vor.inputs['Scale'].default_value = 6.0; nt.links.new(co, vor.inputs['Vector'])
    n = noise(nt, 4.0, 5, 0.6, co).outputs['Fac']
    f = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', vor.outputs['Distance'], 0.6), math_node(nt, 'MULTIPLY', n, 0.4))
    c = ramp(nt, f, [(0.1, C(0.95, 0.99, 1.0)), (0.45, C(*col)), (0.9, C(col[0] * 0.45, col[1] * 0.6, col[2] * 0.85))])
    setp(b, nt, base=c, metal=0.0, rough=0.06, normal=bump(nt, vor.outputs['Distance'], 0.4, 0.02), emis=c,
         emis_strength=math_node(nt, 'MULTIPLY', ramp(nt, f, [(0.1, G(1)), (0.6, G(0.2))]), glow), coat=1.0)
    return mat


def m_bone(name='ivory'):
    return m_simple(name, (0.55, 0.45, 0.30), (0.84, 0.76, 0.58), (0.35, 0.55), 0.0, 8.0, 0.2, 60.0, hi=(0.93, 0.87, 0.70))


# ------------------------------------------------------------------ shape helpers

def poly_path(pts):
    """Piecewise-linear path through pts (x, y, z) by arc length, for sweep()."""
    seg = [(Vector(a) - Vector(b)).length for a, b in zip(pts, pts[1:])]
    total = sum(seg) or 1.0
    def f(t):
        d = t * total
        for (a, b), l in zip(zip(pts, pts[1:]), seg):
            if d <= l or l == seg[-1] and (a, b) == (pts[-2], pts[-1]):
                u = 0.0 if l == 0 else min(1.0, d / l)
                return tuple(a[k] + (b[k] - a[k]) * u for k in range(3))
            d -= l
        return pts[-1]
    return f


def stroke(pts, r, mat, steps=None):
    """A round tube through pts (all at one y) with rounded ends."""
    n = steps or max(4, 4 * len(pts))
    o = sweep(poly_path(pts), lambda t: r, mat, steps=n, seg=8)
    caps = [sph(r, pts[0], mat, seg=8), sph(r, pts[-1], mat, seg=8)]
    return [o] + caps


def rod(a, b, r, mat, verts=8):
    """A cylinder from point a to point b."""
    a, b = Vector(a), Vector(b); d = b - a
    o = cyl(r, d.length, tuple((a + b) / 2), mat, verts=verts)
    o.rotation_euler = d.to_track_quat('Z', 'Y').to_euler()
    return o


def mirror_x(obj):
    """Mirror an object's mesh across x = 0 (left from right); normals are made consistent again in main()."""
    obj.data.transform(mp.Matrix.Scale(-1, 4, (1, 0, 0)))
    obj.data.flip_normals()


def consistent_normals(obj):
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode='EDIT'); bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.mesh.normals_make_consistent(inside=False)
    bpy.ops.object.mode_set(mode='OBJECT')


def deform_noise(obj, amp, scale, seed=0):
    for v in obj.data.vertices:
        p = v.co * scale + Vector((seed * 7.1, seed * 3.3, seed * 1.7))
        v.co += v.normal * (amp * mnoise.noise(p))


def rounded_slab(w, t, h, mat, bevel=0.12, seg=4, sub=2):
    o = box((w, t, h), (0, 0, 0), mat, bevel=0.0)
    add_mod(o, 'BEVEL', width=bevel, segments=seg, limit_method='NONE')
    mp.apply_all(o)
    add_mod(o, 'SUBSURF', levels=sub, render_levels=sub)
    mp.apply_all(o)
    return o


def feather(length, width, mat, thick=0.03, curl=0.0):
    """One flight feather lying along +X in the XZ plane: rounded tip, narrow quill end."""
    n = 14
    top = [(length * i / n, width * (0.35 + 0.65 * math.sin(math.pi * min(1.0, 0.15 + 0.85 * i / n)) ** 0.6)) for i in range(n + 1)]
    bot = [(length * i / n, -width * 0.55 * math.sin(math.pi * min(1.0, 0.1 + 0.9 * i / n)) ** 0.8) for i in range(n, -1, -1)]
    outline = [(x, z + curl * (x / length) ** 2) for x, z in top + bot[1:-1]]
    return slab(outline, thick, mat, bevel=thick * 0.45)


# ------------------------------------------------------------------ power-ups

def build_crossbow():
    """Crossbow lying flat, in the frame of the arcade crossbow mesh (x = bow arms -2.17..2.18, Blender y = game z = nose
    -1.95 .. butt 1.11, height game y 0.98..2.06 -> Blender z 0..1.08). The arcade's glowing bolt rests on top of it."""
    wood, steel, gold, leather = m_wood(), m_steel(), m_gold('trim', (0.92, 0.66, 0.20)), m_leather()
    string = m_simple('string', (0.55, 0.48, 0.36), (0.80, 0.74, 0.60), (0.7, 0.85))
    z0 = 0.80                                                    # top of the stock (the bolt groove), game y 1.78
    parts = []
    # stock: a long tapered beam, nose at -y, butt dropping down at +y
    parts.append(box((0.42, 2.10, 0.30), (0, -0.70, z0 - 0.15), wood, bevel=0.05))
    parts.append(box((0.55, 0.95, 0.42), (0, 0.55, z0 - 0.30), wood, rot=(math.radians(-14), 0, 0), bevel=0.07))
    parts.append(box((0.48, 0.30, 0.62), (0, 0.98, z0 - 0.48), wood, rot=(math.radians(-10), 0, 0), bevel=0.07))   # butt plate drop
    parts.append(box((0.12, 1.85, 0.05), (0, -0.78, z0 + 0.005), steel, bevel=0.015))                          # bolt rail
    for y in (-1.55, -0.95, -0.30, 0.25):
        parts.append(box((0.47, 0.10, 0.35), (0, y, z0 - 0.15), gold, bevel=0.02))
    parts.append(box((0.46, 0.26, 0.40), (0, -1.78, z0 - 0.14), steel, bevel=0.05))                           # nose cap
    parts.append(torus(0.17, 0.035, (0, -2.02, z0 - 0.2), steel, rot=(0, 0, 0), seg=16, mseg=8))               # stirrup
    # prod: two arms sweeping out from the nose and forward to the tips
    for s in (-1, 1):
        arm = sweep(lambda t, s=s: (s * (0.12 + 2.03 * t), -1.70 - 0.35 * math.sin(math.pi * t * 0.85) + 0.25 * t * t, z0 - 0.06),
                    lambda t: 0.10 * (1 - 0.55 * t) + 0.02, steel, steps=22, seg=10, squash=0.55)
        parts.append(arm)
        parts.append(sph(0.07, (s * 2.15, -1.61, z0 - 0.06), gold, seg=10))                                  # nocks
        parts.append(rod((s * 2.12, -1.61, z0 - 0.04), (0.0, -0.52, z0 + 0.04), 0.022, string))              # string
    parts.append(box((0.30, 0.16, 0.14), (0, -0.52, z0 + 0.04), steel, bevel=0.03))                            # nut (string catch)
    parts.append(box((0.09, 0.16, 0.45), (0, 0.10, z0 - 0.55), steel, rot=(math.radians(25), 0, 0), bevel=0.02))   # trigger lever
    parts.append(box((0.50, 0.55, 0.06), (0, 0.55, z0 - 0.05), leather, rot=(math.radians(-14), 0, 0), bevel=0.02))
    return finish(parts, 'crossbow', smooth=35)


def shield_disc(r, depth, mat, seg=48):
    """A domed round plate facing -Y (front), r radius, depth of the dome."""
    o = lathe([(0, depth), (r * 0.35, depth * 0.92), (r * 0.7, depth * 0.62), (r * 0.95, depth * 0.15), (r, 0.0), (r * 0.98, -0.05), (0, -0.04)],
              mat, seg=seg, rot=(math.radians(90), 0, 0))
    return o


def teardrop(w, h, n=28):
    """A flame tongue: round bottom of width w, pointed top h above the bottom's centre (x, z)."""
    pts = []
    for i in range(n):
        a = 2 * math.pi * i / n
        x, z = math.sin(a), -math.cos(a)                         # start at the bottom, counter-clockwise
        if z > 0: x *= (1 - z) ** 1.6; z = z * h / w
        pts.append((x * w * 0.5, z * w * 0.5))
    return pts


def flame_parts(mat_out, mat_in, y, s=1.0):
    """Three tongues (tall middle, leaning sides) and a bright inner core, as plates at y."""
    out = []
    for dx, w, h, rot, m in ((0.0, 0.46, 1.10, 0.0, mat_out), (-0.20, 0.30, 0.62, 0.38, mat_out), (0.20, 0.30, 0.62, -0.38, mat_out),
                             (0.0, 0.24, 0.55, 0.0, mat_in)):
        f = slab(teardrop(w * s, h * s), 0.05 if m is mat_out else 0.06, m, bevel=0.015)
        f.rotation_euler = (0, rot, 0)
        f.location = (dx * s, y + (0.02 if m is mat_in else 0.0) * (1 if y > 0 else -1), (-0.30 if m is mat_out else -0.24) * s)
        out.append(f)
    return out


def build_fire_shield():
    """FIRE SHIELD: the arcade draws a round gold shield with a dark emblem on a folded plaque; here a domed gold round shield,
    rune-ringed rim and a flame emblem in red-orange enamel that glows. Front to -Y (both faces carry the emblem)."""
    gold, dark = m_gold('gold', (0.92, 0.62, 0.14)), m_simple('bronze', (0.22, 0.12, 0.05), (0.45, 0.28, 0.12), (0.4, 0.6), 1.0, 10.0, 0.3, 60.0)
    flame, core = m_enamel('flame', (1.0, 0.32, 0.04), glow=2.2), m_glow('flamecore', (1.0, 0.78, 0.25), 3.5)
    parts = []
    for s in (-1, 1):
        d = shield_disc(0.80, 0.16, gold)
        d.scale = (1, s, 1); parts.append(d)
        parts += flame_parts(flame, core, s * 0.17, 1.45)
        for k in range(12):                                    # studs round the rim
            a = 2 * math.pi * k / 12
            parts.append(sph(0.045, (0.68 * math.cos(a), s * 0.055, 0.68 * math.sin(a)), dark, seg=8))
    parts.append(torus(0.80, 0.06, (0, 0, 0), gold, seg=56, mseg=12))
    return finish(parts, 'fire_shield', smooth=40)


def heater_outline(w=0.80, top=1.0, bottom=-1.15, n=24):
    pts = [(-w, top), (w, top)]
    for i in range(1, n):
        t = i / n
        x = w * math.cos(t * math.pi / 2) ** 0.85
        z = top - 0.35 * (top - bottom) * t - (1 - math.cos(t * math.pi / 2)) * (top - bottom) * 0.65
        pts.append((x, z))
    pts.append((0, bottom))
    for x, z in reversed(pts[2:-1]): pts.append((-x, z))
    return pts


def bolt_outline(s=1.0):
    return [(x * s, z * s) for x, z in ((0.10, 0.70), (0.34, 0.70), (0.05, 0.12), (0.26, 0.12), (-0.22, -0.78), (-0.02, -0.10), (-0.24, -0.10))]


def build_lightning_shield():
    """LIGHTNING SHIELD: the arcade's brown wooden heater shield with a gold rim and a gold lightning bolt; the bolt glows."""
    wood = m_simple('planks', (0.30, 0.15, 0.07), (0.50, 0.27, 0.12), (0.55, 0.75), 0.0, 3.0, 0.5, 25.0, hi=(0.60, 0.36, 0.17))
    gold, bolt = m_gold('gold', (0.95, 0.68, 0.16)), m_glow('bolt', (1.0, 0.82, 0.25), 3.0, core=(1.0, 0.96, 0.75), rough=0.2)
    body = slab(heater_outline(0.78, 0.98, -1.12), 0.20, wood, bevel=0.03)
    rim_pts = heater_outline(0.80, 1.00, -1.15)
    rim = sweep(poly_path([(x, 0, z) for x, z in rim_pts + rim_pts[:1]]), lambda t: 0.065, gold, steps=120, seg=8, squash=1.9)
    parts = [body, rim]
    for s in (-1, 1):
        b = slab(bolt_outline(1.05), 0.06, bolt, bevel=0.02); b.location = (0, s * 0.115, 0.02); parts.append(b)
        for x, z in ((-0.62, 0.82), (0.62, 0.82), (-0.55, -0.20), (0.55, -0.20)):
            parts.append(sph(0.05, (x, s * 0.10, z), gold, seg=8))
    return finish(parts, 'lightning_shield', smooth=35)


def build_reflect_shield():
    """REFLECTIVE ARMOR: the arcade's white plaque in a dark studded frame becomes a polished mirror-steel tower shield in a
    riveted dark iron frame; a faint engraved sunburst keeps it from reading as a blank plate."""
    mirror, iron, gold = m_mirror(), m_iron(), m_gold('trim', (0.92, 0.70, 0.30))
    w, h = 0.68, 1.15
    plate = rounded_slab(2 * w, 0.14, 2 * h, mirror, bevel=0.10, seg=3, sub=1)
    frame_pts = [(-w, -h), (w, -h), (w, h), (-w, h)]
    frame = sweep(poly_path([(x, 0, z) for x, z in frame_pts + frame_pts[:1]]), lambda t: 0.085, iron, steps=64, seg=8, squash=1.4)
    parts = [plate, frame]
    for s in (-1, 1):
        for k in range(10):
            a = 2 * math.pi * k / 10
            parts.append(box((0.035, 0.02, 0.42), (0.26 * math.sin(a), s * 0.075, 0.26 * math.cos(a)), gold, rot=(0, a, 0), bevel=0.008))
        parts.append(sph(0.11, (0, s * 0.07, 0), gold, scale=(1, 0.5, 1), seg=14))
        for x in (-w, 0, w):
            for z in (-h, 0, h):
                if x == 0 and z == 0: continue
                parts.append(sph(0.05, (x, s * 0.07, z), gold, seg=8))
    return finish(parts, 'reflect_shield', smooth=35)


def swirl_outline(k, s=1.0):
    pts = []
    for i in range(30):
        t = i / 29
        a = 4.2 * t + k
        r = 0.08 + 0.42 * t
        pts.append((s * r * math.cos(a), s * r * math.sin(a)))
    return pts


def build_invul(gold_variant):
    """INVULNERABILITY: the arcade's tumbling cube with white fire swirls becomes a bevelled silver reliquary cube with gold
    corners and glowing swirl inlays on every face (GOLD INVULNERABILITY: the same in gold). Cube = the arcade cube's frame."""
    def make():
        if gold_variant:
            body, trim = m_gold('body', (0.95, 0.70, 0.20)), m_simple('dark', (0.30, 0.16, 0.05), (0.55, 0.32, 0.10), (0.3, 0.5), 1.0, 12.0, 0.2, 60.0)
            glow = m_glow('swirl', (1.0, 0.72, 0.20), 3.0, core=(1.0, 0.95, 0.70))
        else:
            body, trim = m_steel('body', (0.55, 0.57, 0.62), (0.85, 0.87, 0.92)), m_gold('trim', (0.95, 0.72, 0.25))
            glow = m_glow('swirl', (1.0, 0.86, 0.55), 3.2, core=(1.0, 0.98, 0.90))
        e = 0.70
        cube = rounded_slab(2 * e * 0.94, 2 * e * 0.94, 2 * e * 0.94, body, bevel=0.10, seg=3, sub=1)
        parts = [cube]
        for k in range(8):                                         # corner caps
            x, y, z = ((k & 1) * 2 - 1) * e * 0.84, ((k >> 1 & 1) * 2 - 1) * e * 0.84, ((k >> 2) * 2 - 1) * e * 0.84
            parts.append(sph(0.16, (x, y, z), trim, seg=12))
        faces = [mp.Matrix.Identity(4), mp.Matrix.Rotation(math.pi, 4, 'Z'), mp.Matrix.Rotation(math.pi / 2, 4, 'Z'),
                 mp.Matrix.Rotation(-math.pi / 2, 4, 'Z'), mp.Matrix.Rotation(math.pi / 2, 4, 'X'), mp.Matrix.Rotation(-math.pi / 2, 4, 'X')]
        for rot in faces:                                          # a glowing double swirl on each of the six faces
            for kk in (0.0, math.pi):
                tube = sweep(poly_path([(u, 0.0, v) for u, v in swirl_outline(kk, 0.95)]), lambda t: 0.035 + 0.025 * t, glow, steps=40, seg=6)
                tube.data.transform(mp.Matrix.Translation((0, -e * 0.94, 0)))
                tube.data.transform(rot)
                parts.append(tube)
        return finish(parts, 'invul', smooth=40)
    return make


def build_halo():
    """ANTI-DEATH halo: a heavy golden ring of light, two rings and a crown of small beads; the arcade's glowing ring is kept."""
    gold, glow = m_gold('gold', (1.0, 0.76, 0.22)), m_glow('halo', (1.0, 0.86, 0.40), 2.6, core=(1.0, 0.97, 0.80), rough=0.2)
    parts = [torus(1.0, 0.10, (0, 0, 0), gold, rot=(0, 0, 0), seg=64, mseg=14),
             torus(1.0, 0.055, (0, 0, 0.13), glow, rot=(0, 0, 0), seg=64, mseg=10)]
    for k in range(16):
        a = 2 * math.pi * k / 16
        parts.append(sph(0.05, (1.0 * math.cos(a), 1.0 * math.sin(a), -0.10), glow, seg=8))
    return finish(parts, 'halo', smooth=50)


def build_spectacles():
    """X-RAY GLASSES: round gold-wire spectacles with glowing green lenses, arms folded back (the arcade picture's green
    lenses and dark frame). Lenses face -Y."""
    gold, glass = m_gold('wire', (0.85, 0.62, 0.20)), m_ice('lens', (0.30, 0.95, 0.35), glow=1.6)
    parts = []
    for s in (-1, 1):
        parts.append(torus(0.42, 0.055, (s * 0.52, 0, 0), gold, rot=(math.pi / 2, 0, 0), seg=40, mseg=10))
        l = sph(0.40, (s * 0.52, 0, 0), glass, scale=(1, 0.16, 1), seg=28); parts.append(l)
        parts += stroke([(s * 0.94, 0, 0.12), (s * 1.02, 0.25, 0.14), (s * 0.95, 0.80, 0.10), (s * 0.65, 1.00, 0.02)], 0.035, gold)
    parts += stroke([(-0.12, 0, 0.10), (-0.05, -0.04, 0.20), (0.05, -0.04, 0.20), (0.12, 0, 0.10)], 0.04, gold)
    return finish(parts, 'spectacles', smooth=45)


def build_levit():
    """LEVITATION: a pair of white feathered wings joined by a gold clasp with a pale blue stone (the white wings of the
    power-up picture), wings raised, facing -Y."""
    white, gold, gem = m_feather('feather', axis='X', span=1.2), m_gold('clasp', (0.95, 0.72, 0.25)), m_gem('stone', (0.35, 0.70, 1.0), 2.0)
    parts = []
    for side in (-1, 1):
        fs = []
        for k in range(7):
            a = math.radians(-20 + k * 14)
            f = feather(1.15 - 0.09 * k, 0.15, white, thick=0.035, curl=0.06)
            f.rotation_euler = (0, -a, 0); f.location = (0.10, 0.015 * (k % 2), 0.03 * k)
            fs.append(f)
        o = join(fs, 'wing')
        if side < 0: mirror_x(o)
        parts.append(o)
    parts.append(sph(0.17, (0, 0, 0.10), gold, scale=(1.0, 0.7, 1.2), seg=16))
    parts.append(sph(0.10, (0, -0.10, 0.12), gem, scale=(1.0, 0.6, 1.2), seg=12))
    return finish(parts, 'levit', smooth=40)


# ------------------------------------------------------------------ boss items, quest items

def build_horn():
    """War horn: curved ivory horn with gold bands, a gold bell rim and mouthpiece."""
    ivory, gold = m_bone(), m_gold('gold', (0.92, 0.66, 0.18))
    path = lambda t: (-0.85 + 1.75 * t, 0.0, 0.55 * math.sin(math.pi * t * 0.9) - 0.35 * t)
    rad = lambda t: 0.06 + 0.30 * t ** 1.7
    parts = [sweep(path, rad, ivory, steps=36, seg=18)]
    for t in (0.18, 0.45, 0.72):
        p = path(t); q = path(t + 0.01)
        a = math.atan2(q[2] - p[2], q[0] - p[0])
        parts.append(torus(rad(t) + 0.02, 0.03, p, gold, rot=(0, math.pi / 2 - a, 0), seg=24, mseg=8))
    p = path(1.0); q = path(0.99); a = math.atan2(p[2] - q[2], p[0] - q[0])
    parts.append(torus(rad(1.0), 0.05, p, gold, rot=(0, math.pi / 2 - a, 0), seg=32, mseg=10))
    p = path(0.0); parts.append(cyl(0.075, 0.12, (p[0] - 0.04, 0, p[2]), gold, rot=(0, math.pi / 2, 0), verts=16))
    parts += stroke([path(0.12), (-0.2, 0.0, -0.12), path(0.82)], 0.022, m_leather())          # carrying strap
    return finish(parts, 'horn', smooth=45)


def build_bosskey():
    """Boss key: a long golden key whose bow is a ring of wings round a red stone (the arcade's per-realm golden staff-keys
    share a long gold shaft and an ornamental head)."""
    gold, gem = m_gold('gold', (0.96, 0.70, 0.18)), m_gem('ruby', (0.90, 0.06, 0.10), 1.8)
    parts = [torus(0.30, 0.07, (0, 0, 0.72), gold, seg=36, mseg=12),
             sph(0.16, (0, 0, 0.72), gem, scale=(1, 0.65, 1), seg=16),
             cyl(0.07, 1.55, (0, 0, -0.18), gold, verts=16),
             cyl(0.13, 0.08, (0, 0, 0.34), gold, bevel=0.02), cyl(0.11, 0.06, (0, 0, 0.22), gold, bevel=0.015),
             sph(0.09, (0, 0, -0.95), gold, seg=12)]
    for s in (-1, 1):                                             # wings either side of the bow
        for k in range(4):
            f = feather(0.42 - 0.06 * k, 0.07, gold, thick=0.04, curl=0.03)
            f.rotation_euler = (0, -math.radians(10 + 24 * k), 0); f.location = (0.26, 0, 0.75)
            o = join([f], 'w')
            if s < 0: mirror_x(o)
            parts.append(o)
    for z, w in ((-0.55, 0.34), (-0.80, 0.30)):                 # bit
        parts.append(box((w, 0.10, 0.13), (w / 2 + 0.04, 0, z), gold, bevel=0.02))
    parts.append(box((0.14, 0.10, 0.38), (0.13, 0, -0.67), gold, bevel=0.02))
    return finish(parts, 'bosskey', smooth=40)


def build_obelisk():
    """Obelisk piece: a blue-grey carved stone obelisk with relief bands, a gold capstone and glowing blue runes (the
    arcade's blue stone panels with carved animals and rune text)."""
    stone = m_stone('stone', (0.24, 0.26, 0.36), (0.48, 0.50, 0.64))
    gold, glow = m_gold('cap', (0.95, 0.72, 0.25)), m_glow('rune', (0.35, 0.65, 1.0), 3.0)
    bm = bmesh.new()
    rings = [(0.36, -1.0), (0.36, -0.86), (0.30, -0.80), (0.29, 0.62), (0.31, 0.66), (0.31, 0.72), (0.0, 1.02)]
    loops = []
    for w, z in rings:
        loops.append([bm.verts.new((w * x, w * y, z)) for x, y in ((-1, -1), (1, -1), (1, 1), (-1, 1))] if w > 0 else [bm.verts.new((0, 0, z))])
    for a, b in zip(loops, loops[1:]):
        for k in range(4):
            if len(b) == 1: bm.faces.new((a[k], a[(k + 1) % 4], b[0]))
            else: bm.faces.new((a[k], a[(k + 1) % 4], b[(k + 1) % 4], b[k]))
    bm.faces.new(list(reversed(loops[0])))
    body = from_bm(bm, 'obelisk', stone)
    add_mod(body, 'BEVEL', width=0.02, segments=2, limit_method='ANGLE')
    parts = [body]
    cap = lathe([(0, 0.72), (0.32, 0.72), (0, 1.03)], gold, seg=4, rot=(0, 0, math.pi / 4)); parts.append(cap)
    glyphs = [[(-0.12, -0.5), (0.12, -0.5)], [(0, -0.6), (0, -0.25)], [(-0.12, 0.0), (0, 0.18), (0.12, 0.0)], [(0, 0.05), (0, 0.45)],
              [(-0.1, 0.3), (0.1, 0.45)]]
    for k in range(4):
        a = k * math.pi / 2
        for g in glyphs:
            pts = [(u, -0.305, z) for u, z in g]
            for o in stroke(pts, 0.028, glow):
                o.data.transform(mp.Matrix.Rotation(a, 4, 'Z')); parts.append(o)
        for z in (-0.72, 0.55):
            band = box((0.62, 0.02, 0.05), (0, -0.30, z), stone, bevel=0.01); band.data.transform(mp.Matrix.Rotation(a, 4, 'Z')); parts.append(band)
    return finish(parts, 'obelisk', smooth=30)


def build_bellows():
    """Blacksmith's bellows: two pear-shaped wooden boards, a pleated leather bag between them, a brass nozzle, handles."""
    wood, leather, brass = m_wood(), m_leather(), m_gold('brass', (0.80, 0.58, 0.22))
    pear = [(0.62 * math.sin(math.pi * t) * (1.0 - 0.45 * t), -0.70 + 1.35 * t) for t in (i / 20 for i in range(21))]
    outline = pear + [(-x, z) for x, z in reversed(pear[1:-1])]
    parts = []
    for y in (-0.22, 0.22):
        b = slab(outline, 0.07, wood, bevel=0.02); b.location = (0, y, 0); parts.append(b)
    for k in range(4):                                            # leather pleats
        s = 0.9 - 0.08 * abs(k - 1.5)
        bag = slab([(x * s * 0.9, z * 0.92) for x, z in outline], 0.10, leather, bevel=0.03); bag.location = (0, -0.15 + 0.1 * k, 0); parts.append(bag)
    parts.append(cyl(0.09, 0.55, (0, 0, -0.95), brass, verts=16, r2=0.04))
    parts.append(cyl(0.11, 0.10, (0, 0, -0.70), brass, verts=16, bevel=0.02))
    for y in (-0.24, 0.24):
        parts.append(cyl(0.05, 0.55, (0, y, 0.85), wood, verts=10)); parts.append(sph(0.08, (0, y, 1.13), brass, seg=10))
    for y in (-0.26, 0.26):
        parts.append(sph(0.05, (0.0, y, 0.15), brass, seg=8))
    return finish(parts, 'bellows', smooth=40)


def build_book():
    """An old tome: thick leather covers with gold corners, a gold clasp and a glowing gold sigil, cream page block. Upright, cover to -Y."""
    leather = m_simple('cover', (0.30, 0.06, 0.05), (0.52, 0.13, 0.09), (0.5, 0.7), 0.0, 8.0, 0.45, 50.0, hi=(0.62, 0.20, 0.12))
    pages, gold, sig = m_parch('pages'), m_gold('gold', (0.95, 0.70, 0.22)), m_glow('sigil', (1.0, 0.80, 0.30), 2.5)
    w, h, t = 0.62, 0.84, 0.34
    parts = [box((2 * w - 0.06, 2 * t - 0.12, 2 * h - 0.08), (0.03, 0, 0), pages, bevel=0.02)]
    for s in (-1, 1):
        parts.append(box((2 * w, 0.07, 2 * h), (0, s * (t - 0.03), 0), leather, bevel=0.03))
        for x, z in ((w, h), (w, -h), (-w, h), (-w, -h)):
            parts.append(box((0.20, 0.09, 0.20), (x - 0.08 * (1 if x > 0 else -1), s * (t - 0.03), z - 0.08 * (1 if z > 0 else -1)), gold, bevel=0.02))
        for o in stroke([(-0.18, s * (t + 0.02), -0.20), (0, s * (t + 0.02), 0.25), (0.18, s * (t + 0.02), -0.20), (-0.18, s * (t + 0.02), -0.20)], 0.035, sig):
            parts.append(o)
        parts.append(sph(0.07, (0, s * (t + 0.02), 0.02), sig, seg=10))
    parts.append(cyl(t + 0.02, 2 * h, (-w, 0, 0), leather, verts=20))                              # spine
    parts.append(box((0.30, 2 * t + 0.10, 0.12), (w + 0.05, 0, 0), gold, bevel=0.03))           # clasp
    return finish(parts, 'book', smooth=30)


def build_ice():
    """Quest ice: a cluster of glowing pale-blue ice crystals on a frosted base."""
    ice, frost = m_ice('ice', (0.50, 0.80, 1.0), glow=1.4), m_ice('frost', (0.80, 0.92, 1.0), glow=0.5)
    rnd = random.Random(3)
    parts = [sph(0.45, (0, 0, -0.75), frost, scale=(1.2, 1.0, 0.5), seg=16)]
    for k, (a, tilt, L, r) in enumerate(((0, 0, 1.7, 0.24), (1.2, 28, 1.15, 0.18), (2.6, 32, 1.0, 0.16), (3.9, 24, 1.25, 0.19), (5.1, 35, 0.85, 0.14))):
        c = cyl(r, L, (0, 0, 0), ice, verts=6, r2=r * 0.85)
        tip = cyl(r * 0.85, r * 1.6, (0, 0, L / 2 + r * 0.8), ice, verts=6, r2=0.0)
        o = join([c, tip], 'cr')
        o.rotation_euler = (math.radians(tilt) * math.cos(a), math.radians(tilt) * math.sin(a), rnd.uniform(0, 1))
        o.location = (0.25 * math.sin(a) * (k > 0), -0.25 * math.cos(a) * (k > 0), -0.70 + L / 2 * math.cos(math.radians(tilt)))
        parts.append(o)
    return finish(parts, 'ice', smooth=20)


def build_javelin():
    """Javelin: a long ash shaft with leather grip, a leaf-shaped steel head and a gold ferrule; leaning a little."""
    wood, steel, gold, leather = m_wood(), m_steel(), m_gold('gold', (0.92, 0.66, 0.18)), m_leather()
    head = slab([(0, 0.62), (0.13, 0.25), (0.11, 0.0), (0.04, -0.06), (-0.04, -0.06), (-0.11, 0.0), (-0.13, 0.25)], 0.05, steel, bevel=0.02)
    head.location = (0, 0, 0.98)
    parts = [cyl(0.045, 2.0, (0, 0, -0.05), wood, verts=12), head,
             cyl(0.06, 0.16, (0, 0, 0.90), gold, verts=12, bevel=0.01), cyl(0.06, 0.40, (0, 0, -0.10), leather, verts=12),
             cyl(0.055, 0.10, (0, 0, -1.03), gold, verts=12, r2=0.02)]
    return finish(parts, 'javelin', tilt=12, smooth=30)


def build_lamp():
    """Genie lamp of gold (the arcade's golden oil lamp): squat body, long spout, curled handle, lid with a knob, small flame."""
    gold, flame = m_gold('gold', (0.96, 0.72, 0.20)), m_glow('flame', (1.0, 0.60, 0.12), 3.5, core=(1.0, 0.92, 0.55))
    body = lathe([(0, -0.30), (0.30, -0.28), (0.50, -0.10), (0.52, 0.05), (0.40, 0.18), (0.22, 0.24), (0.20, 0.30), (0, 0.32)], gold, seg=32, subsurf=1)
    body.scale = (1.0, 0.8, 1.0)
    parts = [body, lathe([(0, -0.48), (0.26, -0.47), (0.22, -0.40), (0.12, -0.30), (0, -0.30)], gold, seg=24),
             lathe([(0, 0.30), (0.20, 0.32), (0.16, 0.42), (0.05, 0.50), (0.07, 0.56), (0, 0.62)], gold, seg=24)]
    parts.append(sweep(lambda t: (0.40 + 0.75 * t, 0.0, 0.02 + 0.28 * t ** 1.5), lambda t: 0.13 * (1 - t) + 0.04, gold, steps=18, seg=12))
    parts.append(sweep(lambda t: (-0.45 - 0.28 * math.sin(math.pi * t), 0.0, 0.18 - 0.36 * t), lambda t: 0.045, gold, steps=16, seg=8))
    fl = sph(0.09, (1.17, 0, 0.42), flame, scale=(1, 1, 1.9), seg=12); parts.append(fl)
    return finish(parts, 'lamp', smooth=45)


def build_parchment():
    """A rolled parchment scroll tied with a red ribbon and a wax seal, the sheet partly unrolled (arcade: scroll and sheet)."""
    paper, red, wax = m_parch(), m_simple('ribbon', (0.45, 0.04, 0.04), (0.75, 0.10, 0.08), (0.5, 0.7)), m_enamel('wax', (0.70, 0.06, 0.05))
    ink = m_simple('ink', (0.20, 0.12, 0.06), (0.30, 0.20, 0.10), (0.7, 0.8))
    parts = [cyl(0.20, 1.5, (0, 0, 0.30), paper, verts=24),
             cyl(0.23, 0.04, (0, 0, 1.06), paper, verts=24), cyl(0.23, 0.04, (0, 0, -0.46), paper, verts=24)]
    sheet = box((1.15, 0.03, 1.40), (0.62, 0.15, 0.30), paper, bevel=0.01)
    add_mod(sheet, 'SIMPLE_DEFORM', deform_method='BEND', angle=math.radians(25), deform_axis='Z')
    parts.append(sheet)
    for z in (0.75, 0.55, 0.35, 0.15, -0.05):
        parts.append(box((0.75, 0.02, 0.035), (0.68, 0.135, z), ink, bevel=0.0))
    parts.append(torus(0.215, 0.035, (0, 0, 0.30), red, rot=(0, 0, 0), seg=24, mseg=8))
    parts.append(cyl(0.13, 0.05, (0, -0.23, 0.30), wax, rot=(math.pi / 2, 0, 0), verts=16, bevel=0.015))
    return finish(parts, 'parchment', tilt=-12, smooth=35)


def build_lantern():
    """Soul lamp: a bronze hanging lantern with a ring, glowing amber panes (the arcade's lantern with lit windows)."""
    bronze = m_simple('bronze', (0.24, 0.14, 0.07), (0.50, 0.32, 0.16), (0.35, 0.55), 1.0, 10.0, 0.3, 60.0, wear=0.8, hi=(0.66, 0.46, 0.24))
    pane, fire = m_glow('pane', (1.0, 0.72, 0.30), 2.4, core=(1.0, 0.92, 0.70), rough=0.15), m_glow('fire', (1.0, 0.55, 0.12), 4.0)
    parts = [lathe([(0, -0.80), (0.42, -0.80), (0.46, -0.70), (0.38, -0.62), (0, -0.62)], bronze, seg=8, rot=(0, 0, math.pi / 8)),
             lathe([(0, 0.40), (0.46, 0.40), (0.42, 0.48), (0.22, 0.72), (0.10, 0.82), (0, 0.84)], bronze, seg=8, rot=(0, 0, math.pi / 8)),
             cyl(0.30, 1.0, (0, 0, -0.11), pane, verts=8, rot=(0, 0, math.pi / 8)),
             sph(0.12, (0, 0, -0.25), fire, scale=(1, 1, 1.6), seg=12),
             torus(0.16, 0.035, (0, 0, 1.0), bronze, seg=20, mseg=8)]
    for k in range(8):
        a = 2 * math.pi * k / 8
        parts.append(box((0.05, 0.05, 1.04), (0.34 * math.cos(a), 0.34 * math.sin(a), -0.11), bronze, bevel=0.01))
    return finish(parts, 'lantern', smooth=30)


def build_soul():
    """A captured soul: a glowing violet-blue spirit orb held in a gold cage of four ribs on a small foot."""
    gold, soul = m_gold('gold', (0.92, 0.68, 0.22)), m_glow('soul', (0.62, 0.40, 1.0), 4.0, core=(0.90, 0.85, 1.0), rough=0.1)
    parts = [sph(0.42, (0, 0, 0.05), soul, seg=28),
             lathe([(0, -0.80), (0.36, -0.78), (0.30, -0.66), (0.14, -0.56), (0.12, -0.42), (0, -0.40)], gold, seg=28)]
    for k in range(4):
        a = k * math.pi / 2
        parts.append(sweep(lambda t, a=a: (0.50 * math.sin(math.pi * t) * math.cos(a) * 1.0, 0, -0.42 + 0.98 * t), lambda t: 0.035, gold, steps=18, seg=6))
        parts[-1].rotation_euler = (0, 0, a)
    parts.append(sph(0.08, (0, 0, 0.60), gold, seg=10))
    parts.append(torus(0.10, 0.03, (0, 0, 0.72), gold, seg=16, mseg=6))
    return finish(parts, 'soul', smooth=40)


def build_sword():
    """Quest sword: a broad steel blade with a fuller, gold cross-guard with a red stone, leather grip and gold pommel."""
    steel, gold, leather, gem = m_steel('blade', (0.50, 0.53, 0.58), (0.86, 0.88, 0.92)), m_gold('gold', (0.95, 0.70, 0.20)), m_leather(), m_gem('ruby', (0.85, 0.05, 0.12), 1.5)
    blade = slab([(-0.10, -0.25), (0.10, -0.25), (0.095, 1.15), (0.0, 1.38), (-0.095, 1.15)], 0.05, steel, bevel=0.02)
    blade.location = (0, 0, -0.05)
    parts = [blade, box((0.62, 0.12, 0.10), (0, 0, -0.32), gold, bevel=0.03),
             sph(0.07, (0.31, 0, -0.32), gold, seg=10), sph(0.07, (-0.31, 0, -0.32), gold, seg=10),
             sph(0.06, (0, 0, -0.32), gem, scale=(1, 1.4, 1), seg=10),
             cyl(0.055, 0.42, (0, 0, -0.58), leather, verts=12), sph(0.10, (0, 0, -0.84), gold, seg=12)]
    return finish(parts, 'sword', tilt=-8, smooth=30)


# ------------------------------------------------------------------ runes and coins

RUNE_COLOURS = {'A': (0.30, 0.55, 1.0), 'B': (1.0, 0.18, 0.12), 'C': (1.0, 0.85, 0.20), 'D': (0.25, 1.0, 0.30), 'E': (0.75, 0.35, 1.0)}
GLYPHS = {   # Futhark-like rune strokes, x right, z up, in about -0.45..0.45 x -0.6..0.6
    'A1': [[(-0.15, -0.55), (-0.15, 0.55)], [(-0.15, 0.10), (0.30, 0.35)], [(-0.15, 0.35), (0.30, 0.58)]],
    'A2': [[(-0.22, -0.55), (-0.22, 0.55), (0.22, 0.25), (0.22, -0.55)]],
    'A3': [[(-0.18, -0.55), (-0.18, 0.55)], [(-0.18, 0.32), (0.20, 0.0), (-0.18, -0.30)]],
    'B1': [[(-0.15, -0.55), (-0.15, 0.55)], [(-0.15, 0.55), (0.25, 0.30)], [(-0.15, 0.25), (0.25, 0.0)]],
    'B2': [[(-0.20, -0.55), (-0.20, 0.55), (0.20, 0.32), (-0.20, 0.08), (0.22, -0.55)]],
    'B3': [[(0.20, 0.45), (-0.20, 0.0), (0.20, -0.45)]],
    'C1': [[(-0.32, -0.50), (0.32, 0.50)], [(0.32, -0.50), (-0.32, 0.50)]],
    'C2': [[(-0.15, -0.55), (-0.15, 0.55), (0.22, 0.30), (-0.15, 0.05)]],
    'C3': [[(-0.22, -0.55), (-0.22, 0.55)], [(0.22, -0.55), (0.22, 0.55)], [(-0.22, 0.20), (0.22, -0.20)]],
    'D1': [[(0.0, -0.55), (0.0, 0.55)], [(-0.25, 0.25), (0.25, -0.15)]],
    'D2': [[(-0.25, 0.10), (-0.05, 0.45), (-0.25, 0.75 - 0.0)], [(0.25, -0.10), (0.05, -0.45), (0.25, -0.75 + 0.0)]],
    'D3': [[(0.0, -0.55), (0.0, 0.55)], [(0.0, 0.55), (0.25, 0.35)], [(0.0, -0.55), (-0.25, -0.35)]],
    'E1': [[(0.0, -0.55), (0.0, 0.55)], [(0.0, 0.05), (-0.32, 0.50)], [(0.0, 0.05), (0.32, 0.50)]],
}


def build_rune(name):
    """Runestone: a rounded grey field stone with the rune cut in and glowing in its colour on both faces."""
    def make():
        col = RUNE_COLOURS[name[0]]
        stone, glow = m_stone('stone'), m_glow('glyph', col, 4.0)
        s = rounded_slab(1.05, 0.42, 1.45, stone, bevel=0.22, seg=4, sub=2)
        deform_noise(s, 0.045, 2.2, seed=ord(name[0]) + int(name[1]))
        parts = [s]
        for side in (-1, 1):
            for st in GLYPHS[name]:
                pts = [(x * -side, side * 0.225, z * 0.95) for x, z in st]
                parts += stroke(pts, 0.05, glow)
        return finish(parts, 'rune', smooth=60)
    return make


COIN_METALS = {   # the arcade coin colours (orange, pale blue, yellow, magenta, green), as metals
    'falcon': ((0.95, 0.48, 0.14), 'copper'), 'jackal': ((0.62, 0.74, 0.95), 'blued silver'), 'goodwiz': ((0.98, 0.78, 0.16), 'gold'),
    'tigress': ((0.92, 0.38, 0.78), 'rose gold'), 'minotaur': ((0.30, 0.80, 0.36), 'verdigris bronze'),
}


def emblem_height(path, n):
    img = bpy.data.images.load(path)
    w, h = img.size; px = list(img.pixels)
    def at(u, v):
        x = min(w - 1, max(0, int(u * (w - 1)))); y = min(h - 1, max(0, int(v * (h - 1))))
        return px[(y * w + x) * 4]
    return at


def relief_disc(at, r, y, sign, depth, mat, n=72):
    """A disc of n x n quads in the XZ plane at y, pushed out along sign*Y by the height map (circle-masked)."""
    bm = bmesh.new(); grid = {}
    for i in range(n + 1):
        for j in range(n + 1):
            x, z = -r + 2 * r * i / n, -r + 2 * r * j / n
            if math.hypot(x, z) > r * 1.02: continue
            hgt = at(0.5 + 0.5 * x / r * (1 if sign < 0 else -1), 0.5 + 0.5 * z / r) if math.hypot(x, z) < r * 0.98 else 0.0
            grid[i, j] = bm.verts.new((x, y + sign * depth * hgt, z))
    for i in range(n):
        for j in range(n):
            q = [grid.get(k) for k in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))]
            if all(q): bm.faces.new(q if sign < 0 else list(reversed(q)))
    return from_bm(bm, 'relief', mat)


def build_char_coin(name):
    """A big coin per secret character, the character's emblem in relief on both faces (our SDXL relief -> height), raised rim."""
    def make():
        col, _ = COIN_METALS[name]
        metal = m_gold(name, col)
        at = emblem_height(os.path.join(EMBLEMS, f'em_{name}.png'), 0)
        parts = [cyl(0.80, 0.10, (0, 0, 0), metal, rot=(math.pi / 2, 0, 0), verts=56, bevel=0.0),
                 torus(0.78, 0.075, (0, 0, 0), metal, seg=64, mseg=10)]
        for s in (-1, 1):
            d = relief_disc(at, 0.66, s * 0.05, s, 0.085, metal)
            add_mod(d, 'DECIMATE', ratio=0.35)
            parts.append(d)
            for k in range(24):                                   # beaded ring inside the rim
                a = 2 * math.pi * k / 24
                parts.append(sph(0.03, (0.70 * math.cos(a), s * 0.055, 0.70 * math.sin(a)), metal, seg=6))
        return finish(parts, 'coin', smooth=35)
    return make


def build_turbo_gem():
    """TURBOPUP gem, in the frame of the arcade's inverted green pyramid (apex down): a cut green stone, pavilion down,
    crown and table up, held by four gold claws."""
    gem, gold = m_gem('emerald', (0.10, 0.85, 0.22), 1.4), m_gold('gold', (0.95, 0.70, 0.20))
    parts = [lathe([(0, 0.0), (0.50, 0.62), (0.50, 0.66), (0.30, 0.98), (0, 1.0)], gem, seg=8, rot=(0, 0, math.pi / 8)),
             torus(0.51, 0.035, (0, 0, 0.64), gold, rot=(0, 0, 0), seg=32, mseg=8)]
    for k in range(4):
        a = k * math.pi / 2 + math.pi / 4
        parts.append(box((0.07, 0.07, 0.36), (0.47 * math.cos(a), 0.47 * math.sin(a), 0.70), gold, rot=(0, 0, a), bevel=0.02))
    return finish(parts, 'turbo_gem', smooth=20)


def build_turbo_ring():
    """TURBOPUP yellow cup (the arcade's open square frustum, 0.36 -> 0.72 wide, y -0.25..0.25): a flared ring of yellow
    energy with a gold lip, the same size so it pulses with the arcade cup."""
    glow, gold = m_enamel('energy', (1.0, 0.78, 0.04), glow=3.5), m_gold('gold', (0.95, 0.70, 0.20))
    o = lathe([(0.40, -0.25), (0.46, -0.25), (0.78, 0.22), (0.72, 0.25), (0.40, -0.20)], glow, seg=40)
    return finish([o, torus(0.76, 0.03, (0, 0, 0.24), gold, rot=(0, 0, 0), seg=40, mseg=8)], 'turbo_ring', smooth=40)


def build_turbo_t():
    """TURBOPUP red "T" cup (the arcade's frustum 0.72 -> 1.08 wide, y 0.25..0.76, red sides, "T" on the lid): a red enamel
    dish with a gold rim and a raised gold T on its lid, the T facing up to the game's camera."""
    red, gold = m_enamel('red', (0.92, 0.06, 0.05), glow=1.2), m_gold('gold', (0.98, 0.74, 0.20))
    parts = [lathe([(0, 0.25), (0.72, 0.25), (1.08, 0.70), (1.06, 0.76), (0, 0.74)], red, seg=48),
             torus(1.07, 0.04, (0, 0, 0.75), gold, rot=(0, 0, 0), seg=48, mseg=8)]
    for size, loc in (((1.10, 0.30, 0.10), (0, 0.32, 0.80)), ((0.30, 1.05, 0.10), (0, -0.18, 0.80))):
        parts.append(box(size, loc, gold, bevel=0.03))
    return finish(parts, 'turbo_t', smooth=35)


def build_invis_core():
    """INVISIBILITY: the arcade's glassy see-through shard stays (drawn over it); inside it a pale blue-white crystal heart,
    a long bipyramid with a soft cold glow, so the ghostly shard has a bright core."""
    glow, ice = m_glow('heart', (0.55, 0.80, 1.0), 2.4, core=(0.92, 0.97, 1.0), rough=0.1), m_ice('ice', (0.70, 0.88, 1.0), glow=1.0)
    parts = [lathe([(0, -1.0), (0.26, -0.15), (0.26, 0.15), (0, 1.0)], glow, seg=6),
             lathe([(0, -0.55), (0.12, -0.1), (0.12, 0.1), (0, 0.55)], ice, seg=6, loc=(0.24, 0.0, -0.35), rot=(0, 0.35, 0)),
             lathe([(0, -0.45), (0.10, -0.08), (0.10, 0.08), (0, 0.45)], ice, seg=6, loc=(-0.22, 0.05, 0.30), rot=(0, -0.4, 0.5))]
    return finish(parts, 'invis_core', smooth=15)


MODELS = {
    'turbo_gem': build_turbo_gem, 'turbo_ring': build_turbo_ring, 'turbo_t': build_turbo_t,
    'crossbow': build_crossbow,
    'fire_shield': build_fire_shield, 'lightning_shield': build_lightning_shield, 'reflect_shield': build_reflect_shield,
    'invul': build_invul(False), 'invul_gold': build_invul(True), 'halo': build_halo,
    'spectacles': build_spectacles, 'levit': build_levit, 'invis_core': build_invis_core,
    'horn': build_horn, 'bosskey': build_bosskey, 'obelisk': build_obelisk,
    'q_bellows': build_bellows, 'q_book': build_book, 'q_ice': build_ice, 'q_javelin': build_javelin, 'q_lamp': build_lamp,
    'q_parchment': build_parchment, 'q_lantern': build_lantern, 'q_soul': build_soul, 'q_sword': build_sword,
}
for _r in GLYPHS: MODELS['rune_' + _r.lower()] = build_rune(_r)
for _c in COIN_METALS: MODELS['coin_' + _c] = build_char_coin(_c)


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, fn in MODELS.items():
        if WANT and name not in WANT: continue
        mp.reset()
        try:
            obj = fn()
        except Exception as e:                                   # report and go on with the next model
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
