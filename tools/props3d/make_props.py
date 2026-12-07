"""Builds the 3D pickup models (MODELS below: keys, food, potions, treasure, power-ups) in Blender and bakes their PBR maps.

    blender -b --factory-startup -P tools/props3d/make_props.py -- OUT_DIR [NAME ...] [--preview]

Per model, OUT_DIR/<name>/ receives:
    mesh.bin      "GDLPMSH1", u32 vertex_count, u32 index_count, then per vertex 8 floats (game object space: x, y up, z;
                  normal x, y, z; u, v with v growing down the image), then u32 indices
    albedo.png    base colour (sRGB, alpha 255)
    normal.png    tangent-space normal (DirectX convention: green = down the image), from the shader bump
    rough.png     roughness (grey)
    metal.png     metallic (grey)
    emis.png      emission mask (grey)
    preview.png   Cycles look-dev render (with --preview)

Everything is procedural (no downloaded art). Style target: Gauntlet Dark Legacy pickups, chunky and saturated, read
from a high three-quarter camera at small screen size.
"""
import bpy, bmesh, math, os, struct, sys
from mathutils import Vector, Matrix

ARGS = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
OUT = os.path.abspath(ARGS[0] if ARGS else 'props_out')
PREVIEW = '--preview' in ARGS
VIEWS = '--views' in ARGS          # extra look-dev renders from several angles (views_<k>.png)
WANT = [a for a in ARGS[1:] if not a.startswith('--')]
BAKE = 512


# ------------------------------------------------------------------ helpers

def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'GPU'
    try:
        prefs = bpy.context.preferences.addons['cycles'].preferences
        prefs.compute_device_type = 'OPTIX'
        prefs.get_devices()
        for d in prefs.devices: d.use = True
    except Exception:
        sc.cycles.device = 'CPU'
    sc.cycles.samples = 16
    return sc


def nodes_of(mat):
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes): nt.nodes.remove(n)
    out = nt.nodes.new('ShaderNodeOutputMaterial')
    bsdf = nt.nodes.new('ShaderNodeBsdfPrincipled')
    nt.links.new(bsdf.outputs['BSDF'], out.inputs['Surface'])
    return nt, bsdf, out


def tex_coord(nt):
    return nt.nodes.new('ShaderNodeTexCoord').outputs['Object']


def noise(nt, scale, detail=6.0, rough=0.6, coord=None, dist=0.0):
    n = nt.nodes.new('ShaderNodeTexNoise')
    n.inputs['Scale'].default_value = scale
    n.inputs['Detail'].default_value = detail
    n.inputs['Roughness'].default_value = rough
    if 'Distortion' in n.inputs: n.inputs['Distortion'].default_value = dist
    if coord is not None: nt.links.new(coord, n.inputs['Vector'])
    return n


def ramp(nt, fac, stops):
    r = nt.nodes.new('ShaderNodeValToRGB')
    el = r.color_ramp.elements
    while len(el) > 1: el.remove(el[-1])
    el[0].position = stops[0][0]; el[0].color = stops[0][1]
    for p, c in stops[1:]:
        e = el.new(p); e.color = c
    nt.links.new(fac, r.inputs['Fac'])
    return r.outputs['Color']


def math_node(nt, op, a, b=None, clamp=False):
    m = nt.nodes.new('ShaderNodeMath'); m.operation = op; m.use_clamp = clamp
    for i, v in enumerate((a, b)):
        if v is None: continue
        if isinstance(v, (int, float)): m.inputs[i].default_value = v
        else: nt.links.new(v, m.inputs[i])
    return m.outputs[0]


def mix_rgb(nt, fac, a, b, blend='MIX'):
    m = nt.nodes.new('ShaderNodeMix'); m.data_type = 'RGBA'; m.blend_type = blend
    def put(sock, v):
        if isinstance(v, (tuple, list)): sock.default_value = v
        elif isinstance(v, (int, float)): sock.default_value = v
        else: nt.links.new(v, sock)
    put(m.inputs[0], fac); put(m.inputs[6], a); put(m.inputs[7], b)
    return m.outputs[2]


def bump(nt, height, strength, distance=0.02):
    b = nt.nodes.new('ShaderNodeBump')
    b.inputs['Strength'].default_value = strength
    b.inputs['Distance'].default_value = distance
    nt.links.new(height, b.inputs['Height'])
    return b.outputs['Normal']


def link(nt, a, sock):
    if isinstance(a, (int, float)): sock.default_value = a
    elif isinstance(a, (tuple, list)): sock.default_value = a
    else: nt.links.new(a, sock)


def setp(bsdf, nt, base=None, metal=None, rough=None, normal=None, emis=None, emis_strength=None, coat=None):
    if base is not None: link(nt, base, bsdf.inputs['Base Color'])
    if metal is not None: link(nt, metal, bsdf.inputs['Metallic'])
    if rough is not None: link(nt, rough, bsdf.inputs['Roughness'])
    if normal is not None: link(nt, normal, bsdf.inputs['Normal'])
    if emis is not None: link(nt, emis, bsdf.inputs['Emission Color'])
    if emis_strength is not None: link(nt, emis_strength, bsdf.inputs['Emission Strength'])
    if coat is not None: link(nt, coat, bsdf.inputs['Coat Weight'])


def shade_smooth(obj, angle=50):
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    try:
        bpy.ops.object.shade_auto_smooth(angle=math.radians(angle))
    except Exception:
        bpy.ops.object.shade_smooth()


def add_mod(obj, kind, **kw):
    m = obj.modifiers.new(kind.lower(), kind)
    for k, v in kw.items(): setattr(m, k, v)
    return m


def apply_all(obj):
    bpy.context.view_layer.objects.active = obj
    for o in bpy.context.selected_objects: o.select_set(False)
    obj.select_set(True)
    for m in list(obj.modifiers): bpy.ops.object.modifier_apply(modifier=m.name)


def assign(obj, mat):
    obj.data.materials.clear(); obj.data.materials.append(mat)


def join(objs, name):
    bpy.context.view_layer.update()          # matrices of transforms set from Python (join reads matrix_world)
    for o in objs: apply_all(o)
    for o in bpy.context.view_layer.objects: o.select_set(False)
    for o in objs: o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.object.join()
    ob = bpy.context.view_layer.objects.active
    ob.name = name
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    return ob


# ------------------------------------------------------------------ materials

def C(r, g, b):
    """A colour given as the game shows it (display / sRGB values) -> Blender's linear value. The scene renderer uses texels
    as display colours, so the baked albedo must hold the display value."""
    f = lambda c: c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    return (f(r), f(g), f(b), 1.0)


def G(v):
    return (v, v, v, 1.0)


def m_simple(name, dark, light, rough=(0.45, 0.65), metal=0.0, scale=8.0, bump_s=0.25, fine=50.0, emis=None, emis_strength=0.0,
             coat=None, hi=None, wear=0.0):
    """One noise-shaded surface: colour from dark to light (optional third stop hi), roughness range, fine grain in the bump.
    wear (metals): edges are rubbed bright and smooth, cavities hold dark rough grime (from the mesh's pointiness)."""
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    n = noise(nt, scale, 6, 0.6, co).outputs['Fac']
    f = noise(nt, fine, 3, 0.5, co).outputs['Fac']
    stops = [(0.3, C(*dark)), (0.68, C(*light))]
    if hi: stops.append((0.9, C(*hi)))
    col = ramp(nt, n, stops)
    r = ramp(nt, math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', n, 0.7), math_node(nt, 'MULTIPLY', f, 0.3)), [(0.3, G(rough[0])), (0.8, G(rough[1]))])
    h = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', n, 0.6), math_node(nt, 'MULTIPLY', f, 0.4))
    if wear:
        pt = nt.nodes.new('ShaderNodeNewGeometry').outputs['Pointiness']
        edge = math_node(nt, 'MULTIPLY', ramp(nt, pt, [(0.50, G(0)), (0.56, G(1))]), wear)
        cav = math_node(nt, 'MULTIPLY', ramp(nt, pt, [(0.43, G(1)), (0.50, G(0))]), wear)
        top = hi or light
        col = mix_rgb(nt, edge, col, C(min(1.0, top[0] * 1.08), min(1.0, top[1] * 1.08), min(1.0, top[2] * 1.15)))
        col = mix_rgb(nt, cav, col, C(dark[0] * 0.45, dark[1] * 0.42, dark[2] * 0.4))
        r = math_node(nt, 'ADD', math_node(nt, 'SUBTRACT', r, math_node(nt, 'MULTIPLY', edge, 0.12)), math_node(nt, 'MULTIPLY', cav, 0.3), clamp=True)
    setp(b, nt, base=col, metal=metal, rough=r, normal=bump(nt, h, bump_s, 0.01), coat=coat)
    if emis: setp(b, nt, emis=C(*emis), emis_strength=emis_strength)
    return mat


def m_gold(name='gold', mid=(0.88, 0.54, 0.09)):
    return m_simple(name, (mid[0] * 0.66, mid[1] * 0.52, mid[2] * 0.35), mid, (0.36, 0.56), 1.0, 16.0, 0.2, 70.0, wear=0.8, hi=(min(1.0, mid[0] * 1.06), min(1.0, mid[1] * 1.25), min(1.0, mid[2] * 2.6 if mid[2] < 0.3 else mid[2] * 1.12)))


def m_steel(name='steel', dark=(0.30, 0.32, 0.37), light=(0.56, 0.59, 0.65)):
    return m_simple(name, dark, light, (0.25, 0.5), 1.0, 7.0, 0.3, 80.0, wear=0.8)


def m_iron():
    return m_simple('iron', (0.13, 0.13, 0.15), (0.30, 0.30, 0.33), (0.4, 0.7), 1.0, 10.0, 0.5, 40.0)


def m_wood():
    mat = bpy.data.materials.new('wood'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    w = nt.nodes.new('ShaderNodeTexWave'); w.wave_type = 'RINGS'; w.rings_direction = 'Z'
    w.inputs['Scale'].default_value = 6.0; w.inputs['Distortion'].default_value = 9.0; w.inputs['Detail'].default_value = 4.0
    nt.links.new(co, w.inputs['Vector'])
    n = noise(nt, 25.0, 5, 0.6, co).outputs['Fac']
    c = ramp(nt, math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', w.outputs['Fac'], 0.7), math_node(nt, 'MULTIPLY', n, 0.3)),
             [(0.2, C(0.36, 0.21, 0.10)), (0.6, C(0.60, 0.38, 0.19)), (0.9, C(0.72, 0.50, 0.28))])
    setp(b, nt, base=c, metal=0, rough=0.62, normal=bump(nt, w.outputs['Fac'], 0.35))
    return mat


def m_leather():
    mat = bpy.data.materials.new('leather'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(co, sep.inputs['Vector'])
    spiral = math_node(nt, 'FRACT', math_node(nt, 'MULTIPLY', sep.outputs['Z'], 9.0))
    groove = ramp(nt, spiral, [(0.0, G(0)), (0.12, G(1)), (0.88, G(1)), (1.0, G(0))])
    n = noise(nt, 40.0, 6, 0.6, co).outputs['Fac']
    c = mix_rgb(nt, n, C(0.36, 0.18, 0.09), C(0.52, 0.28, 0.14))
    c = mix_rgb(nt, math_node(nt, 'SUBTRACT', 1.0, groove), c, C(0.16, 0.08, 0.04))
    setp(b, nt, base=c, metal=0, rough=0.55, normal=bump(nt, math_node(nt, 'ADD', groove, math_node(nt, 'MULTIPLY', n, 0.3)), 0.6, 0.03))
    return mat


def m_gem(name='gem', col=(0.85, 0.05, 0.12), glow=1.5):
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    vor = nt.nodes.new('ShaderNodeTexVoronoi'); vor.inputs['Scale'].default_value = 9.0; nt.links.new(co, vor.inputs['Vector'])
    facet = vor.outputs['Distance']
    lightc = tuple(min(1.0, c * 0.5 + 0.5) for c in col)
    c = ramp(nt, facet, [(0.0, C(*lightc)), (0.45, C(*col)), (1.0, C(col[0] * 0.45, col[1] * 0.45, col[2] * 0.45))])
    setp(b, nt, base=c, metal=0.0, rough=0.08, normal=bump(nt, facet, 0.5, 0.02), emis=C(*col), emis_strength=glow)
    return mat


def m_liquid(name, col, glow=1.2):
    """Potion: glass full of glowing liquid. Deep colour at the bottom and the rim of the belly, a brighter core and slow
    soft swirls, a pale meniscus band near the top: depth painted in, since the game draws the bottle opaque."""
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(co, sep.outputs[0].node.inputs['Vector'])
    n = noise(nt, 1.6, 3, 0.45, co, dist=1.2).outputs['Fac']
    lightc = tuple(min(1.0, c * 0.6 + 0.35) for c in col)
    darkc = tuple(c * 0.42 for c in col)
    height = ramp(nt, sep.outputs['Z'], [(-0.75, G(0)), (0.05, G(0.75)), (0.30, G(1))])          # 0 at the base
    f = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', height, 0.65), math_node(nt, 'MULTIPLY', n, 0.35))
    c = ramp(nt, f, [(0.15, C(*darkc)), (0.55, C(*col)), (0.92, C(*lightc))])
    setp(b, nt, base=c, metal=0.0, rough=0.06, normal=bump(nt, n, 0.04, 0.01), emis=C(*col),
         emis_strength=math_node(nt, 'MULTIPLY', f, glow * 1.3), coat=1.0)
    return mat


def m_rune(col=(0.3, 0.8, 1.0), strength=14.0):
    """Dark steel with glowing engraved runes (hammer head)."""
    mat = bpy.data.materials.new('rune'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    g = noise(nt, 7.0, 8, 0.7, co).outputs['Fac']
    vor = nt.nodes.new('ShaderNodeTexVoronoi'); vor.feature = 'DISTANCE_TO_EDGE'; vor.inputs['Scale'].default_value = 3.0
    nt.links.new(co, vor.inputs['Vector'])
    pick = noise(nt, 2.0, 2, 0.5, co).outputs['Fac']
    line = ramp(nt, vor.outputs['Distance'], [(0.0, G(1)), (0.04, G(0))])
    line = math_node(nt, 'MULTIPLY', line, ramp(nt, pick, [(0.38, G(0)), (0.48, G(1))]))
    c = ramp(nt, g, [(0.3, C(0.27, 0.29, 0.35)), (0.7, C(0.50, 0.53, 0.60))])
    c = mix_rgb(nt, line, c, C(0.35, 0.75, 1.0))
    rough = ramp(nt, g, [(0.4, G(0.25)), (1.0, G(0.5))])
    setp(b, nt, base=c, metal=math_node(nt, 'SUBTRACT', 1.0, line), rough=rough,
         normal=bump(nt, math_node(nt, 'SUBTRACT', g, math_node(nt, 'MULTIPLY', line, 1.5)), 0.5, 0.02),
         emis=C(*col), emis_strength=math_node(nt, 'MULTIPLY', line, strength))
    return mat


def m_apple(green=False):
    mat = bpy.data.materials.new('apple'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(co, sep.inputs['Vector'])
    mapping = nt.nodes.new('ShaderNodeMapping'); nt.links.new(co, mapping.inputs['Vector'])
    mapping.inputs['Scale'].default_value = (14.0, 14.0, 1.6)
    streak = noise(nt, 1.0, 4, 0.55); nt.links.new(mapping.outputs['Vector'], streak.inputs['Vector'])
    blotch = noise(nt, 3.5, 5, 0.6, co).outputs['Fac']
    speck = noise(nt, 90.0, 2, 0.5, co).outputs['Fac']
    top = ramp(nt, sep.outputs['Z'], [(0.0, G(0)), (0.3, G(0.25)), (0.5, G(1))])
    if green:
        body = ramp(nt, streak.outputs['Fac'], [(0.35, C(0.25, 0.50, 0.05)), (0.55, C(0.45, 0.78, 0.10)), (0.85, C(0.70, 0.92, 0.25))])
        blush, tcol = C(0.80, 0.90, 0.30), C(0.75, 0.85, 0.30)
    else:
        body = ramp(nt, streak.outputs['Fac'], [(0.35, C(0.62, 0.03, 0.06)), (0.55, C(0.90, 0.08, 0.07)), (0.85, C(1.0, 0.30, 0.12))])
        blush, tcol = C(0.98, 0.78, 0.22), C(0.93, 0.80, 0.25)
    c = mix_rgb(nt, math_node(nt, 'MULTIPLY', math_node(nt, 'ADD', blotch, -0.5), 0.6, clamp=True), body, blush)
    c = mix_rgb(nt, ramp(nt, speck, [(0.74, G(0)), (0.8, G(0.4))]), c, C(1.0, 0.9, 0.55))
    c = mix_rgb(nt, top, c, tcol)
    rough = ramp(nt, blotch, [(0.3, G(0.22)), (0.8, G(0.4))])
    setp(b, nt, base=c, metal=0.0, rough=rough, normal=bump(nt, blotch, 0.1, 0.01), coat=0.4)
    return mat


def m_leaf():
    mat = bpy.data.materials.new('leaf'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    n = noise(nt, 18.0, 6, 0.6, co).outputs['Fac']
    c = ramp(nt, n, [(0.3, C(0.14, 0.42, 0.08)), (0.75, C(0.40, 0.72, 0.16))])
    setp(b, nt, base=c, metal=0, rough=0.45, normal=bump(nt, n, 0.3))
    return mat


def m_meat_cut():
    """Raw / cured meat face: red with pale marbling."""
    mat = bpy.data.materials.new('meatcut'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    n = noise(nt, 5.0, 5, 0.6, co, dist=3.0).outputs['Fac']
    c = ramp(nt, n, [(0.30, C(0.62, 0.05, 0.10)), (0.55, C(0.86, 0.12, 0.16)), (0.70, C(0.93, 0.30, 0.30)), (0.76, C(1.0, 0.80, 0.76))])
    setp(b, nt, base=c, metal=0, rough=0.35, normal=bump(nt, n, 0.15), coat=0.3)
    return mat


def m_pineapple():
    mat = bpy.data.materials.new('pine'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    vor = nt.nodes.new('ShaderNodeTexVoronoi'); vor.feature = 'DISTANCE_TO_EDGE'; vor.inputs['Scale'].default_value = 5.5
    nt.links.new(co, vor.inputs['Vector'])
    d = vor.outputs['Distance']
    c = ramp(nt, d, [(0.0, C(0.30, 0.17, 0.05)), (0.10, C(0.72, 0.45, 0.10)), (0.35, C(0.95, 0.72, 0.18))])
    setp(b, nt, base=c, metal=0, rough=0.6, normal=bump(nt, ramp(nt, d, [(0.0, G(0)), (0.25, G(1))]), 1.0, 0.05))
    return mat


def m_coins():
    """A heap of coins: gold broken into coin-sized cells."""
    mat = bpy.data.materials.new('coins'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    vor = nt.nodes.new('ShaderNodeTexVoronoi'); vor.feature = 'DISTANCE_TO_EDGE'; vor.inputs['Scale'].default_value = 6.0
    nt.links.new(co, vor.inputs['Vector'])
    d = vor.outputs['Distance']
    c = ramp(nt, d, [(0.0, C(0.45, 0.25, 0.04)), (0.08, C(0.90, 0.62, 0.12)), (0.4, C(1.0, 0.86, 0.38))])
    setp(b, nt, base=c, metal=1.0, rough=ramp(nt, d, [(0.0, G(0.6)), (0.15, G(0.25))]),
         normal=bump(nt, ramp(nt, d, [(0.0, G(0)), (0.12, G(1))]), 1.0, 0.04))
    return mat


# ------------------------------------------------------------------ mesh kit (Blender Z up; the model turns about Z)

def done(o, mat, bevel=0.0, seg=2):
    assign(o, mat)
    if bevel: add_mod(o, 'BEVEL', width=bevel, segments=seg, limit_method='ANGLE')
    return o


def cyl(r, depth, loc, mat, rot=(0, 0, 0), verts=24, bevel=0.0, r2=None):
    if r2 is None: bpy.ops.mesh.primitive_cylinder_add(vertices=verts, radius=r, depth=depth, location=loc)
    else: bpy.ops.mesh.primitive_cone_add(vertices=verts, radius1=r, radius2=r2, depth=depth, location=loc)
    o = bpy.context.active_object; o.rotation_euler = rot
    return done(o, mat, bevel)


def box(size, loc, mat, rot=(0, 0, 0), bevel=0.02, seg=3):
    bpy.ops.mesh.primitive_cube_add(size=1, location=loc)
    o = bpy.context.active_object; o.scale = size; o.rotation_euler = rot
    bpy.ops.object.transform_apply(scale=True)
    return done(o, mat, bevel, seg)


def sph(r, loc, mat, scale=(1, 1, 1), seg=24, rot=(0, 0, 0)):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=seg, ring_count=seg // 2, radius=r, location=loc)
    o = bpy.context.active_object; o.scale = scale; o.rotation_euler = rot
    return done(o, mat)


def torus(R, r, loc, mat, rot=(math.pi / 2, 0, 0), seg=40, mseg=14):
    bpy.ops.mesh.primitive_torus_add(major_radius=R, minor_radius=r, major_segments=seg, minor_segments=mseg, location=loc)
    o = bpy.context.active_object; o.rotation_euler = rot
    return done(o, mat)


def from_bm(bm, name, mat):
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name); bm.to_mesh(me); bm.free()
    o = bpy.data.objects.new(name, me); bpy.context.collection.objects.link(o)
    bpy.context.view_layer.objects.active = o
    return done(o, mat)


def lathe(profile, mat, seg=28, loc=(0, 0, 0), rot=(0, 0, 0), subsurf=0):
    """Solid of revolution about Z from (radius, z) points, bottom to top."""
    bm = bmesh.new()
    rings = []
    for r, z in profile:
        if r <= 1e-6: rings.append([bm.verts.new((0, 0, z))])
        else: rings.append([bm.verts.new((r * math.cos(2 * math.pi * k / seg), r * math.sin(2 * math.pi * k / seg), z)) for k in range(seg)])
    for a, b in zip(rings, rings[1:]):
        for k in range(seg):
            k2 = (k + 1) % seg
            if len(a) == 1 and len(b) == 1: continue
            if len(a) == 1: bm.faces.new((a[0], b[k2], b[k]))
            elif len(b) == 1: bm.faces.new((a[k], a[k2], b[0]))
            else: bm.faces.new((a[k], a[k2], b[k2], b[k]))
    o = from_bm(bm, 'lathe', mat)
    o.location = loc; o.rotation_euler = rot
    if subsurf: add_mod(o, 'SUBSURF', levels=subsurf, render_levels=subsurf)
    return o


def sweep(path, radius, mat, steps=24, seg=10, squash=1.0):
    """Tube along path(t) (points in the XZ plane), radius(t); the cross-section's Y extent is multiplied by squash."""
    bm = bmesh.new()
    rings = []
    for i in range(steps + 1):
        t = i / steps
        c = Vector(path(t)); d = (Vector(path(min(1.0, t + 0.01))) - Vector(path(max(0.0, t - 0.01)))).normalized()
        nrm = Vector((-d.z, 0, d.x)); r = radius(t)
        if r <= 1e-6: rings.append([bm.verts.new(c)]); continue
        rings.append([bm.verts.new(c + nrm * (r * math.cos(2 * math.pi * k / seg)) + Vector((0, r * squash * math.sin(2 * math.pi * k / seg), 0))) for k in range(seg)])
    for a, b in zip(rings, rings[1:]):
        for k in range(seg):
            k2 = (k + 1) % seg
            if len(a) == 1 and len(b) == 1: continue
            if len(a) == 1: bm.faces.new((a[0], b[k], b[k2]))
            elif len(b) == 1: bm.faces.new((a[k2], a[k], b[0]))
            else: bm.faces.new((a[k2], a[k], b[k], b[k2]))
    for ring in (rings[0], rings[-1]):
        if len(ring) > 1: bm.faces.new(ring)
    return from_bm(bm, 'sweep', mat)


def slab(outline, thick, mat, bevel=0.03):
    """A flat plate standing in the XZ plane: outline points (x, z), thickness along Y."""
    bm = bmesh.new()
    f = bm.faces.new([bm.verts.new((x, -thick / 2, z)) for x, z in outline])
    r = bmesh.ops.extrude_face_region(bm, geom=[f])
    bmesh.ops.translate(bm, verts=[v for v in r['geom'] if isinstance(v, bmesh.types.BMVert)], vec=(0, thick, 0))
    o = from_bm(bm, 'slab', mat)
    if bevel: add_mod(o, 'BEVEL', width=bevel, segments=3, limit_method='ANGLE')
    return o


def blob(n, rx, rz, wob=()):
    """Closed outline: ellipse with harmonics wob = ((k, amplitude, phase), ...)."""
    pts = []
    for i in range(n):
        a = 2 * math.pi * i / n
        s = 1.0 + sum(amp * math.cos(k * a + ph) for k, amp, ph in wob)
        pts.append((rx * s * math.cos(a), rz * s * math.sin(a)))
    return pts


def finish(parts, name, tilt=0.0, smooth=45):
    o = join(parts, name)
    assert len(bpy.context.view_layer.objects) == 1, [x.name for x in bpy.context.view_layer.objects]
    if tilt:
        o.rotation_euler = (0, math.radians(tilt), 0)
        bpy.ops.object.transform_apply(rotation=True)
    shade_smooth(o, smooth)
    return o


# ------------------------------------------------------------------ models (about 2 units tall; the silhouette is in the XZ plane)

def key_parts(gold, s=1.0, at=(0, 0, 0), gem=None):
    """Skeleton key hanging bow up: big open ring bow, collar, long shaft, two-tooth bit to +X."""
    def L(x, y, z): return (at[0] + x * s, at[1] + y * s, at[2] + z * s)
    p = [torus(0.34 * s, 0.115 * s, L(0, 0, 0.62), gold, seg=40, mseg=14)]
    p.append(cyl(0.15 * s, 0.10 * s, L(0, 0, 0.20), gold, bevel=0.02 * s))            # collar under the bow
    p.append(cyl(0.125 * s, 0.07 * s, L(0, 0, 0.06), gold, bevel=0.015 * s))
    p.append(cyl(0.085 * s, 1.20 * s, L(0, 0, -0.40), gold, verts=20))                # shaft
    p.append(sph(0.105 * s, L(0, 0, -1.00), gold, seg=16))                            # tip
    p.append(cyl(0.12 * s, 0.06 * s, L(0, 0, -0.50), gold, bevel=0.012 * s))
    # bit: a plate with a notch = two square teeth
    for z, w in ((-0.64, 0.40), (-0.90, 0.40)):
        p.append(box((w * s, 0.15 * s, 0.17 * s), L(w / 2 + 0.04, 0, z), gold, bevel=0.02 * s))
    p.append(box((0.20 * s, 0.15 * s, 0.43 * s), L(0.16, 0, -0.77), gold, bevel=0.02 * s))
    if gem:
        p.append(sph(0.085 * s, L(0, 0, 0.20), gem, scale=(1, 2.1, 1), seg=10))     # a stone through the collar, seen on both faces
    return p


def build_key():
    return finish(key_parts(m_gold(), gem=m_gem('ruby', (0.9, 0.06, 0.12), 1.2)), 'key', tilt=-14)


def build_keyring():
    iron, gold = m_iron(), m_gold()
    parts = [torus(0.62, 0.065, (0, 0, 0.55), iron, seg=48, mseg=10)]
    for x, rot, sc in ((-0.42, 16, 0.62), (0.0, 0, 0.72), (0.42, -16, 0.62)):
        kp = key_parts(gold, s=sc, at=(0, 0, 0))
        k = join(kp, 'k')
        k.rotation_euler = (0, math.radians(rot), 0); k.location = (x * 0.75, 0.0, -0.25 + abs(x) * 0.25)
        parts.append(k)
    return finish(parts, 'keyring')


def apple_parts(apple_m):
    a = sph(0.5, (0, 0, 0), apple_m, seg=48)
    for v in a.data.vertices:
        x, y, z = v.co
        r = math.hypot(x, y); t = z / 0.5; ang = math.atan2(y, x)
        lobe = 1.0 + 0.045 * math.cos(5 * ang) * (0.6 - 0.4 * t)
        shoulder = 1.0 + 0.16 * max(0.0, t) - 0.26 * max(0.0, -t) ** 1.4       # broad shoulders, narrow base
        v.co.x *= shoulder * lobe * 1.06; v.co.y *= shoulder * lobe * 1.06
        pole = math.exp(-(r / 0.17) ** 2)
        v.co.z = z * 0.98 - (0.24 * pole if t > 0 else -0.08 * pole)
    add_mod(a, 'SUBSURF', levels=1, render_levels=1)
    stem = sweep(lambda t: (0.10 * t * t, 0, 0.24 + 0.42 * t), lambda t: 0.035 + 0.012 * t,
                 m_simple('stem', (0.26, 0.15, 0.06), (0.50, 0.34, 0.16), (0.6, 0.8)), steps=8, seg=8)
    # leaf: a thick pointed blade
    lf = slab([(0.0, 0.0), (0.12, 0.10), (0.30, 0.13), (0.50, 0.04), (0.30, -0.07), (0.12, -0.06)], 0.035, m_leaf(), bevel=0.012)
    lf.rotation_euler = (math.radians(70), math.radians(-28), 0); lf.location = (0.03, 0, 0.42)
    return [a, stem, lf]


def build_apple():
    return finish(apple_parts(m_apple()), 'apple', smooth=60)


def skull_parts(bone, dark, s=1.0, at=(0, 0, 0)):
    def L(x, y, z): return (at[0] + x * s, at[1] + y * s, at[2] + z * s)
    p = [sph(0.30 * s, L(0, 0, 0.08), bone, scale=(1, 0.9, 0.95), seg=20),
         box((0.30 * s, 0.26 * s, 0.20 * s), L(0, 0, -0.20), bone, bevel=0.05 * s)]
    for sy in (-1, 1):
        for sx in (-1, 1):
            p.append(sph(0.085 * s, L(sx * 0.12, sy * 0.23, 0.05), dark, scale=(1, 0.6, 1.1), seg=10))
        p.append(sph(0.04 * s, L(0, sy * 0.25, -0.08), dark, scale=(1, 0.6, 1.3), seg=8))
    return p


def build_gapple():
    """Poisoned fruit: sickly green apple with a skull and crossed bones."""
    parts = apple_parts(m_apple(green=True))
    bone = m_simple('bone', (0.70, 0.66, 0.52), (0.95, 0.93, 0.82), (0.5, 0.7), scale=14.0)
    dark = m_simple('socket', (0.02, 0.02, 0.02), (0.06, 0.05, 0.05), (0.8, 0.9))
    sk = join(skull_parts(bone, dark, s=1.0), 'sk')
    sk.scale = (1.0, 2.6, 1.0); sk.location = (0, 0, -0.02)          # the skull pokes out of both faces of the apple
    parts.append(sk)
    for sy in (-1, 1):
        for rot in (-38, 38):
            parts.append(cyl(0.06, 0.92, (0, sy * 0.50, -0.05), bone, rot=(0, math.radians(90 + rot), 0), verts=10))
            for e in (-1, 1):
                a = math.radians(rot)
                parts.append(sph(0.09, (e * 0.46 * math.cos(a), sy * 0.50, -0.05 - e * 0.46 * math.sin(a)), bone, seg=10))
    return finish(parts, 'gapple', smooth=60)


# ---- banana bunch (a hand of four fingers on a crown with a cut stalk). Each finger is swept along a planar arc with a
# rounded-pentagon cross-section (five flat faces joined by soft ridges); per-loop parameters go into extra UV layers so
# the skin can follow the finger: 'bparam' = (t along the finger 0 crown .. 1 flower tip, angle round it 0..1),
# 'bseed' = (per-finger random, ridge weight 0 face .. 1 ridge). The bake UV map is a separate, active layer.

def _pent_section(npe=3, npa=4, apo=0.70, rho=0.30):
    """Rounded pentagon (pentagon of apothem apo offset by rho; outer apothem = apo + rho = 1): [(x, y, ridge)]."""
    pts = []
    half = apo * math.tan(math.pi / 5)
    for k in range(5):
        a = 2 * math.pi * k / 5                               # face normal of edge k
        nx, ny = math.cos(a), math.sin(a); tx, ty = -ny, nx
        for i in range(npe):                                  # flat face from -half to +half
            s = -half + 2 * half * i / npe
            pts.append((nx * (apo + rho) + tx * s, ny * (apo + rho) + ty * s, 0.0))
        vx, vy = (apo * nx + half * tx), (apo * ny + half * ty)   # pentagon corner, arc from face k to face k+1
        for i in range(npa):
            b = a + (2 * math.pi / 5) * i / npa
            pts.append((vx + rho * math.cos(b), vy + rho * math.sin(b), math.sin(math.pi * i / npa) ** 0.7 if i else 0.15))
    return pts


def _finger(bm, L, R, th0, th1, side, yaw, base, roll, rnd, uv_p, uv_s, seed, rings=26):
    """One banana finger into bmesh bm. Planar arc from the crown: direction angle (from horizontal outward, down
    positive) goes th0 -> th1 over the length L; side +-1 mirrors; yaw turns the finger's plane about Z (depth)."""
    sec = _pent_section()
    n = len(sec)
    h = Vector((side * math.cos(yaw), math.sin(yaw), 0.0)); up = Vector((0, 0, 1)); pn = h.cross(up).normalized()
    # integrate the arc finely, then sample rings by arc length
    steps = 400; pts = [Vector((0, 0))]; dirs = []
    wob = rnd.uniform(0, 6.28)
    for i in range(steps):
        s = (i + 0.5) / steps
        th = math.radians(th0 + (th1 - th0) * (s ** 1.15) + 2.5 * math.sin(6.0 * s + wob))
        d = Vector((math.cos(th), -math.sin(th))); dirs.append(d)
        pts.append(pts[-1] + d * (L / steps))

    def radius(t):
        if t < 0.10: return R * (0.36 + 0.10 * t / 0.10)                       # pedicel (neck)
        if t < 0.36: u = (t - 0.10) / 0.26; return R * (0.46 + 0.54 * (3 * u * u - 2 * u ** 3))
        if t < 0.72: return R * (1.0 - 0.03 * math.sin(math.pi * (t - 0.36) / 0.36))
        u = (t - 0.72) / 0.24; return R * (1.0 - 0.66 * min(1.0, u) ** 1.35)

    def ridge(t):   # faces flatten into a round neck and a round tip
        return max(0.0, min(1.0, (t - 0.08) / 0.18)) * max(0.0, min(1.0, (0.985 - t) / 0.12))

    ts = [0.0] + [0.015 + 0.955 * (i / (rings - 1)) ** 0.97 for i in range(rings)] + [0.985]
    rings_v, params = [], []
    for t in ts:
        k = min(steps - 1, int(t * steps)); c2 = pts[k]; d2 = dirs[k]
        c = base + h * c2.x + up * c2.y
        T = (h * d2.x + up * d2.y).normalized(); N = pn.cross(T).normalized()
        r = radius(t) if t < 0.97 else R * 0.30
        if t == ts[-1]: r = R * 0.27
        rg = ridge(t)
        ring = []
        for j, (x, y, rw) in enumerate(sec):
            ang = math.atan2(y, x) + roll
            rr = math.hypot(x, y) * rg + 0.94 * (1 - rg)                       # blend with a circle of equal area
            ring.append(bm.verts.new(c + (N * math.cos(ang) + pn * math.sin(ang)) * (r * rr)))
        rings_v.append(ring); params.append((t, rg))
    # flower-end nub: a small domed cap
    tipc = sum((v.co for v in rings_v[-1]), Vector()) / n
    k = steps - 1; d2 = dirs[k]; T = (h * d2.x + up * d2.y).normalized()
    cap = bm.verts.new(tipc + T * R * 0.16)
    faces = []
    for a_i in range(len(rings_v) - 1):
        a, b = rings_v[a_i], rings_v[a_i + 1]
        for j in range(n):
            j2 = (j + 1) % n
            faces.append((bm.faces.new((a[j], a[j2], b[j2], b[j])), a_i, j))
    for j in range(n):
        j2 = (j + 1) % n
        faces.append((bm.faces.new((rings_v[-1][j], rings_v[-1][j2], cap)), len(rings_v) - 1, j))
    for f, a_i, j in faces:
        for loop in f.loops:
            v = loop.vert
            if v is cap:
                loop[uv_p].uv = (1.0, (j + 0.5) / n); loop[uv_s].uv = (seed, 0.0); continue
            ri = a_i if v in rings_v[a_i] else a_i + 1
            col = rings_v[ri].index(v)
            u = col if not (j == n - 1 and col == 0) else n          # the face across the seam runs to phi = 1
            loop[uv_p].uv = (params[ri][0], u / n)
            loop[uv_s].uv = (seed, sec[col][2] * params[ri][1])
    # crown end: close the pedicel
    bm.faces.new(list(reversed(rings_v[0])))


def m_banana():
    mat = bpy.data.materials.new('banana'); nt, b, _ = nodes_of(mat)
    uvp = nt.nodes.new('ShaderNodeUVMap'); uvp.uv_map = 'bparam'
    uvs = nt.nodes.new('ShaderNodeUVMap'); uvs.uv_map = 'bseed'
    sp = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(uvp.outputs['UV'], sp.inputs['Vector'])
    ss = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(uvs.outputs['UV'], ss.inputs['Vector'])
    t, phi, seed, rid = sp.outputs['X'], sp.outputs['Y'], ss.outputs['X'], ss.outputs['Y']
    co = tex_coord(nt)
    # seamless coordinates on the finger: along the length, round it (cos, sin), offset per finger
    a2 = math_node(nt, 'MULTIPLY', phi, 2 * math.pi)
    cx = math_node(nt, 'COSINE', a2); sx = math_node(nt, 'SINE', a2)
    def fc(along, around):
        v = nt.nodes.new('ShaderNodeCombineXYZ')
        nt.links.new(math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', t, along), math_node(nt, 'MULTIPLY', seed, 17.0)), v.inputs['X'])
        nt.links.new(math_node(nt, 'MULTIPLY', cx, around), v.inputs['Y'])
        nt.links.new(math_node(nt, 'MULTIPLY', sx, around), v.inputs['Z'])
        return v.outputs['Vector']
    streak = noise(nt, 1.0, 5, 0.55, fc(3.0, 9.0)).outputs['Fac']             # long faint lengthwise streaks
    fibre = noise(nt, 1.0, 3, 0.5, fc(6.0, 60.0)).outputs['Fac']             # fine fibres for the bump
    blot = noise(nt, 2.2, 4, 0.55, co).outputs['Fac']                         # broad ripeness variation
    # sugar spots: sparse voronoi cells, small round brown freckles, a few bigger ones
    def spots(scale, size, keep):
        v = nt.nodes.new('ShaderNodeTexVoronoi'); v.inputs['Scale'].default_value = scale; nt.links.new(co, v.inputs['Vector'])
        v.inputs['Randomness'].default_value = 1.0
        dot = ramp(nt, v.outputs['Distance'], [(size * 0.55, G(1)), (size, G(0))])
        sel = nt.nodes.new('ShaderNodeSeparateColor'); nt.links.new(v.outputs['Color'], sel.inputs['Color'])
        pick = ramp(nt, sel.outputs['Red'], [(keep, G(0)), (keep + 0.02, G(1))])
        return math_node(nt, 'MULTIPLY', dot, pick)
    sp1 = spots(26.0, 0.16, 0.80); sp2 = spots(60.0, 0.20, 0.72)
    spot = math_node(nt, 'MAXIMUM', math_node(nt, 'MULTIPLY', sp1, 0.85), math_node(nt, 'MULTIPLY', sp2, 0.7))
    body_mask = ramp(nt, t, [(0.20, G(0)), (0.30, G(1)), (0.86, G(1)), (0.90, G(0))])
    spot = math_node(nt, 'MULTIPLY', spot, body_mask)
    # colour along the finger (display values): green-brown neck, green shoulder, ripe yellow, amber then black flower tip
    col = ramp(nt, t, [(0.00, C(0.42, 0.42, 0.14)), (0.05, C(0.54, 0.62, 0.17)), (0.11, C(0.76, 0.84, 0.22)),
                       (0.19, C(0.96, 0.90, 0.22)), (0.30, C(1.00, 0.86, 0.15)), (0.84, C(0.99, 0.82, 0.12)),
                       (0.915, C(0.80, 0.62, 0.14)), (0.945, C(0.34, 0.22, 0.08)), (0.965, C(0.13, 0.09, 0.05))])
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', math_node(nt, 'SUBTRACT', blot, 0.5), 0.7, clamp=True), col, C(0.93, 0.70, 0.10))   # warm patches
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', math_node(nt, 'SUBTRACT', streak, 0.45), 0.35, clamp=True), col, C(0.86, 0.80, 0.16))  # faint streaks
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', rid, 0.42), col, C(0.70, 0.62, 0.12))    # ridges: faint olive line
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', spot, 0.92), col, C(0.42, 0.25, 0.07))   # sugar spots
    rough = ramp(nt, t, [(0.0, G(0.62)), (0.14, G(0.50)), (0.30, G(0.42)), (0.86, G(0.44)), (0.95, G(0.72))])
    rough = math_node(nt, 'ADD', rough, math_node(nt, 'MULTIPLY', math_node(nt, 'SUBTRACT', fibre, 0.5), 0.10))
    rough = math_node(nt, 'ADD', rough, math_node(nt, 'MULTIPLY', spot, 0.14), clamp=True)
    h = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', fibre, 0.6), math_node(nt, 'MULTIPLY', spot, -0.5))
    h = math_node(nt, 'ADD', h, math_node(nt, 'MULTIPLY', rid, 0.25))
    setp(b, nt, base=col, metal=0.0, rough=rough, normal=bump(nt, h, 0.22, 0.008))
    return mat


def m_stalk():
    """Crown and stalk: fibrous green-brown, darker in the grooves."""
    mat = bpy.data.materials.new('stalk'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    mp = nt.nodes.new('ShaderNodeMapping'); nt.links.new(co, mp.inputs['Vector']); mp.inputs['Scale'].default_value = (40.0, 40.0, 4.0)
    fib = noise(nt, 1.0, 5, 0.6); nt.links.new(mp.outputs['Vector'], fib.inputs['Vector'])
    blot = noise(nt, 6.0, 4, 0.6, co).outputs['Fac']
    c = ramp(nt, fib.outputs['Fac'], [(0.30, C(0.24, 0.22, 0.08)), (0.55, C(0.44, 0.44, 0.14)), (0.80, C(0.56, 0.58, 0.20))])
    c = mix_rgb(nt, ramp(nt, blot, [(0.55, G(0)), (0.75, G(0.6))]), c, C(0.36, 0.24, 0.10))
    setp(b, nt, base=c, metal=0, rough=ramp(nt, fib.outputs['Fac'], [(0.3, G(0.75)), (0.8, G(0.58))]),
         normal=bump(nt, fib.outputs['Fac'], 0.45, 0.01))
    return mat


def m_stalkcut():
    mat = bpy.data.materials.new('stalkcut'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    n = noise(nt, 60.0, 4, 0.6, co).outputs['Fac']
    c = ramp(nt, n, [(0.3, C(0.62, 0.54, 0.32)), (0.7, C(0.80, 0.72, 0.48))])
    setp(b, nt, base=c, metal=0, rough=0.8, normal=bump(nt, n, 0.4, 0.01))
    return mat


def build_banana():
    """A hand of four bananas: fingers fan out from a crown in the view (XZ) plane, two rows deep, each a curved,
    tapered rounded-pentagon solid with a green neck and a dark flower tip; a short cut stalk on top of the crown."""
    import random
    rnd = random.Random(11)
    skin, stalk, cut = m_banana(), m_stalk(), m_stalkcut()
    bm = bmesh.new()
    uv_p = bm.loops.layers.uv.new('bparam'); uv_s = bm.loops.layers.uv.new('bseed')
    crown = Vector((0, 0, 0.60))
    # five fingers on an elongated crown, front row of three and back row of two, packed so neighbours touch
    #        side  th0  th1   L     R      yaw    base offset (x, y, z)        roll  seed
    fingers = ((-1, 26, 86, 1.36, 0.165, 0.18, (-0.20, 0.07, 0.00), 0.30, 0.13),
               (-1, 52, 102, 1.46, 0.170, -0.20, (-0.10, -0.08, -0.02), 0.95, 0.41),
               (1, 74, 110, 1.50, 0.172, -0.34, (0.00, -0.12, -0.04), 0.55, 0.27),
               (1, 50, 100, 1.44, 0.168, 0.22, (0.10, 0.08, -0.02), 0.10, 0.67),
               (1, 24, 84, 1.34, 0.162, -0.16, (0.21, -0.06, 0.00), 0.60, 0.89))
    for side, a0, a1, L, R, yaw, off, roll, seed in fingers:
        _finger(bm, L, R, a0, a1, side, yaw, crown + Vector(off), roll, rnd, uv_p, uv_s, seed)
    o = from_bm(bm, 'fingers', skin)
    parts = [o]
    # crown: a knobbly cushion where the necks meet
    cr = sph(0.15, (0, 0, 0.64), stalk, scale=(2.0, 1.25, 0.85), seg=24)
    for v in cr.data.vertices:
        p = v.co; v.co = p * (1.0 + 0.06 * math.sin(7 * p.x + 3 * p.y) * math.cos(5 * p.z + 2 * p.x))
    parts.append(cr)
    # stalk: short, slightly bent, cut flat at the top
    st = sweep(lambda t: (0.05 * t * t, 0, 0.66 + 0.34 * t), lambda t: 0.085 - 0.012 * t, stalk, steps=10, seg=12)
    parts.append(st)
    parts.append(cyl(0.074, 0.012, (0.05, 0, 1.0 + 0.004), cut, verts=12))
    ob = finish(parts, 'banana', smooth=80)
    # keep the parameter layers; make a fresh active UV layer for the bake
    me = ob.data
    lay = me.uv_layers.new(name='uv'); me.uv_layers.active = lay; lay.active_render = True
    return ob


def m_roast_skin():
    """Crisp roast-chicken skin: amber to deep brown, crackled blistered skin, charred creases, pepper flecks, a satin
    fat glaze (no clear coat: a smooth glossy bulb read as a glass bottle in the game's reflections)."""
    mat = bpy.data.materials.new('roast_skin'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    big = noise(nt, 3.2, 5, 0.55, co).outputs['Fac']
    wrk = noise(nt, 7.0, 8, 0.65, co, dist=2.5).outputs['Fac']                      # wrinkled, puckered skin
    crack = ramp(nt, wrk, [(0.46, G(0)), (0.50, G(1)), (0.54, G(0))])                # 1 in the skin creases
    blis = noise(nt, 26.0, 4, 0.6, co).outputs['Fac']
    fleck = ramp(nt, noise(nt, 90.0, 2, 0.5, co).outputs['Fac'], [(0.70, G(0)), (0.74, G(1))])
    pt = nt.nodes.new('ShaderNodeNewGeometry').outputs['Pointiness']
    cav = ramp(nt, pt, [(0.44, G(1)), (0.51, G(0))])
    col = ramp(nt, big, [(0.25, C(0.36, 0.13, 0.03)), (0.50, C(0.62, 0.29, 0.06)), (0.75, C(0.82, 0.46, 0.12)), (0.92, C(0.93, 0.62, 0.24))])
    col = mix_rgb(nt, ramp(nt, blis, [(0.55, G(0)), (0.80, G(0.55))]), col, C(0.97, 0.74, 0.34))   # golden blisters
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', crack, 0.55), col, C(0.30, 0.11, 0.03))           # dark creases
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', cav, 0.8), col, C(0.20, 0.07, 0.02))              # charred hollows
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', fleck, 0.85), col, C(0.12, 0.06, 0.03))           # pepper / herbs
    rough = ramp(nt, blis, [(0.3, G(0.62)), (0.8, G(0.38))])
    rough = math_node(nt, 'ADD', rough, math_node(nt, 'MULTIPLY', crack, 0.25), clamp=True)
    h = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', blis, 0.6), math_node(nt, 'MULTIPLY', crack, -0.5))
    setp(b, nt, base=col, metal=0, rough=rough, normal=bump(nt, h, 0.55, 0.015))
    return mat


def m_torn_meat():
    """Pulled-back meat at the top of the leg: pale cooked flesh with brown fibres."""
    mat = bpy.data.materials.new('torn_meat'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    sc = nt.nodes.new('ShaderNodeMapping'); sc.inputs['Scale'].default_value = (14.0, 14.0, 2.5)
    nt.links.new(co, sc.inputs['Vector'])
    fib = noise(nt, 4.0, 6, 0.7, sc.outputs['Vector']).outputs['Fac']
    col = ramp(nt, fib, [(0.30, C(0.66, 0.40, 0.22)), (0.55, C(0.90, 0.72, 0.52)), (0.80, C(0.97, 0.86, 0.70))])
    setp(b, nt, base=col, metal=0, rough=0.7, normal=bump(nt, fib, 0.6, 0.01))
    return mat


def build_drumstick():
    """Roast chicken leg, the cartoon-feast silhouette: a fat lumpy teardrop of crisp brown meat, a ragged collar of
    pulled-back flesh round the bone, and a long ivory bone ending in a two-lobed knuckle."""
    from mathutils import noise as mn
    skin, torn = m_roast_skin(), m_torn_meat()
    bone = m_simple('bone', (0.80, 0.74, 0.60), (0.97, 0.94, 0.84), (0.45, 0.65), scale=14.0, bump_s=0.15)
    # meat: teardrop lathe (fat bottom, tapering to the bone), then lumped by noise and pushed off-axis so it is not a
    # turned (bottle-like) solid
    prof = [(0, -0.74), (0.16, -0.72), (0.32, -0.64), (0.44, -0.48), (0.50, -0.28), (0.50, -0.06), (0.45, 0.14),
            (0.36, 0.32), (0.26, 0.46), (0.18, 0.56), (0.14, 0.62)]
    meat = lathe(prof, skin, seg=40)
    for v in meat.data.vertices:
        p = v.co.copy()
        lump = mn.noise(p * 2.2 + Vector((3.1, 1.7, 0.4))) * 0.16 + mn.noise(p * 6.0 + Vector((0.3, 5.2, 2.2))) * 0.03
        r = math.hypot(p.x, p.y)
        if r > 1e-4:
            k = 1.0 + lump / max(0.25, r)
            v.co.x, v.co.y = p.x * k, p.y * k
        bulge = max(0.0, 1.0 - abs(p.z + 0.12) / 0.6)            # meat sags to +x (the thigh side), flatter at -y
        v.co.x += 0.07 * bulge
        v.co.y *= 0.90
    add_mod(meat, 'SUBSURF', levels=1, render_levels=1)
    parts = [meat]
    # ragged collar: a flared ring of torn flesh where the meat stops on the bone
    bm = bmesh.new()
    n, z0 = 36, 0.60
    inner, outer, top = [], [], []
    for k in range(n):
        a = 2 * math.pi * k / n
        jag = 0.05 * math.sin(5 * a + 0.7) + 0.035 * math.sin(11 * a + 2.0) + (0.04 if k % 3 == 0 else 0.0)
        inner.append(bm.verts.new((0.115 * math.cos(a), 0.115 * math.sin(a), z0 + 0.20 + jag)))
        top.append(bm.verts.new((0.18 * math.cos(a), 0.18 * math.sin(a), z0 + 0.12 + jag * 0.7)))
        outer.append(bm.verts.new((0.22 * math.cos(a), 0.21 * math.sin(a), z0 - 0.02)))
    for k in range(n):
        k2 = (k + 1) % n
        bm.faces.new((outer[k], outer[k2], top[k2], top[k]))
        bm.faces.new((top[k], top[k2], inner[k2], inner[k]))
    parts.append(from_bm(bm, 'collar', torn))
    # bone: slightly flared shaft and a two-lobed knuckle with a small cap between the lobes
    parts.append(cyl(0.11, 0.62, (0, 0, 1.02), bone, verts=18, r2=0.095))
    parts.append(cyl(0.12, 0.10, (0, 0, 1.33), bone, verts=18, r2=0.15))
    parts.append(sph(0.175, (-0.13, 0, 1.46), bone, seg=20, scale=(1.0, 0.95, 0.9)))
    parts.append(sph(0.175, (0.13, 0, 1.46), bone, seg=20, scale=(1.0, 0.95, 0.9)))
    parts.append(sph(0.12, (0, 0, 1.50), bone, seg=16))
    return finish(parts, 'drumstick', tilt=-38, smooth=70)


def build_ham():
    """Ham on the bone: glazed brown joint, pink cut face with the bone ring, bone knuckle at the narrow end."""
    skin = m_simple('ham', (0.50, 0.17, 0.05), (0.80, 0.36, 0.12), (0.3, 0.5), scale=7.0, bump_s=0.4, coat=0.5, hi=(0.93, 0.55, 0.22))
    cut = m_simple('hamcut', (0.90, 0.42, 0.46), (1.0, 0.64, 0.66), (0.35, 0.5), scale=6.0, bump_s=0.1)
    fat = m_simple('fat', (0.93, 0.84, 0.72), (1.0, 0.95, 0.88), (0.4, 0.6))
    bone = m_simple('bone', (0.74, 0.70, 0.58), (0.96, 0.94, 0.85), (0.5, 0.7), scale=14.0)
    # axis along Z: narrow knuckle at the top, cut face at the bottom; then laid on its side
    parts = [lathe([(0.50, -0.50), (0.60, -0.42), (0.66, -0.15), (0.60, 0.15), (0.42, 0.42), (0.24, 0.60), (0.15, 0.70), (0, 0.72)], skin, seg=28, subsurf=1),
             cyl(0.53, 0.05, (0, 0, -0.50), fat, verts=28), cyl(0.46, 0.05, (0, 0, -0.52), cut, verts=28),
             cyl(0.13, 0.06, (0, 0, -0.54), bone, verts=14), cyl(0.07, 0.06, (0, 0, -0.55), m_simple('marrow', (0.5, 0.2, 0.15), (0.7, 0.35, 0.3)), verts=12),
             cyl(0.08, 0.36, (0, 0, 0.86), bone, verts=12), sph(0.13, (-0.07, 0, 1.06), bone, seg=12), sph(0.13, (0.07, 0, 1.06), bone, seg=12)]
    o = join(parts, 'ham')
    o.rotation_euler = (math.radians(-24), math.radians(-62), 0)      # cut face turned towards the viewer and down-left
    bpy.ops.object.transform_apply(rotation=True)
    shade_smooth(o, 60)
    return o


def build_steak():
    """T-bone steak standing on edge: red meat, white fat rim, pale T-shaped bone."""
    meat, fat = m_meat_cut(), m_simple('fat', (0.93, 0.84, 0.72), (1.0, 0.95, 0.88), (0.4, 0.6))
    bone = m_simple('bone', (0.80, 0.74, 0.60), (0.97, 0.94, 0.84), (0.5, 0.7), scale=14.0)
    wob = ((2, 0.10, 0.6), (3, 0.07, 1.9))
    parts = [slab(blob(40, 0.72, 0.92, wob), 0.26, fat, bevel=0.06),
             slab(blob(40, 0.61, 0.80, wob), 0.32, meat, bevel=0.05),
             box((0.13, 0.36, 1.10), (0.04, 0, 0.0), bone, bevel=0.04),
             box((0.62, 0.36, 0.13), (0.04, 0, 0.50), bone, bevel=0.04)]
    return finish(parts, 'steak', tilt=-18, smooth=50)


def build_pineapple():
    body = lathe([(0, -0.78), (0.30, -0.72), (0.50, -0.45), (0.56, -0.05), (0.50, 0.32), (0.34, 0.56), (0.16, 0.66), (0, 0.68)], m_pineapple(), seg=28, subsurf=1)
    leaf = m_leaf()
    parts = [body]
    for ring, (n, ln, lean, z0) in enumerate(((7, 0.62, 58, 0.58), (6, 0.80, 36, 0.62), (4, 0.95, 14, 0.66))):
        for k in range(n):
            a = 2 * math.pi * (k + 0.5 * ring) / n
            l = lathe([(0.085, 0), (0.07, ln * 0.5), (0, ln)], leaf, seg=6)
            l.scale = (1, 0.45, 1); l.rotation_euler = (0, math.radians(lean), a); l.location = (0.05 * math.cos(a), 0.05 * math.sin(a), z0)
            parts.append(l)
    return finish(parts, 'pineapple', smooth=60)


def build_potion(colour, shape):
    """Magic potion: stoppered glass bottle of glowing liquid. shape: flask (cone), round, jewel (faceted), tall."""
    def make():
        liquid = m_liquid('liquid', colour)
        glass = m_simple('neck', (0.62, 0.72, 0.76), (0.86, 0.94, 0.96), (0.08, 0.15), scale=4.0, bump_s=0.03, coat=1.0)
        cork = m_simple('cork', (0.48, 0.30, 0.14), (0.74, 0.54, 0.30), (0.7, 0.9), scale=20.0, bump_s=0.6)
        gold = m_gold()
        seg = 28
        if shape == 'flask':
            prof = [(0, -0.70), (0.50, -0.68), (0.60, -0.56), (0.56, -0.36), (0.34, 0.08), (0.19, 0.34), (0.17, 0.42)]
        elif shape == 'round':
            prof = [(0, -0.72), (0.30, -0.68), (0.54, -0.48), (0.62, -0.18), (0.54, 0.12), (0.34, 0.32), (0.19, 0.40), (0.17, 0.44)]
        elif shape == 'jewel':
            prof = [(0, -0.72), (0.22, -0.66), (0.56, -0.10), (0.60, 0.06), (0.30, 0.34), (0.18, 0.42)]; seg = 8
        else:
            prof = [(0, -0.72), (0.34, -0.70), (0.40, -0.60), (0.40, 0.0), (0.30, 0.22), (0.18, 0.36), (0.17, 0.42)]
        parts = [lathe(prof, liquid, seg=seg, subsurf=0 if shape == 'jewel' else 1),
                 lathe([(0.17, 0.40), (0.16, 0.64), (0.23, 0.68), (0.23, 0.74), (0, 0.74)], glass, seg=20),
                 torus(0.185, 0.035, (0, 0, 0.47), gold, rot=(0, 0, 0), seg=24, mseg=8),
                 lathe([(0, 0.72), (0.15, 0.72), (0.19, 0.92), (0.17, 0.97), (0, 0.98)], cork, seg=16)]
        return finish(parts, 'potion', smooth=35 if shape == 'jewel' else 60)
    return make


def build_egg():
    shell = m_simple('egg', (0.80, 0.70, 0.50), (0.98, 0.93, 0.80), (0.35, 0.5), scale=5.0, bump_s=0.05, fine=70.0, hi=(1.0, 0.98, 0.9))
    e = lathe([(0, -0.80), (0.30, -0.74), (0.52, -0.50), (0.60, -0.15), (0.54, 0.25), (0.38, 0.58), (0.18, 0.76), (0, 0.80)], shell, seg=28, subsurf=1)
    return finish([e], 'egg', smooth=80)


def coin_obj(mat, r=0.2, h=0.045, loc=(0, 0, 0), rot=(0, 0, 0)):
    return cyl(r, h, loc, mat, rot=rot, verts=16, bevel=0.012)


def build_goldpile(gems):
    def make():
        gold = m_gold()
        parts = [lathe([(0.86, 0.0), (0.84, 0.06), (0.68, 0.26), (0.42, 0.48), (0.18, 0.60), (0, 0.63)], gold, seg=24, subsurf=1)]
        import random
        rnd = random.Random(7)
        for i in range(84):                                   # coins lying all over the heap
            a = i * 2.39996 + rnd.uniform(-0.2, 0.2); t = math.sqrt((i + 0.5) / 84.0) * 1.04
            r = 0.92 * t; z = 0.66 * max(0.0, 1 - t) ** 0.8 + 0.04
            parts.append(coin_obj(gold, 0.19, 0.05, (r * math.cos(a), r * math.sin(a), z),
                                  rot=(rnd.uniform(-0.6, 0.6) + 0.7 * t * math.sin(a), rnd.uniform(-0.6, 0.6) - 0.7 * t * math.cos(a), a)))
        if gems:
            cols = ((0.9, 0.06, 0.12), (0.10, 0.35, 0.95), (0.08, 0.80, 0.25), (0.70, 0.15, 0.90))
            for i, (a, t) in enumerate(((0.4, 0.35), (2.3, 0.5), (4.1, 0.42), (5.4, 0.7), (1.3, 0.75), (3.2, 0.8))):
                gm = m_gem(f'gem{i}', cols[i % 4], 1.3)
                bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=0.17, location=(0.9 * t * math.cos(a), 0.9 * t * math.sin(a), 0.72 * (1 - t) ** 0.8 + 0.12))
                g = bpy.context.active_object; g.scale = (1, 1, 0.8); parts.append(done(g, gm))
            # goblet on top
            parts.append(lathe([(0, 0.60), (0.20, 0.62), (0.07, 0.70), (0.06, 0.86), (0.22, 1.00), (0.26, 1.22), (0.22, 1.22), (0.18, 1.02), (0, 0.98)], gold, seg=18,
                               rot=(0.25, 0.2, 0)))
        return finish(parts, 'gold', smooth=40)
    return make


def build_coin(mid, name):
    def make():
        metal = m_gold(name, mid)
        parts = [cyl(0.80, 0.14, (0, 0, 0), metal, rot=(math.pi / 2, 0, 0), verts=40, bevel=0.02),
                 torus(0.76, 0.075, (0, 0, 0), metal, seg=48, mseg=10)]
        for sy in (-1, 1):                                     # raised cross-star on both faces
            for k in range(4):
                a = k * math.pi / 4
                parts.append(box((0.92, 0.06, 0.13), (0, sy * 0.075, 0), metal, rot=(0, a, 0), bevel=0.02))
            parts.append(sph(0.17, (0, sy * 0.08, 0), metal, scale=(1, 0.5, 1), seg=14))
        return finish(parts, 'coin', smooth=45)
    return make


def build_hammer():
    """War hammer: a heavy square-faced steel head with a back spike on a short stout banded handle."""
    steel, wood, leather, gold, rune = m_steel(), m_wood(), m_leather(), m_gold('trim', (0.95, 0.70, 0.22)), m_rune()
    hz = 0.52
    parts = [box((0.62, 0.50, 0.56), (0.0, 0, hz), rune, bevel=0.05),                       # head block
             box((0.20, 0.62, 0.68), (0.40, 0, hz), steel, bevel=0.045),                    # striking face (flared)
             box((0.08, 0.56, 0.62), (0.27, 0, hz), gold, bevel=0.02),
             box((0.08, 0.56, 0.62), (-0.30, 0, hz), gold, bevel=0.02),
             cyl(0.24, 0.50, (-0.60, 0, hz), steel, rot=(0, -math.pi / 2, 0), verts=4, r2=0.02),   # back spike (pyramid)
             cyl(0.11, 0.26, (0, 0, hz + 0.40), steel, verts=8, r2=0.0),                    # top spike
             cyl(0.085, 1.50, (0, 0, -0.42), wood, verts=16),                               # handle
             cyl(0.10, 0.60, (0, 0, -0.80), leather, verts=16)]
    for z in (0.16, -0.46, -1.12):
        parts.append(cyl(0.118, 0.06, (0, 0, z), gold, verts=16, bevel=0.015))
    parts.append(sph(0.13, (0, 0, -1.22), gold, seg=14))
    return finish(parts, 'hammer', tilt=16, smooth=35)


def build_amulet(colour):
    """Breath amulet: gold medallion with a big glowing stone, on a loop of chain."""
    def make():
        gold = m_gold(); gem = m_gem('stone', colour, 2.2)
        parts = [cyl(0.62, 0.16, (0, 0, 0), gold, rot=(math.pi / 2, 0, 0), verts=8, bevel=0.03),
                 torus(0.60, 0.07, (0, 0, 0), gold, seg=8, mseg=8),
                 torus(0.13, 0.04, (0, 0, 0.72), gold, rot=(0, math.pi / 2, 0), seg=16, mseg=8)]
        bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=2, radius=0.36, location=(0, 0, 0))
        g = bpy.context.active_object; g.scale = (1, 0.62, 1); parts.append(done(g, gem))
        for k in range(8):
            a = k * math.pi / 4 + math.pi / 8
            for sy in (-1, 1): parts.append(sph(0.06, (0.50 * math.cos(a), sy * 0.085, 0.50 * math.sin(a)), gold, seg=8))
        # chain: links rising in a V from the loop
        for sx in (-1, 1):
            for i in range(5):
                parts.append(torus(0.075, 0.025, (sx * (0.10 + 0.13 * i), 0, 0.84 + 0.12 * i), gold,
                                   rot=(math.pi / 2 if i % 2 else 0, 0.3 * sx, 0), seg=10, mseg=6))
        return finish(parts, 'amulet', smooth=40)
    return make


def build_hourglass():
    wood, gold = m_wood(), m_gold()
    glass = m_simple('glass', (0.60, 0.72, 0.80), (0.86, 0.94, 0.98), (0.06, 0.12), scale=4.0, bump_s=0.03, coat=1.0)
    sand = m_simple('sand', (0.80, 0.62, 0.25), (0.98, 0.84, 0.45), (0.6, 0.8), scale=30.0, bump_s=0.4, emis=(1.0, 0.8, 0.3), emis_strength=0.4)
    parts = [lathe([(0, -0.62), (0.40, -0.60), (0.44, -0.40), (0.30, -0.16), (0.06, 0.0), (0.30, 0.16), (0.44, 0.40), (0.40, 0.60), (0, 0.62)], glass, seg=24, subsurf=1),
             lathe([(0, -0.63), (0.42, -0.61), (0.46, -0.40), (0.36, -0.24), (0, -0.20)], sand, seg=24),
             lathe([(0, -0.02), (0.09, 0.0), (0.33, 0.18), (0.40, 0.30), (0, 0.32)], sand, seg=24)]
    for z in (-0.72, 0.72):
        parts.append(cyl(0.58, 0.14, (0, 0, z), wood, verts=8, bevel=0.03))
        parts.append(cyl(0.50, 0.05, (0, 0, z - 0.09 * (1 if z > 0 else -1)), gold, verts=24, bevel=0.01))
    for k in range(4):
        a = k * math.pi / 2 + math.pi / 4
        parts.append(cyl(0.045, 1.40, (0.50 * math.cos(a), 0.50 * math.sin(a), 0), gold, verts=10))
    return finish(parts, 'hourglass', smooth=45)


# ------------------------------------------------------------------ treasure heaps (TREAS_GOLD, TREAS_MISC1..4)
# Every heap is ONE bmesh of real pieces: stamped coins (rim, emblem and reeded edge come from the shader, driven by per-vertex
# local coordinates), faceted gems, a burlap sack or a barrel, a crown, a sceptre, a dagger. Vertex attributes feed the shaders:
#   cl = piece-local coordinates, ca = (random 0..1, face kind, third value), gc = linear colour (gems).
# Units are the game's (the arcade heaps are 1.3 - 2.8 high and 3.3 - 4.9 wide including the coins strewn on the floor).
# Blender (x, y, z up) maps to the game's (x, z, y up) on export, so y here is the game's z.

HEAP_BAKE = 1024


class Acc:
    def __init__(self, mats):
        self.bm = bmesh.new(); self.mats = mats
        self.cl = self.bm.verts.layers.float_vector.new('cl')
        self.ca = self.bm.verts.layers.float_vector.new('ca')
        self.gc = self.bm.verts.layers.float_vector.new('gc')
        self.index = {m.name: i for i, m in enumerate(mats)}

    def v(self, p, cl=(0, 0, 0), ca=(0, 0, 0), gc=(0, 0, 0)):
        x = self.bm.verts.new(tuple(p)); x[self.cl] = cl; x[self.ca] = ca; x[self.gc] = gc
        return x

    def f(self, vs, mat):
        try: fc = self.bm.faces.new(vs)
        except ValueError: return None
        fc.material_index = self.index[mat]
        return fc

    def tri_count(self):
        return sum(len(f.verts) - 2 for f in self.bm.faces)

    def build(self, name, smooth=34):
        me = bpy.data.meshes.new(name); self.bm.to_mesh(me); self.bm.free()
        for m in self.mats: me.materials.append(m)
        o = bpy.data.objects.new(name, me); bpy.context.collection.objects.link(o)
        bpy.context.view_layer.objects.active = o
        shade_smooth(o, smooth)
        return o


def _frame(n):
    n = Vector(n).normalized()
    w = Vector((0, 0, 1)) if abs(n.z) < 0.9 else Vector((1, 0, 0))
    t1 = n.cross(w).normalized(); t2 = n.cross(t1)
    return t1, t2, n


def add_coin(a, c, n, r, th, sides, spin, rnd, bottom=False):
    """A coin of radius r, thickness th, centred on c, its face turned to n. Top cap fan + reeded side (+ bottom cap)."""
    t1, t2, n = _frame(n); c = Vector(c)
    cs = [(math.cos(spin + 2 * math.pi * k / sides), math.sin(spin + 2 * math.pi * k / sides)) for k in range(sides)]
    ring = [a.v(c + (t1 * x + t2 * y) * r + n * th / 2, cl=(x, y, 0), ca=(rnd, 1, 1)) for x, y in cs]
    ctr = a.v(c + n * th / 2, cl=(0, 0, 0), ca=(rnd, 1, 1))
    for k in range(sides): a.f((ctr, ring[k], ring[(k + 1) % sides]), 'coin')
    st = [a.v(c + (t1 * x + t2 * y) * r + n * th / 2, cl=(x, y, 0), ca=(rnd, 0, 1)) for x, y in cs]
    sb = [a.v(c + (t1 * x + t2 * y) * r - n * th / 2, cl=(x, y, 0), ca=(rnd, 0, -1)) for x, y in cs]
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((sb[k], sb[k2], st[k2], st[k]), 'coin')
    if bottom:
        rb = [a.v(c + (t1 * x + t2 * y) * r - n * th / 2, cl=(x, y, 0), ca=(rnd, 1, -1)) for x, y in cs]
        cb = a.v(c - n * th / 2, cl=(0, 0, 0), ca=(rnd, 1, -1))
        for k in range(sides): a.f((cb, rb[(k + 1) % sides], rb[k]), 'coin')


def add_gem(a, c, n, r, sides, col, spin, rnd=0.0, mat='gem', flat=0.55):
    """Faceted stone: table, crown ring, girdle, pavilion to a culet. col = linear RGB."""
    t1, t2, n = _frame(n); c = Vector(c)
    def P(x, y, z): return c + (t1 * x + t2 * y) * r + n * z * r
    cs = [(math.cos(spin + 2 * math.pi * k / sides), math.sin(spin + 2 * math.pi * k / sides)) for k in range(sides)]
    g = [a.v(P(x, y, 0), cl=(x, y, 0.0), gc=col, ca=(rnd, 0, 0)) for x, y in cs]
    cr = [a.v(P(x * 0.60, y * 0.60, 0.42), cl=(x * 0.6, y * 0.6, 0.42), gc=col, ca=(rnd, 0, 0)) for x, y in cs]
    cu = a.v(P(0, 0, -0.78), cl=(0, 0, -0.78), gc=col, ca=(rnd, 0, 0))
    tb = [a.v(cr[k].co, cl=(cs[k][0] * 0.6, cs[k][1] * 0.6, 0.62), gc=col, ca=(rnd, 0, 0)) for k in range(sides)]
    a.f(tb, mat)
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((g[k], g[k2], cr[k2], cr[k]), mat)
        a.f((g[k2], g[k], cu), mat)


def add_ring_band(a, c, rin, rout, z0, z1, sides, mat, kind=0, rnd=0.0, closed_top=True, closed_bot=True):
    """Short upright tube / hoop about Z at c: outer wall, optional top and bottom faces (hoops, rims)."""
    c = Vector(c)
    def ring(r, z, k_, cz): return [a.v((c.x + r * math.cos(2 * math.pi * k / sides), c.y + r * math.sin(2 * math.pi * k / sides), c.z + z),
                                           cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), cz), ca=(rnd, kind, cz)) for k in range(sides)]
    ot, ob = ring(rout, z1, 0, 1), ring(rout, z0, 0, 0)
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((ob[k], ob[k2], ot[k2], ot[k]), mat)
    if closed_top:
        it = ring(rin, z1, 0, 1)
        for k in range(sides):
            k2 = (k + 1) % sides
            a.f((ot[k], ot[k2], it[k2], it[k]), mat)
    if closed_bot:
        ib = ring(rin, z0, 0, 0)
        for k in range(sides):
            k2 = (k + 1) % sides
            a.f((ob[k], ob[k2], ib[k2], ib[k]), mat)


def add_tube(a, p0, p1, r0, r1, sides, mat, kind=0, rnd=0.0, cap=True, bulge=None):
    """Straight tube from p0 to p1 (radius r0 -> r1), optional end caps; bulge(t) multiplies the radius."""
    p0, p1 = Vector(p0), Vector(p1)
    t1, t2, ax = _frame(p1 - p0); L = (p1 - p0).length
    rings = []
    stations = 1 if bulge is None else 6
    for i in range(stations + 1):
        t = i / stations
        r = (r0 + (r1 - r0) * t) * (1.0 if bulge is None else bulge(t))
        c = p0 + ax * (L * t)
        rings.append([a.v(c + (t1 * math.cos(2 * math.pi * k / sides) + t2 * math.sin(2 * math.pi * k / sides)) * r,
                          cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), t), ca=(rnd, kind, t)) for k in range(sides)])
    for lo, hi in zip(rings, rings[1:]):
        for k in range(sides):
            k2 = (k + 1) % sides
            a.f((lo[k], lo[k2], hi[k2], hi[k]), mat)
    if cap:
        top = a.v(p1, cl=(0, 0, 1), ca=(rnd, kind, 1))
        for k in range(sides): a.f((rings[-1][k], rings[-1][(k + 1) % sides], top), mat)
        bot = a.v(p0, cl=(0, 0, 0), ca=(rnd, kind, 0))
        for k in range(sides): a.f((rings[0][(k + 1) % sides], rings[0][k], bot), mat)


def add_torus(a, c, n, R, r, segs, msegs, mat, rnd=0.0):
    t1, t2, n = _frame(n); c = Vector(c)
    rings = []
    for i in range(segs):
        A = 2 * math.pi * i / segs
        d = t1 * math.cos(A) + t2 * math.sin(A)
        rings.append([a.v(c + d * (R + r * math.cos(2 * math.pi * j / msegs)) + n * (r * math.sin(2 * math.pi * j / msegs)),
                          cl=(math.cos(A), math.sin(A), 0), ca=(rnd, 0, j / msegs)) for j in range(msegs)])
    for i in range(segs):
        i2 = (i + 1) % segs
        for j in range(msegs):
            j2 = (j + 1) % msegs
            a.f((rings[i][j], rings[i2][j], rings[i2][j2], rings[i][j2]), mat)


def add_ball(a, c, r, mat, sub=1, squash=1.0, rnd=0.0, spin=0.0):
    """Low-poly ball (octahedron subdivided): sub 0 = 8 faces, 1 = 32, 2 = 128."""
    c = Vector(c)
    pts = [Vector(p) for p in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))]
    faces = [(0, 2, 4), (2, 1, 4), (1, 3, 4), (3, 0, 4), (2, 0, 5), (1, 2, 5), (3, 1, 5), (0, 3, 5)]
    for _ in range(sub):
        mid = {}
        def M(i, j):
            key = (min(i, j), max(i, j))
            if key not in mid:
                pts.append(((pts[i] + pts[j]) * 0.5).normalized()); mid[key] = len(pts) - 1
            return mid[key]
        nf = []
        for i, j, k in faces:
            ij, jk, ki = M(i, j), M(j, k), M(k, i)
            nf += [(i, ij, ki), (ij, j, jk), (ki, jk, k), (ij, jk, ki)]
        faces = nf
    vs = [a.v(c + Vector((p.x * r, p.y * r, p.z * r * squash)), cl=tuple(p), ca=(rnd, 0, 0)) for p in pts]
    for i, j, k in faces: a.f((vs[i], vs[j], vs[k]), mat)


def coin_mound(a, rnd, cx, cy, z0, rx, ry, h, ncoin, coin_r, p=1.7, q=0.8, lump=0.07, edge_up=0.12, base=True, th_k=0.26, sides=8, skirt=0.0, gem_share=0.0):
    """A heap of coins: dark gold core (heightfield on a polar grid) covered by ncoin coins. Returns the height function."""
    ph = [rnd.uniform(0, 6.283) for _ in range(4)]
    def hf(x, y):
        dx, dy = (x - cx) / rx, (y - cy) / ry
        s = math.hypot(dx, dy)
        if s >= 1.0: return z0
        ang = math.atan2(dy, dx)
        w = 1.0 + lump * (math.sin(3 * ang + ph[0]) + 0.7 * math.sin(5 * ang + ph[1] + 3 * s)) + lump * 1.4 * math.sin(4 * s * 3.1 + ph[2])
        return z0 + h * ((1 - s ** p) ** q) * w
    if base:
        nr, ns = 8, 22
        rings = []
        for i in range(1, nr + 1):
            sr = i / nr
            ring = []
            for k in range(ns):
                ang = 2 * math.pi * k / ns
                x, y = cx + rx * sr * math.cos(ang) * 0.99, cy + ry * sr * math.sin(ang) * 0.99
                ring.append(a.v((x, y, hf(x, y) - 0.05 * (1 - sr) - (skirt if i == nr else 0.0)), cl=(sr * math.cos(ang), sr * math.sin(ang), 0), ca=(rnd.random(), 3, sr)))
            rings.append(ring)
        top = a.v((cx, cy, hf(cx, cy) - 0.05), cl=(0, 0, 0), ca=(rnd.random(), 3, 0))
        for k in range(ns): a.f((top, rings[0][k], rings[0][(k + 1) % ns]), 'mound')
        for lo, hi in zip(rings, rings[1:]):
            for k in range(ns):
                k2 = (k + 1) % ns
                a.f((lo[k2], lo[k], hi[k], hi[k2]), 'mound')
    for i in range(ncoin):
        ang = i * 2.39996 + rnd.uniform(-0.35, 0.35)
        s = math.sqrt((i + 0.5) / ncoin) * 1.02 + rnd.uniform(-0.03, 0.03)
        s = max(0.0, min(s, 1.02))
        x, y = cx + rx * s * math.cos(ang), cy + ry * s * math.sin(ang)
        e = 0.02
        gx = (hf(x + e, y) - hf(x - e, y)) / (2 * e); gy = (hf(x, y + e) - hf(x, y - e)) / (2 * e)
        n = Vector((-gx, -gy, 1.0)).normalized()
        tilt = 0.30 + 0.25 * rnd.random()
        n = (n + Vector((rnd.gauss(0, tilt), rnd.gauss(0, tilt), rnd.gauss(0, tilt * 0.6)))).normalized()
        if rnd.random() < edge_up and s < 0.95:                      # standing / leaning on edge
            hd = Vector((math.cos(ang + rnd.uniform(-1, 1)), math.sin(ang + rnd.uniform(-1, 1)), 0))
            n = (n * 0.35 + hd * 0.85 + Vector((0, 0, 0.1))).normalized()
        r = coin_r * (0.84 + 0.32 * rnd.random())
        z = hf(x, y)
        if gem_share and rnd.random() < gem_share:
            n = (n + Vector((rnd.gauss(0, 0.5), rnd.gauss(0, 0.5), 0.0))).normalized()
            add_gem(a, (x, y, z + 0.25 * r), n, r * 0.95, rnd.choice((5, 6, 6)), HEAP_GEM_COLS[rnd.randrange(len(HEAP_GEM_COLS))], rnd.uniform(0, 6.28), rnd.random())
        else:
            add_coin(a, (x, y, z + th_k * r * 0.5 + 0.02), n, r, r * th_k, sides, rnd.uniform(0, 6.28), rnd.random())
    return hf


def mouth_pile(a, rnd, mc, rad, n, coin_r, gem_share=0.0):
    """Coins (gems) heaped in an open sack mouth and tumbling over its lip."""
    for i in range(n):
        ang = rnd.uniform(0, 6.2832); s = math.sqrt(rnd.random()) * rad
        p = Vector((mc.x + s * math.cos(ang), mc.y + s * math.sin(ang), mc.z - 0.10 + 0.12 * (1 - s / rad) + rnd.uniform(0, 0.08)))
        nn = Vector((math.cos(ang) * (0.3 + 0.5 * s / rad) + rnd.gauss(0, 0.3), math.sin(ang) * (0.3 + 0.5 * s / rad) + rnd.gauss(0, 0.3), 1.0)).normalized()
        r = coin_r * (0.85 + 0.3 * rnd.random())
        if gem_share and rnd.random() < gem_share:
            add_gem(a, p, nn, r * 0.9, rnd.choice((5, 6)), HEAP_GEM_COLS[rnd.randrange(len(HEAP_GEM_COLS))], rnd.uniform(0, 6.28), rnd.random())
        else:
            add_coin(a, p, nn, r, r * 0.26, 10, rnd.uniform(0, 6.28), rnd.random())


def floor_scatter(a, rnd, cx, cy, rx, ry, rmin, n, coin_r, mat_gems=None, gem_share=0.0, z=0.0, avoid=None):
    """Coins (and optionally gems) lying on the floor around a heap: dense near rmin, thinning out to the ellipse (rx, ry)."""
    placed = []
    tries = 0
    while len(placed) < n and tries < n * 40:
        tries += 1
        ang = rnd.uniform(0, 6.2832); u = rnd.random() ** 1.7
        s = rmin + (1.0 - rmin) * u
        x, y = cx + rx * s * math.cos(ang), cy + ry * s * math.sin(ang)
        r = coin_r * (0.8 + 0.4 * rnd.random())
        if any((x - px) ** 2 + (y - py) ** 2 < (0.8 * (r + pr)) ** 2 for px, py, pr in placed): continue
        if avoid and avoid(x, y): continue
        placed.append((x, y, r))
    for x, y, r in placed:
        tilt = Vector((rnd.gauss(0, 0.10), rnd.gauss(0, 0.10), 1)).normalized()
        if gem_share and rnd.random() < gem_share:
            col = HEAP_GEM_COLS[rnd.randrange(len(HEAP_GEM_COLS))]
            nn = Vector((rnd.gauss(0, 0.9), rnd.gauss(0, 0.9), 1.0)).normalized()
            add_gem(a, (x, y, z + 0.62 * r), nn, r * 0.8, rnd.choice((5, 6)), col, rnd.uniform(0, 6.28), rnd.random())
        else:
            add_coin(a, (x, y, z + 0.26 * r * 0.5 + 0.004), tilt, r, r * 0.26, 8, rnd.uniform(0, 6.28), rnd.random())


def add_sack(a, rnd, c, h, rad, lean=(0.0, 0.0), twist=0.0, mouth=0.62, seg=22):
    """Burlap sack standing on c: bulging belly, pinched neck, flared mouth; wrinkles and a lean. Returns the mouth centre."""
    prof = [(0.0, 0.0), (0.015, 0.52), (0.10, 0.84), (0.26, 0.99), (0.46, 1.0), (0.62, 0.88), (0.74, 0.62), (0.83, 0.40), (0.89, 0.34), (0.95, 0.47), (1.0, mouth * 1.0)]
    c = Vector(c)
    ph = [rnd.uniform(0, 6.28) for _ in range(5)]
    rings = []
    for t, rf in prof:
        ring = []
        for k in range(seg):
            ang = 2 * math.pi * k / seg
            w = 1.0 + 0.07 * math.sin(3 * ang + 6 * t + ph[0]) + 0.05 * math.sin(7 * ang - 9 * t + ph[1]) + 0.03 * math.sin(11 * ang + 14 * t + ph[2])
            if t > 0.8: w += 0.10 * math.sin(5 * ang + ph[3] + twist * t)
            r = rad * rf * w
            x = c.x + r * math.cos(ang) + lean[0] * h * t * t
            y = c.y + r * math.sin(ang) + lean[1] * h * t * t
            sag = -0.05 * h * math.sin(math.pi * min(t / 0.5, 1.0)) * (1 - t) * 0.0
            ring.append(a.v((x, y, c.z + h * t + sag), cl=(math.cos(ang) * rf, math.sin(ang) * rf, t), ca=(rnd.random(), 0, t)))
        rings.append(ring if rf > 1e-6 else ring)
    # bottom: first ring has radius 0 -> collapse to one vertex
    bot = a.v(rings[0][0].co, cl=(0, 0, 0), ca=(0, 0, 0))
    for k in range(seg): a.f((rings[1][(k + 1) % seg], rings[1][k], bot), 'burlap')
    for lo, hi in zip(rings[1:], rings[2:]):
        for k in range(seg):
            k2 = (k + 1) % seg
            a.f((lo[k], lo[k2], hi[k2], hi[k]), 'burlap')
    # inside of the mouth: a short inner wall so the open top is not a hole into nothing
    top = rings[-1]
    inner = [a.v((c.x + (v.co.x - c.x - lean[0] * h) * 0.78 + lean[0] * h, c.y + (v.co.y - c.y - lean[1] * h) * 0.78 + lean[1] * h, v.co.z - 0.16 * h), cl=(0, 0, 1), ca=(0.5, 0, 1)) for v in top]
    for k in range(seg):
        k2 = (k + 1) % seg
        a.f((inner[k2], inner[k], top[k], top[k2]), 'burlap')
    mc = Vector((c.x + lean[0] * h, c.y + lean[1] * h, c.z + h))
    return mc


HEAP_GEM_COLS = []     # filled in by heap_mats() (linear colours)


def heap_mats(kind):
    global HEAP_GEM_COLS
    HEAP_GEM_COLS = [C(0.80, 0.04, 0.10)[:3], C(0.08, 0.28, 0.95)[:3], C(0.05, 0.62, 0.22)[:3], C(0.55, 0.12, 0.80)[:3], C(1.0, 0.62, 0.05)[:3], C(0.72, 0.84, 0.95)[:3], C(0.05, 0.62, 0.70)[:3]]
    HEAP_GEM_COLS += [HEAP_GEM_COLS[0], HEAP_GEM_COLS[1], HEAP_GEM_COLS[2], HEAP_GEM_COLS[3], HEAP_GEM_COLS[0], HEAP_GEM_COLS[1], HEAP_GEM_COLS[4]]
    mats = {'coin': m_coin(), 'mound': m_mound()}
    if kind in ('gold', 'misc2'): mats['burlap'] = m_burlap(); mats['rope'] = m_rope()
    if kind in ('misc2', 'misc1'): mats['gem'] = m_gem_attr()
    if kind in ('misc3', 'misc4'): mats['wood'] = m_stave(16); mats['iron'] = m_steel('hoop', (0.20, 0.20, 0.23), (0.50, 0.51, 0.55))
    if kind == 'misc1':
        mats['trim'] = m_gold('trim', (0.98, 0.70, 0.14)); mats['velvet'] = m_velvet()
        mats['blade'] = m_steel('blade', (0.55, 0.58, 0.64), (0.86, 0.88, 0.92)); mats['grip'] = m_simple('grip', (0.22, 0.07, 0.30), (0.46, 0.17, 0.62), (0.5, 0.7), scale=30.0, bump_s=0.4)
    return mats


def m_coin():
    mat = bpy.data.materials.new('coin'); nt, b, _ = nodes_of(mat)
    def attr(name):
        n = nt.nodes.new('ShaderNodeAttribute'); n.attribute_name = name; n.attribute_type = 'GEOMETRY'
        s = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(n.outputs['Vector'], s.inputs['Vector'])
        return s.outputs[0], s.outputs[1], s.outputs[2]
    x, y, _z = attr('cl'); rnd, kind, _t = attr('ca')
    r = math_node(nt, 'SQRT', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', x, x), math_node(nt, 'MULTIPLY', y, y)))
    th = math_node(nt, 'ARCTAN2', y, x)
    c5 = math_node(nt, 'COSINE', math_node(nt, 'MULTIPLY', th, 5.0))
    sden = math_node(nt, 'ADD', 0.30, math_node(nt, 'MULTIPLY', c5, 0.10))
    s = math_node(nt, 'DIVIDE', r, sden)
    star = ramp(nt, s, [(0.0, G(1.0)), (0.80, G(0.92)), (1.0, G(0.0))])
    core = ramp(nt, r, [(0.0, G(1.0)), (0.50, G(1.0)), (0.60, G(0.0))])
    pip = ramp(nt, r, [(0.0, G(0.0)), (0.07, G(0.0)), (0.09, G(0.45)), (0.12, G(0.0))])     # small dimple in the star's heart
    emb = math_node(nt, 'SUBTRACT', math_node(nt, 'MULTIPLY', star, core), pip)
    rim = ramp(nt, r, [(0.0, G(0.30)), (0.60, G(0.30)), (0.68, G(0.08)), (0.76, G(0.10)), (0.82, G(0.88)), (0.93, G(1.0)), (0.975, G(0.60)), (1.0, G(0.0))])
    # beaded ring between field and rim: 28 beads
    beads = math_node(nt, 'MULTIPLY', ramp(nt, r, [(0.62, G(0.0)), (0.66, G(1.0)), (0.72, G(0.0))]),
                      ramp(nt, math_node(nt, 'FRACT', math_node(nt, 'MULTIPLY', th, 28.0 / 6.2831853 + 0.0)), [(0.0, G(0.0)), (0.3, G(1.0)), (0.7, G(1.0)), (1.0, G(0.0))]))
    h_top = math_node(nt, 'MAXIMUM', math_node(nt, 'MAXIMUM', rim, math_node(nt, 'MULTIPLY', emb, 0.9)), math_node(nt, 'MULTIPLY', beads, 0.5))
    fr = math_node(nt, 'FRACT', math_node(nt, 'MULTIPLY', th, 30.0 / 6.2831853))
    h_side = math_node(nt, 'MULTIPLY', ramp(nt, fr, [(0.0, G(0.0)), (0.5, G(1.0)), (1.0, G(0.0))]), 0.8)
    grit = noise(nt, 70.0, 3, 0.5, tex_coord(nt)).outputs['Fac']
    hh = math_node(nt, 'ADD', math_node(nt, 'ADD', h_side, math_node(nt, 'MULTIPLY', math_node(nt, 'SUBTRACT', h_top, h_side), kind)), math_node(nt, 'MULTIPLY', grit, 0.07))
    hc = math_node(nt, 'MULTIPLY', hh, 1.0, clamp=True)
    tint = mix_rgb(nt, rnd, C(1.0, 0.83, 0.30), C(0.95, 0.66, 0.15))
    shade = ramp(nt, hc, [(0.0, C(0.36, 0.25, 0.12)), (0.30, C(0.80, 0.64, 0.42)), (0.65, C(1.0, 0.95, 0.88)), (1.0, C(1.0, 1.0, 1.0))])
    col = mix_rgb(nt, 1.0, tint, shade, 'MULTIPLY')
    dirt = math_node(nt, 'MULTIPLY', ramp(nt, noise(nt, 6.0, 4, 0.6, tex_coord(nt)).outputs['Fac'], [(0.55, G(0.0)), (0.80, G(1.0))]), 0.45)
    col = mix_rgb(nt, dirt, col, C(0.38, 0.22, 0.06))
    rough = math_node(nt, 'ADD', ramp(nt, hc, [(0.0, G(0.66)), (0.45, G(0.40)), (1.0, G(0.22))]), math_node(nt, 'MULTIPLY', grit, 0.12), clamp=True)
    setp(b, nt, base=col, metal=1.0, rough=rough, normal=bump(nt, hc, 0.9, 0.025))
    return mat


def m_mound():
    return m_simple('mound', (0.50, 0.32, 0.06), (0.88, 0.60, 0.12), (0.45, 0.7), 1.0, 9.0, 0.5, 60.0)


def m_burlap():
    mat = bpy.data.materials.new('burlap'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    ck = nt.nodes.new('ShaderNodeTexChecker'); ck.inputs['Scale'].default_value = 34.0; nt.links.new(co, ck.inputs['Vector'])
    ck2 = nt.nodes.new('ShaderNodeTexChecker'); ck2.inputs['Scale'].default_value = 17.0; nt.links.new(co, ck2.inputs['Vector'])
    n1 = noise(nt, 9.0, 5, 0.6, co).outputs['Fac']; n2 = noise(nt, 55.0, 3, 0.5, co).outputs['Fac']
    weave = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', ck.outputs['Fac'], 0.55), math_node(nt, 'MULTIPLY', ck2.outputs['Fac'], 0.25))
    base = ramp(nt, math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', n1, 0.8), math_node(nt, 'MULTIPLY', n2, 0.2)), [(0.25, C(0.50, 0.35, 0.18)), (0.6, C(0.72, 0.55, 0.32)), (0.85, C(0.84, 0.69, 0.44))])
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', weave, 0.55), base, C(0.28, 0.18, 0.09))
    stain = ramp(nt, noise(nt, 3.0, 4, 0.6, co).outputs['Fac'], [(0.55, G(0.0)), (0.8, G(0.6))])
    col = mix_rgb(nt, stain, col, C(0.24, 0.16, 0.08))
    h = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', weave, 0.6), math_node(nt, 'MULTIPLY', n2, 0.5))
    setp(b, nt, base=col, metal=0.0, rough=0.92, normal=bump(nt, h, 0.7, 0.02))
    return mat


def m_rope():
    mat = bpy.data.materials.new('rope'); nt, b, _ = nodes_of(mat)
    co = tex_coord(nt)
    w = nt.nodes.new('ShaderNodeTexWave'); w.wave_type = 'BANDS'; w.inputs['Scale'].default_value = 70.0; w.inputs['Distortion'].default_value = 2.0
    nt.links.new(co, w.inputs['Vector'])
    n = noise(nt, 40.0, 3, 0.5, co).outputs['Fac']
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', w.outputs['Fac'], 0.6), C(0.70, 0.56, 0.34), C(0.38, 0.27, 0.14))
    setp(b, nt, base=col, metal=0.0, rough=0.85, normal=bump(nt, math_node(nt, 'ADD', w.outputs['Fac'], math_node(nt, 'MULTIPLY', n, 0.4)), 0.8, 0.01))
    return mat


def m_velvet():
    mat = bpy.data.materials.new('velvet'); nt, b, _ = nodes_of(mat)
    n = noise(nt, 14.0, 4, 0.6, tex_coord(nt)).outputs['Fac']
    setp(b, nt, base=mix_rgb(nt, n, C(0.45, 0.03, 0.08), C(0.78, 0.10, 0.16)), metal=0.0, rough=0.95, normal=bump(nt, n, 0.2, 0.01))
    return mat


def m_stave(sides, tint=None):
    mat = bpy.data.materials.new('wood'); nt, b, _ = nodes_of(mat)
    at = nt.nodes.new('ShaderNodeAttribute'); at.attribute_name = 'cl'; at.attribute_type = 'GEOMETRY'
    s = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(at.outputs['Vector'], s.inputs['Vector'])
    x, y, zt = s.outputs[0], s.outputs[1], s.outputs[2]
    th = math_node(nt, 'ARCTAN2', y, x)
    u = math_node(nt, 'MULTIPLY', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', th, 1.0 / 6.2831853), 0.5), float(sides))
    su = math_node(nt, 'FLOOR', u); fu = math_node(nt, 'SUBTRACT', u, su)
    seam = ramp(nt, fu, [(0.0, G(1.0)), (0.05, G(0.0)), (0.95, G(0.0)), (1.0, G(1.0))])
    rs = math_node(nt, 'FRACT', math_node(nt, 'MULTIPLY', math_node(nt, 'SINE', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', su, 12.9898), 7.1)), 43758.5453))
    cv = nt.nodes.new('ShaderNodeCombineXYZ')
    nt.links.new(math_node(nt, 'MULTIPLY', fu, 5.0), cv.inputs['X']); nt.links.new(math_node(nt, 'MULTIPLY', su, 6.3), cv.inputs['Y']); nt.links.new(math_node(nt, 'MULTIPLY', zt, 1.6), cv.inputs['Z'])
    grain = noise(nt, 4.0, 5, 0.6, cv.outputs['Vector']).outputs['Fac']
    tone = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', grain, 0.55), math_node(nt, 'MULTIPLY', rs, 0.45))
    if tint == 'green':
        lo_c, hi_c = C(0.08, 0.22, 0.05), C(0.28, 0.56, 0.14)
    elif tint == 'red':
        lo_c, hi_c = C(0.32, 0.035, 0.025), C(0.76, 0.11, 0.065)
    else:
        lo_c, hi_c = C(0.34, 0.19, 0.09), C(0.70, 0.46, 0.22)
    col = mix_rgb(nt, tone, lo_c, hi_c)
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', seam, 0.85), col, C(0.07, 0.04, 0.02))
    h = math_node(nt, 'ADD', math_node(nt, 'SUBTRACT', 0.7, math_node(nt, 'MULTIPLY', seam, 0.7)), math_node(nt, 'MULTIPLY', grain, 0.3))
    setp(b, nt, base=col, metal=0.0, rough=ramp(nt, tone, [(0.0, G(0.78)), (1.0, G(0.55))]), normal=bump(nt, h, 0.9, 0.03))
    return mat


def m_gem_attr():
    mat = bpy.data.materials.new('gem'); nt, b, _ = nodes_of(mat)
    g = nt.nodes.new('ShaderNodeAttribute'); g.attribute_name = 'gc'; g.attribute_type = 'GEOMETRY'
    cl = nt.nodes.new('ShaderNodeAttribute'); cl.attribute_name = 'cl'; cl.attribute_type = 'GEOMETRY'
    s = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(cl.outputs['Vector'], s.inputs['Vector'])
    z = s.outputs[2]
    bright = ramp(nt, z, [(-0.8, G(0.42)), (0.0, G(0.80)), (0.42, G(1.0)), (0.7, G(0.78))])
    tint = nt.nodes.new('ShaderNodeVectorMath'); tint.operation = 'SCALE'; nt.links.new(g.outputs['Vector'], tint.inputs[0])
    nt.links.new(math_node(nt, 'MULTIPLY', ramp(nt, z, [(-0.8, G(0.45)), (0.0, G(0.85)), (0.42, G(1.15))]), 1.0), tint.inputs['Scale'])
    em = nt.nodes.new('ShaderNodeVectorMath'); em.operation = 'SCALE'; nt.links.new(g.outputs['Vector'], em.inputs[0]); em.inputs['Scale'].default_value = 1.0
    setp(b, nt, base=tint.outputs['Vector'], metal=0.0, rough=0.07, emis=em.outputs['Vector'], emis_strength=0.30)
    return mat


def add_barrel(a, rnd, c, R, hgt, bulge, hoops, sides=16, rim=0.10, depth=0.30, band=0.095, rimband=None):
    """Wooden barrel / tub standing on c: bulged staves (the wood shader reads cl), open top with a rim, iron hoops."""
    def rr(t): return R * (1.0 + bulge * (1.0 - (2 * t - 1) ** 2))
    nz = 9
    rings = []
    for i in range(nz):
        t = i / (nz - 1)
        rings.append([a.v((c[0] + rr(t) * math.cos(2 * math.pi * k / sides), c[1] + rr(t) * math.sin(2 * math.pi * k / sides), c[2] + hgt * t),
                          cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), t), ca=(0.5, 0, t)) for k in range(sides)])
    for lo, hi in zip(rings, rings[1:]):
        for k in range(sides):
            k2 = (k + 1) % sides
            a.f((lo[k], lo[k2], hi[k2], hi[k]), 'wood')
    rt = rr(1.0)
    ring_in = [a.v((c[0] + (rt - rim * R) * math.cos(2 * math.pi * k / sides), c[1] + (rt - rim * R) * math.sin(2 * math.pi * k / sides), c[2] + hgt),
                   cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), 1.0), ca=(0.5, 0, 1)) for k in range(sides)]
    top = [a.v(v.co, cl=tuple(v[a.cl]), ca=(0.5, 0, 1)) for v in rings[-1]]
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((top[k], top[k2], ring_in[k2], ring_in[k]), 'wood')
    low = [a.v((v.co.x, v.co.y, v.co.z - depth), cl=tuple(v[a.cl]), ca=(0.5, 0, 0.9)) for v in ring_in]
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((low[k2], low[k], ring_in[k], ring_in[k2]), 'wood')
    for t in hoops:
        z0 = hgt * t - 0.5 * band * hgt; z1 = z0 + band * hgt
        rout = max(rr(max(0.0, z0 / hgt)), rr(min(1.0, z1 / hgt))) + 0.045 * R
        rmid = rr(t)
        add_ring_band(a, (c[0], c[1], c[2]), rout - 0.075 * R, rout, z0, z1, sides, 'hoop')
    return rt


def add_blade(a, c, d, up, L, w, t, mat):
    """Rhombic dagger blade from c along d (width direction up x d)."""
    d = Vector(d).normalized(); up = Vector(up).normalized()
    s = d.cross(up).normalized(); up = s.cross(d).normalized(); c = Vector(c)
    stations = [(0.0, w * 0.85, t * 0.9), (0.10 * L, w, t), (0.62 * L, w * 0.90, t * 0.8)]
    rings = []
    for off, ww, tt in stations:
        p = c + d * off
        rings.append([a.v(p + s * ww, cl=(0, 0, 0)), a.v(p + up * tt, cl=(0, 0, 0)), a.v(p - s * ww, cl=(0, 0, 0)), a.v(p - up * tt, cl=(0, 0, 0))])
    tip = a.v(c + d * L, cl=(0, 0, 0))
    for lo, hi in zip(rings, rings[1:]):
        for k in range(4):
            k2 = (k + 1) % 4
            a.f((lo[k], hi[k], hi[k2], lo[k2]), mat)
    for k in range(4):
        k2 = (k + 1) % 4
        a.f((rings[-1][k], tip, rings[-1][k2]), mat)


def add_crown(a, rnd, c, rad, band_h, spike_h, axis, spin, n_spikes=5):
    """Gold crown with spikes, ball tips and set stones; axis = its up direction (it lies tilted on the pile)."""
    t1, t2, ax = _frame(axis); c = Vector(c)
    sides = n_spikes * 4
    def P(r, z, ang): return c + (t1 * math.cos(ang + spin) + t2 * math.sin(ang + spin)) * r + ax * z
    def ring(r, z, cz, ca1=0):
        return [a.v(P(r, z, 2 * math.pi * k / sides), cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), cz), ca=(rnd.random(), ca1, cz)) for k in range(sides)]
    ob, ot = ring(rad, 0.0, 0.0), ring(rad * 1.10, band_h, 1.0)
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((ob[k], ob[k2], ot[k2], ot[k]), 'trim')
    ob2, ot2 = ring(rad * 0.92, 0.0, 0.0), ring(rad * 1.0, band_h, 1.0)
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((ot2[k2], ot2[k], ob2[k], ob2[k2]), 'velvet')
    rimt = ring(rad * 1.10, band_h, 1.0)
    rimi = ring(rad * 1.0, band_h, 1.0)
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((rimt[k], rimt[k2], rimi[k2], rimi[k]), 'trim')
    rimb = ring(rad * 1.0, 0.0, 0.0); rimb2 = ring(rad * 0.92, 0.0, 0.0)
    rimb3 = ring(rad, 0.0, 0.0)
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((rimb3[k], rimb3[k2], rimb[k2], rimb[k]), 'trim')
    for i in range(n_spikes):
        A = 2 * math.pi * (i + 0.5) / n_spikes
        for hh in (spike_h,):
            base = [a.v(P(rad * 1.10 * 0.98, band_h, A + dA), cl=(0, 0, 1), ca=(rnd.random(), 0, 1)) for dA in (-0.36, 0.36)]
            base += [a.v(P(rad * 1.0 * 0.96, band_h, A + dA), cl=(0, 0, 1), ca=(rnd.random(), 0, 1)) for dA in (0.36, -0.36)]
            tip = a.v(P(rad * 1.05, band_h + hh, A), cl=(0, 0, 1), ca=(rnd.random(), 0, 1))
            a.f((base[0], base[1], tip), 'trim'); a.f((base[1], base[2], tip), 'trim'); a.f((base[2], base[3], tip), 'trim'); a.f((base[3], base[0], tip), 'trim')
            add_ball(a, P(rad * 1.05, band_h + hh + 0.03, A), rad * 0.13, 'trim', sub=0, squash=1.0, rnd=rnd.random())
        # stone set in the band below each spike
        nrm = (t1 * math.cos(A + spin) + t2 * math.sin(A + spin))
        col = HEAP_GEM_COLS[(0, 1, 2, 0, 1)[i % 5]]
        add_gem(a, P(rad * 1.12, band_h * 0.52, A), nrm, rad * 0.20, 6, col, rnd.uniform(0, 6), rnd.random())
        # half-way notch gem on the rim between spikes
        A2 = A + math.pi / n_spikes
        add_gem(a, P(rad * 1.10, band_h * 0.52, A2), t1 * math.cos(A2 + spin) + t2 * math.sin(A2 + spin), rad * 0.09, 5, HEAP_GEM_COLS[4], 0.0, rnd.random())


def add_sceptre(a, rnd, base, d, length):
    base = Vector(base); d = Vector(d).normalized()
    tip = base + d * length
    add_tube(a, base, tip, 0.085, 0.07, 8, 'trim', cap=True)
    for t in (0.18, 0.5, 0.78):
        add_torus(a, base + d * (length * t), d, 0.075, 0.032, 12, 5, 'trim', rnd.random())
    add_ball(a, tip + d * 0.14, 0.23, 'trim', sub=1, squash=1.0, rnd=rnd.random())
    add_torus(a, tip + d * 0.14, d, 0.235, 0.035, 16, 5, 'trim', rnd.random())
    add_gem(a, tip + d * 0.36, d, 0.17, 6, HEAP_GEM_COLS[0], 0.3, 0.5)
    for k in range(4):
        ang = k * math.pi / 2 + 0.4
        t1, t2, _ = _frame(d)
        out = (t1 * math.cos(ang) + t2 * math.sin(ang))
        add_gem(a, tip + d * 0.16 + out * 0.23, out, 0.065, 5, HEAP_GEM_COLS[(1, 2, 3, 1)[k]], 0.0, rnd.random())


def build_heap(kind):
    seeds = {'gold': 11, 'misc1': 23, 'misc2': 37, 'misc3': 41, 'misc4': 53}
    def make():
        global BAKE
        BAKE = HEAP_BAKE
        import random
        rnd = random.Random(seeds[kind])
        mats = heap_mats(kind)
        a = Acc(list(mats.values()))
        if kind == 'gold':
            hf = coin_mound(a, rnd, 0.10, -0.10, 0.0, 1.45, 1.15, 0.74, 150, 0.17, p=1.4, q=0.9, edge_up=0.2)
            sx, sy = -0.45, -0.22
            sack_h = 1.12
            c0 = Vector((sx, sy, hf(sx, sy) - 0.14))
            lean = (-0.16, 0.10)
            mc = add_sack(a, rnd, c0, sack_h, 0.68, lean=lean, twist=1.0)
            neck = Vector((c0.x + lean[0] * sack_h * 0.89 ** 2, c0.y + lean[1] * sack_h * 0.89 ** 2, c0.z + sack_h * 0.89))
            add_torus(a, neck, (-lean[0] * 0.5, -lean[1] * 0.5, 1.0), 0.245, 0.05, 16, 6, 'rope', rnd.random())
            mouth_pile(a, rnd, mc, 0.36, 9, 0.17)
            floor_scatter(a, rnd, 0.05, -0.10, 2.28, 1.80, 0.62, 40, 0.17)
        elif kind == 'misc2':
            hf = coin_mound(a, rnd, 0.40, 0.05, 0.0, 1.10, 0.90, 0.62, 95, 0.15, p=1.4, q=0.9, gem_share=0.88, th_k=0.26, sides=10, edge_up=0.2)
            sx, sy = -0.55, -0.10
            sack_h = 1.12
            c0 = Vector((sx, sy, 0.0))
            lean = (-0.14, 0.12)
            mc = add_sack(a, rnd, c0, sack_h, 0.62, lean=lean, twist=2.0, mouth=0.66)
            neck = Vector((c0.x + lean[0] * sack_h * 0.89 ** 2, c0.y + lean[1] * sack_h * 0.89 ** 2, c0.z + sack_h * 0.89))
            add_torus(a, neck, (-lean[0] * 0.5, -lean[1] * 0.5, 1.0), 0.22, 0.045, 16, 6, 'rope', rnd.random())
            mouth_pile(a, rnd, mc, 0.30, 9, 0.14, gem_share=0.9)
            floor_scatter(a, rnd, 0.0, 0.0, 1.38, 1.2, 0.62, 34, 0.14, gem_share=0.8)
        elif kind == 'misc1':
            hf = coin_mound(a, rnd, 0.0, 0.0, 0.0, 1.30, 1.05, 0.60, 82, 0.18, p=1.5, q=0.9, gem_share=0.05)
            add_crown(a, rnd, (0.78, 0.50, hf(0.78, 0.5) + 0.10), 0.48, 0.30, 0.66, (0.30, -0.45, 0.85), 0.4)
            add_sceptre(a, rnd, (-0.20, -0.02, hf(-0.2, -0.02) - 0.05), (-0.12, 0.06, 1.0), 1.15)
            # dagger lying on the floor in front of the heap
            dd = Vector((math.cos(-0.5), math.sin(-0.5), 0.0)); ctr = Vector((-0.55, -1.30, 0.07))
            add_blade(a, ctr + dd * 0.62, dd, (0, 0, 1), 1.25, 0.11, 0.035, 'blade')
            add_tube(a, ctr + dd * 0.62, ctr + dd * 0.18, 0.050, 0.047, 8, 'grip')
            add_tube(a, ctr + dd * 0.65 + Vector((-dd.y, dd.x, 0)) * 0.30, ctr + dd * 0.65 - Vector((-dd.y, dd.x, 0)) * 0.30, 0.04, 0.04, 6, 'trim')
            add_ball(a, ctr + dd * 0.12, 0.085, 'trim', sub=1)
            add_gem(a, ctr + dd * 0.08 + Vector((0, 0, 0.05)), (0, 0, 1), 0.07, 6, HEAP_GEM_COLS[1], 0.0, 0.5)
            floor_scatter(a, rnd, 0.0, 0.0, 1.50, 1.30, 0.66, 36, 0.16)
        elif kind == 'misc3':
            R, H = 1.10, 1.18
            add_barrel(a, rnd, (0.0, 0.0, 0.0), R, H, 0.07, (0.15, 0.50, 0.86), band=0.10)
            hf = coin_mound(a, rnd, 0.0, 0.0, H - 0.04, 1.02, 1.02, 0.50, 62, 0.165, p=2.2, q=0.9, skirt=0.32, edge_up=0.06)
            for i in range(9):                              # coins resting on the rim and spilling over it
                ang = rnd.uniform(0, 6.28)
                add_coin(a, ((R + 0.02) * math.cos(ang), (R + 0.02) * math.sin(ang), H + 0.02), (math.cos(ang) * 0.7, math.sin(ang) * 0.7, 1.0), 0.15, 0.04, 10, ang, rnd.random())
            floor_scatter(a, rnd, 0.0, 0.0, 1.50, 1.50, 0.76, 30, 0.17)
        elif kind == 'misc4':
            R, H = 1.12, 2.42
            add_barrel(a, rnd, (0.0, 0.0, 0.0), R, H, 0.07, (0.07, 0.34, 0.67, 0.93), band=0.06)
            hf = coin_mound(a, rnd, 0.0, 0.0, H - 0.04, 1.02, 1.02, 0.40, 54, 0.165, p=2.2, q=0.9, skirt=0.32, edge_up=0.06)
            for i in range(10):
                ang = rnd.uniform(0, 6.28)
                add_coin(a, ((R + 0.02) * math.cos(ang), (R + 0.02) * math.sin(ang), H + 0.02), (math.cos(ang) * 0.7, math.sin(ang) * 0.7, 1.0), 0.15, 0.04, 10, ang, rnd.random())
            floor_scatter(a, rnd, 0.0, 0.0, 1.50, 1.50, 0.76, 30, 0.17)
        print(f'HEAP {kind}: {a.tri_count()} triangles', flush=True)
        return a.build(kind, 34)
    return make


# ------------------------------------------------------------------ world items: barrel (BAROBJ / BARPOI) and chest (CHEST / CHESTG)
# The arcade barrel is a closed hexagonal barrel 2.72 high (x +-1.37, z +-1.18, lid on top); the chest is a body (x +-1.52, z 0..2.25,
# y -1.43..0 in game space) and a separate lid (y 0..0.55) the game swings open about the node origin (back top edge). The chest
# parts are authored in the frame of the draw they replace (Blender x = game x, Blender y = game z, Blender z = game y).

def add_box(a, c, s, mat, bevel=0.03, kind=0, rnd=0.0, seg=2):
    """Bevelled box centred on c, size s; every face gets its own vertices with cl = (u, v, 0): its two face-local coordinates in -1..1."""
    t = bmesh.new()
    bmesh.ops.create_cube(t, size=1.0)
    for v in t.verts: v.co = Vector((v.co.x * s[0], v.co.y * s[1], v.co.z * s[2]))
    if bevel:
        bmesh.ops.bevel(t, geom=list(t.edges), offset=bevel, offset_type='OFFSET', segments=seg, profile=0.5, affect='EDGES')
    bmesh.ops.recalc_face_normals(t, faces=t.faces)
    c = Vector(c)
    for f in t.faces:
        n = f.normal
        ax = max(range(3), key=lambda i: abs(n[i]))
        vs = []
        for l in f.loops:
            p = l.vert.co
            if ax == 2: u, w = p.x / (s[0] / 2), p.y / (s[1] / 2)
            elif ax == 1: u, w = p.x / (s[0] / 2), p.z / (s[2] / 2)
            else: u, w = p.y / (s[1] / 2), p.z / (s[2] / 2)
            vs.append(a.v(c + p, cl=(u, w, 0), ca=(rnd, kind, 0)))
        a.f(vs, mat)
    t.free()


def add_lid_arc(a, x0, x1, yb, yf, zb, rise, thick, mat_out, mat_in, rnd, n=10):
    """Arched chest lid between x0 and x1, from the back edge y=yb to the front edge y=yf (hinge height zb), `rise` high, a shell `thick` thick."""
    mid, half = 0.5 * (yb + yf), 0.5 * (yf - yb)
    def z_of(y): return zb + rise * max(0.0, 1.0 - ((y - mid) / half) ** 2) ** 0.55
    ys = [yb + (yf - yb) * i / n for i in range(n + 1)]
    outer = [(y, z_of(y)) for y in ys]
    inner = [(y + (thick if y < mid else -thick) * (0.0 if i in (0, n) else 0.0), max(zb - 0.01, z_of(y) - thick)) for i, y in enumerate(ys)]
    inner = [(yb + thick * 0.0 + (y - yb) * (1 - 2 * thick / (yf - yb)) + thick, max(zb, z_of(y) - thick)) for y, _ in outer]
    inner[0] = (yb + thick, zb); inner[-1] = (yf - thick, zb)
    def strip(pts, xa, xb, mat, flip, kind):
        ring = []
        for i, (y, z) in enumerate(pts):
            phi = -1.0 + 2.0 * i / n
            ring.append((a.v((xa, y, z), cl=(-1.0, phi, 0), ca=(rnd, kind, 0)), a.v((xb, y, z), cl=(1.0, phi, 0), ca=(rnd, kind, 0))))
        for (l0, r0), (l1, r1) in zip(ring, ring[1:]):
            a.f((l0, r0, r1, l1) if not flip else (l0, l1, r1, r0), mat)
    strip(outer, x0, x1, mat_out, False, 2)                    # top, seen from above
    strip(inner, x0, x1, mat_in, True, 2)                      # underside, seen when the lid is open
    for xe, flip in ((x0, True), (x1, False)):                 # end caps: outer curve then the inner curve back
        pts = outer + inner[::-1]
        vs = [a.v((xe, y, z), cl=(0, (y - mid) / half, (z - zb) / max(rise, 1e-3)), ca=(rnd, 3, 0)) for y, z in pts]
        a.f(vs[::-1] if flip else vs, mat_out)
    for (po, pi, yy) in ((outer[0], inner[0], 0), (outer[-1], inner[-1], 1)):      # back and front lips
        q = [a.v((x0, po[0], po[1]), cl=(-1, 0, 0), ca=(rnd, 3, 0)), a.v((x1, po[0], po[1]), cl=(1, 0, 0), ca=(rnd, 3, 0)),
             a.v((x1, pi[0], pi[1]), cl=(1, 1, 0), ca=(rnd, 3, 0)), a.v((x0, pi[0], pi[1]), cl=(-1, 1, 0), ca=(rnd, 3, 0))]
        a.f(q if yy == 1 else q[::-1], mat_out)
    return z_of


def m_cwood(ebony=False):
    """Chest planks: cl = (along the plank, across the planks), 4 planks over the -1..1 range, walnut or ebony tones, seams, grain."""
    mat = bpy.data.materials.new('cwood'); nt, b, _ = nodes_of(mat)
    at = nt.nodes.new('ShaderNodeAttribute'); at.attribute_name = 'cl'; at.attribute_type = 'GEOMETRY'
    s = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(at.outputs['Vector'], s.inputs['Vector'])
    u, v = s.outputs[0], s.outputs[1]
    pl = math_node(nt, 'MULTIPLY', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', v, 0.5), 0.5), 4.0)
    ps = math_node(nt, 'FLOOR', pl); fs = math_node(nt, 'SUBTRACT', pl, ps)
    seam = ramp(nt, fs, [(0.0, G(1.0)), (0.04, G(0.0)), (0.96, G(0.0)), (1.0, G(1.0))])
    rs = math_node(nt, 'FRACT', math_node(nt, 'MULTIPLY', math_node(nt, 'SINE', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', ps, 12.9898), 3.7)), 43758.5453))
    cv = nt.nodes.new('ShaderNodeCombineXYZ')
    nt.links.new(math_node(nt, 'MULTIPLY', u, 1.4), cv.inputs['X']); nt.links.new(math_node(nt, 'MULTIPLY', ps, 7.7), cv.inputs['Y']); nt.links.new(math_node(nt, 'MULTIPLY', fs, 9.0), cv.inputs['Z'])
    grain = noise(nt, 3.0, 5, 0.6, cv.outputs['Vector'], dist=0.6).outputs['Fac']
    tone = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', grain, 0.6), math_node(nt, 'MULTIPLY', rs, 0.4))
    lo_c, hi_c = (C(0.09, 0.06, 0.05), C(0.24, 0.14, 0.10)) if ebony else (C(0.22, 0.11, 0.05), C(0.54, 0.32, 0.15))
    col = mix_rgb(nt, tone, lo_c, hi_c)
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', seam, 0.9), col, C(0.05, 0.025, 0.012))
    h = math_node(nt, 'ADD', math_node(nt, 'SUBTRACT', 0.75, math_node(nt, 'MULTIPLY', seam, 0.75)), math_node(nt, 'MULTIPLY', grain, 0.35))
    setp(b, nt, base=col, metal=0.0, rough=ramp(nt, tone, [(0.0, G(0.76 if ebony else 0.80)), (1.0, G(0.46 if ebony else 0.52))]), normal=bump(nt, h, 0.9, 0.025))
    return mat


def m_lidwood(tint=None):
    """Barrel lid: five planks across x with seams, grain along y."""
    mat = bpy.data.materials.new('lid'); nt, b, _ = nodes_of(mat)
    at = nt.nodes.new('ShaderNodeAttribute'); at.attribute_name = 'cl'; at.attribute_type = 'GEOMETRY'
    s = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(at.outputs['Vector'], s.inputs['Vector'])
    x, y = s.outputs[0], s.outputs[1]
    pl = math_node(nt, 'MULTIPLY', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', x, 0.5), 0.5), 5.0)
    ps = math_node(nt, 'FLOOR', pl); fs = math_node(nt, 'SUBTRACT', pl, ps)
    seam = ramp(nt, fs, [(0.0, G(1.0)), (0.05, G(0.0)), (0.95, G(0.0)), (1.0, G(1.0))])
    rs = math_node(nt, 'FRACT', math_node(nt, 'MULTIPLY', math_node(nt, 'SINE', math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', ps, 12.9898), 1.3)), 43758.5453))
    cv = nt.nodes.new('ShaderNodeCombineXYZ')
    nt.links.new(math_node(nt, 'MULTIPLY', fs, 8.0), cv.inputs['X']); nt.links.new(math_node(nt, 'MULTIPLY', ps, 6.1), cv.inputs['Y']); nt.links.new(math_node(nt, 'MULTIPLY', y, 1.3), cv.inputs['Z'])
    grain = noise(nt, 3.0, 5, 0.6, cv.outputs['Vector'], dist=0.5).outputs['Fac']
    tone = math_node(nt, 'ADD', math_node(nt, 'MULTIPLY', grain, 0.55), math_node(nt, 'MULTIPLY', rs, 0.45))
    if tint == 'green':
        lo_c, hi_c = C(0.10, 0.25, 0.06), C(0.32, 0.58, 0.16)
    elif tint == 'red':
        lo_c, hi_c = C(0.36, 0.05, 0.03), C(0.76, 0.15, 0.09)
    else:
        lo_c, hi_c = C(0.50, 0.31, 0.14), C(0.84, 0.60, 0.34)
    col = mix_rgb(nt, tone, lo_c, hi_c)
    col = mix_rgb(nt, math_node(nt, 'MULTIPLY', seam, 0.9), col, C(0.06, 0.035, 0.018))
    h = math_node(nt, 'ADD', math_node(nt, 'SUBTRACT', 0.7, math_node(nt, 'MULTIPLY', seam, 0.7)), math_node(nt, 'MULTIPLY', grain, 0.35))
    setp(b, nt, base=col, metal=0.0, rough=ramp(nt, tone, [(0.0, G(0.82)), (1.0, G(0.58))]), normal=bump(nt, h, 0.9, 0.03))
    return mat


def m_world_glow(name, base_rgb, emis_rgb, rough=0.22):
    mat = bpy.data.materials.new(name); nt, b, _ = nodes_of(mat)
    setp(b, nt, base=C(*base_rgb), metal=0.0, rough=rough, emis=C(*emis_rgb), emis_strength=1.0)
    return mat


def world_mats(kind):
    global HEAP_GEM_COLS
    HEAP_GEM_COLS = [C(0.80, 0.04, 0.10)[:3], C(0.08, 0.28, 0.95)[:3], C(0.05, 0.62, 0.22)[:3], C(0.55, 0.12, 0.80)[:3], C(1.0, 0.62, 0.05)[:3], C(0.72, 0.84, 0.95)[:3], C(0.05, 0.62, 0.70)[:3]]
    mats = {}
    if kind.startswith('barrel'):
        tint = 'green' if kind == 'barrel_poison' else ('red' if kind == 'barrel_explosive' else None)
        mats['wood'] = m_stave(20, tint=tint); mats['lid'] = m_lidwood(tint=tint)
        mats['hoop'] = m_steel('hoop', (0.14, 0.15, 0.18), (0.36, 0.38, 0.43)) if kind != 'barrel_explosive' else m_steel('hoop', (0.10, 0.10, 0.12), (0.28, 0.28, 0.32))
        if kind == 'barrel_explosive':
            mats['rivet'] = m_gold('rivet', (0.95, 0.56, 0.12))
            mats['glow'] = m_world_glow('glow', (1.0, 0.42, 0.06), (1.0, 0.52, 0.08), rough=0.25)
        elif kind == 'barrel_poison':
            mats['glow'] = m_world_glow('glow', (0.22, 0.95, 0.16), (0.28, 1.0, 0.18), rough=0.12)
    else:
        ebony = kind.startswith('chest_gold')
        mats['cwood'] = m_cwood(ebony=ebony)
        mats['trim'] = m_gold('trim', (1.0, 0.70, 0.14) if ebony else (0.95, 0.56, 0.08))
        mats['coin'] = m_coin(); mats['mound'] = m_mound(); mats['gem'] = m_gem_attr()
        mats['dark'] = m_simple('dark', (0.02, 0.02, 0.03), (0.07, 0.07, 0.09), (0.5, 0.8), 0.6)
    return mats


def add_closed_barrel(a, rnd, R, hgt, bulge, hoops, sides=20, rim=0.09, lid_depth=0.10, rivet_mat='hoop'):
    """Barrel standing on the origin: staves (wood shader reads cl), a recessed plank lid, chime rim, iron hoops with rivets."""
    def rr(t): return R * (1.0 + bulge * (1.0 - (2 * t - 1) ** 2))
    nz = 9
    rings = []
    for i in range(nz):
        t = i / (nz - 1)
        rings.append([a.v((rr(t) * math.cos(2 * math.pi * k / sides), rr(t) * math.sin(2 * math.pi * k / sides), hgt * t),
                          cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), t), ca=(0.5, 0, t)) for k in range(sides)])
    for lo, hi in zip(rings, rings[1:]):
        for k in range(sides):
            k2 = (k + 1) % sides
            a.f((lo[k], lo[k2], hi[k2], hi[k]), 'wood')
    rt = rr(1.0)
    top = [a.v(v.co, cl=tuple(v[a.cl]), ca=(0.5, 0, 1)) for v in rings[-1]]
    rin = rt - rim * R
    ring_in = [a.v((rin * math.cos(2 * math.pi * k / sides), rin * math.sin(2 * math.pi * k / sides), hgt), cl=(math.cos(2 * math.pi * k / sides), math.sin(2 * math.pi * k / sides), 1.0), ca=(0.5, 0, 1)) for k in range(sides)]
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((top[k], top[k2], ring_in[k2], ring_in[k]), 'wood')
    low = [a.v((v.co.x, v.co.y, hgt - lid_depth), cl=tuple(v[a.cl]), ca=(0.5, 0, 0.95)) for v in ring_in]
    for k in range(sides):
        k2 = (k + 1) % sides
        a.f((low[k2], low[k], ring_in[k], ring_in[k2]), 'wood')
    lidv = [a.v(v.co, cl=(v.co.x / rin, v.co.y / rin, 0), ca=(0.5, 1, 0)) for v in low]
    ctr = a.v((0, 0, hgt - lid_depth - 0.02), cl=(0, 0, 0), ca=(0.5, 1, 0))
    for k in range(sides): a.f((ctr, lidv[k], lidv[(k + 1) % sides]), 'lid')
    for t in hoops:
        bw = 0.10 if t in (hoops[0], hoops[-1]) else 0.06
        z0 = hgt * t - 0.5 * bw * hgt; z1 = z0 + bw * hgt
        rout = max(rr(max(0.0, z0 / hgt)), rr(min(1.0, z1 / hgt))) + 0.045 * R
        add_ring_band(a, (0, 0, 0), rout - 0.08 * R, rout, z0, z1, sides, 'hoop')
        for k in range(sides):
            ang = 2 * math.pi * (k + 0.5) / sides
            add_ball(a, (rout * math.cos(ang), rout * math.sin(ang), 0.5 * (z0 + z1)), 0.035 * R, rivet_mat, sub=1, squash=0.7)
    return rin


def build_world(kind):
    def make():
        global BAKE
        BAKE = HEAP_BAKE
        import random
        rnd = random.Random(7 + len(kind))
        mats = world_mats(kind)
        a = Acc(list(mats.values()))
        if kind.startswith('barrel'):
            rivet = 'rivet' if kind == 'barrel_explosive' else 'hoop'
            add_closed_barrel(a, rnd, 1.30, 2.72, 0.075, (0.07, 0.30, 0.70, 0.93), sides=20, rivet_mat=rivet)
            if kind == 'barrel_explosive':
                # Iron bung collar + glowing ember fuse plug on the recessed lid
                add_ring_band(a, (0, 0, 0), 0.14, 0.28, 2.60, 2.70, 12, 'hoop')
                add_ball(a, (0.0, 0.0, 2.74), 0.15, 'glow', sub=1, squash=0.8)
            elif kind == 'barrel_poison':
                # Corroded bung + oozing toxic emerald seepage ring on the recessed lid
                add_ring_band(a, (0, 0, 0), 0.16, 0.30, 2.60, 2.68, 12, 'hoop')
                add_ball(a, (0.0, 0.0, 2.66), 0.19, 'glow', sub=1, squash=0.35)
                for ang, rad in ((0.4, 0.42), (2.2, 0.52), (4.3, 0.45)):
                    add_ball(a, (rad * math.cos(ang), rad * math.sin(ang), 2.63), 0.14, 'glow', sub=1, squash=0.22)
        elif kind in ('chest_body', 'chest_gold_body'):
            W, D, HB, t = 3.04, 2.25, 1.43, 0.17
            wood = 'cwood'
            add_box(a, (0, t / 2, -HB / 2), (W, t, HB), wood, bevel=0.02)                      # back wall (game z = 0 side)
            add_box(a, (0, D - t / 2, -HB / 2), (W, t, HB), wood, bevel=0.02)                  # front wall
            for sx in (-1, 1): add_box(a, (sx * (W / 2 - t / 2), D / 2, -HB / 2), (t, D - 2 * t, HB), wood, bevel=0.02)
            add_box(a, (0, D / 2, -HB + 0.10), (W - 2 * t, D - 2 * t, 0.2), wood, bevel=0.0)    # floor
            # gold and gems filling the chest
            hf = coin_mound(a, rnd, 0.0, D / 2, -HB + 0.16, 1.28, 0.88, 1.20, 70, 0.17, p=1.6, q=0.9, gem_share=0.18, sides=8, skirt=0.0, edge_up=0.1, lump=0.05)
            # brass straps: corner posts, top and bottom rails, front plate with keyhole
            for sx in (-1, 1):
                for sy in (0, 1):
                    add_box(a, (sx * (W / 2 - 0.10), 0.10 + sy * (D - 0.20), -HB / 2), (0.22, 0.22, HB + 0.02), 'trim', bevel=0.035)
            for zc, hh in ((-0.13, 0.26), (-HB + 0.13, 0.26)):
                add_box(a, (0, 0.05, zc), (W + 0.04, 0.12, hh), 'trim', bevel=0.03); add_box(a, (0, D - 0.05, zc), (W + 0.04, 0.12, hh), 'trim', bevel=0.03)
                for sx in (-1, 1):
                    add_box(a, (sx * (W / 2 + 0.0), D / 2, zc), (0.12, D, hh), 'trim', bevel=0.03)
            add_box(a, (0, D + 0.02, -0.52), (0.62, 0.08, 0.72), 'trim', bevel=0.04)
            add_box(a, (0, D + 0.07, -0.58), (0.12, 0.05, 0.30), 'dark', bevel=0.015)
            add_ball(a, (0, D + 0.07, -0.40), 0.085, 'dark', sub=0)
            for zc in (-0.13, -HB + 0.13):
                for i in range(6):
                    xx = -W / 2 + 0.28 + i * (W - 0.56) / 5
                    add_ball(a, (xx, D + 0.075, zc), 0.05, 'trim', sub=0, squash=0.7)
                    add_ball(a, (xx, -0.025, zc), 0.05, 'trim', sub=0, squash=0.7)
            for sx in (-1, 1):
                for yy in (-0.115, D + 0.115):
                    for i in range(5): add_ball(a, (sx * (W / 2 - 0.10), yy, -0.30 - i * 0.26), 0.045, 'trim', sub=0, squash=0.7)
        elif kind in ('chest_lid', 'chest_gold_lid'):
            W, D = 3.04, 2.25
            add_lid_arc(a, -W / 2, W / 2, 0.0, D, 0.0, 0.55, 0.15, 'cwood', 'cwood', 0.5)
            # straps across the arch and rails along the lower edges
            mid, half = D / 2, D / 2
            def z_of(y): return 0.55 * max(0.0, 1.0 - ((y - mid) / half) ** 2) ** 0.55
            for xc, wd in ((-W / 2 + 0.11, 0.22), (W / 2 - 0.11, 0.22), (-0.78, 0.18), (0.78, 0.18)):
                n = 10
                ring = []
                for i in range(n + 1):
                    y = D * i / n; z = z_of(y) + 0.03
                    ring.append((a.v((xc - wd / 2, y, z), cl=(-1, i / n * 2 - 1, 0), ca=(0.5, 2, 0)), a.v((xc + wd / 2, y, z), cl=(1, i / n * 2 - 1, 0), ca=(0.5, 2, 0))))
                for (l0, r0), (l1, r1) in zip(ring, ring[1:]): a.f((l0, r0, r1, l1), 'trim')
            for yc in (0.06, D - 0.06):
                add_box(a, (0, yc, 0.07), (W + 0.04, 0.12, 0.16), 'trim', bevel=0.03)
            add_box(a, (0, D + 0.02, 0.05), (0.62, 0.07, 0.30), 'trim', bevel=0.03)
            for xc in (-W / 2 + 0.11, W / 2 - 0.11, -0.78, 0.78):
                for i in range(1, 5):
                    y = D * i / 5
                    add_ball(a, (xc, y, z_of(y) + 0.05), 0.045, 'trim', sub=0, squash=0.7)
        print(f'WORLD {kind}: {a.tri_count()} triangles', flush=True)
        return a.build(kind, 36)
    return make


RED, BLUE, YELLOW, GREEN, PINK = (0.95, 0.10, 0.06), (0.10, 0.36, 1.0), (1.0, 0.80, 0.08), (0.12, 0.85, 0.16), (1.0, 0.45, 0.75)
MODELS = {
    'key': build_key, 'keyring': build_keyring,
    'apple': build_apple, 'gapple': build_gapple, 'banana': build_banana, 'drumstick': build_drumstick, 'ham': build_ham,
    'steak': build_steak, 'pineapple': build_pineapple,
    'potion_red': build_potion(RED, 'round'), 'potion_blue': build_potion(BLUE, 'jewel'),
    'potion_yellow': build_potion(YELLOW, 'tall'), 'potion_green': build_potion(GREEN, 'flask'), 'potion_pink': build_potion(PINK, 'round'),
    'egg': build_egg,
    'gold': build_goldpile(False), 'gems': build_goldpile(True),
    'coin_gold': build_coin((0.96, 0.70, 0.16), 'gold'), 'coin_silver': build_coin((0.78, 0.80, 0.84), 'silver'),
    'coin_bronze': build_coin((0.75, 0.42, 0.20), 'bronze'),
    'hammer': build_hammer,
    'amulet_fire': build_amulet((1.0, 0.30, 0.05)), 'amulet_acid': build_amulet((0.20, 0.95, 0.15)), 'amulet_elec': build_amulet((0.25, 0.55, 1.0)),
    'hourglass': build_hourglass,
    'treas_gold': build_heap('gold'), 'treas_misc1': build_heap('misc1'), 'treas_misc2': build_heap('misc2'),
    'treas_misc3': build_heap('misc3'), 'treas_misc4': build_heap('misc4'),
    'barrel': build_world('barrel'), 'barrel_explosive': build_world('barrel_explosive'), 'barrel_poison': build_world('barrel_poison'),
    'chest_body': build_world('chest_body'), 'chest_lid': build_world('chest_lid'),
    'chest_gold_body': build_world('chest_gold_body'), 'chest_gold_lid': build_world('chest_gold_lid'),
}


# ------------------------------------------------------------------ bake + export

def unwrap(obj):
    for o in bpy.context.selected_objects: o.select_set(False)
    obj.select_set(True); bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=math.radians(55), island_margin=0.012)
    bpy.ops.uv.pack_islands(margin=0.008)
    bpy.ops.object.mode_set(mode='OBJECT')


def image(name, non_color):
    img = bpy.data.images.new(name, BAKE, BAKE, alpha=False, float_buffer=False)
    img.colorspace_settings.name = 'Non-Color' if non_color else 'sRGB'
    return img


def set_bake_target(obj, img):
    for slot in obj.material_slots:
        nt = slot.material.node_tree
        n = nt.nodes.get('bake_target') or nt.nodes.new('ShaderNodeTexImage')
        n.name = 'bake_target'; n.image = img
        for m in nt.nodes: m.select = False
        n.select = True; nt.nodes.active = n


def rewire_to_emission(obj, socket):
    """Bake a Principled input as emission: remember the links, connect the input's source to an Emission shader."""
    saved = []
    for slot in obj.material_slots:
        nt = slot.material.node_tree
        bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
        out = next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL')
        em = nt.nodes.new('ShaderNodeEmission'); em.inputs['Strength'].default_value = 1.0
        inp = bsdf.inputs[socket]
        if inp.is_linked:
            nt.links.new(inp.links[0].from_socket, em.inputs['Color'])
        else:
            v = inp.default_value
            em.inputs['Color'].default_value = (v, v, v, 1) if isinstance(v, float) else tuple(v)
        if socket == 'Emission Color':     # emission mask = colour luminance x strength, clamped
            st = bsdf.inputs['Emission Strength']
            mul = nt.nodes.new('ShaderNodeMix'); mul.data_type = 'RGBA'; mul.blend_type = 'MULTIPLY'; mul.inputs[0].default_value = 1.0
            if inp.is_linked: nt.links.new(inp.links[0].from_socket, mul.inputs[6])
            else: mul.inputs[6].default_value = tuple(inp.default_value)
            if st.is_linked:
                cv = nt.nodes.new('ShaderNodeCombineColor')
                for k in ('Red', 'Green', 'Blue'): nt.links.new(st.links[0].from_socket, cv.inputs[k])
                nt.links.new(cv.outputs['Color'], mul.inputs[7])
            else:
                mul.inputs[7].default_value = (st.default_value,) * 3 + (1,)
            nt.links.new(mul.outputs[2], em.inputs['Color'])
        old = out.inputs['Surface'].links[0].from_socket
        nt.links.new(em.outputs['Emission'], out.inputs['Surface'])
        saved.append((nt, old, out, em))
    return saved


def restore(saved):
    for nt, old, out, em in saved:
        nt.links.new(old, out.inputs['Surface']); nt.nodes.remove(em)


def bake_all(obj, d):
    sc = bpy.context.scene
    sc.render.bake.margin = 12
    sc.cycles.samples = 4
    for o in bpy.context.selected_objects: o.select_set(False)
    obj.select_set(True); bpy.context.view_layer.objects.active = obj
    out = {}
    img = image('albedo', False); set_bake_target(obj, img)
    saved = rewire_to_emission(obj, 'Base Color')          # metals bake black as DIFFUSE colour
    bpy.ops.object.bake(type='EMIT'); out['albedo'] = img
    restore(saved)
    img = image('rough', True); set_bake_target(obj, img)
    bpy.ops.object.bake(type='ROUGHNESS'); out['rough'] = img
    img = image('normal', True); set_bake_target(obj, img)
    sc.render.bake.normal_space = 'TANGENT'; sc.render.bake.normal_g = 'NEG_Y'    # DirectX: green = down the image
    bpy.ops.object.bake(type='NORMAL'); out['normal'] = img
    img = image('ao', True); set_bake_target(obj, img)
    sc.cycles.samples = 64
    bpy.ops.object.bake(type='AO'); out['ao'] = img
    sc.cycles.samples = 4
    for key, sock in (('metal', 'Metallic'), ('emis', 'Emission Color')):
        img = image(key, True); set_bake_target(obj, img)
        saved = rewire_to_emission(obj, sock)
        bpy.ops.object.bake(type='EMIT'); out[key] = img
        restore(saved)
    for k, img in out.items():
        img.filepath_raw = os.path.join(d, k + '.png'); img.file_format = 'PNG'; img.save()


def export_mesh(obj, path):
    dg = bpy.context.evaluated_depsgraph_get()
    ev = obj.evaluated_get(dg)
    me = ev.to_mesh()
    me.calc_loop_triangles()
    uv = me.uv_layers.active.data
    cn = me.corner_normals
    verts, index, remap = [], [], {}
    for tri in me.loop_triangles:
        ids = []
        for li in tri.loops:
            p = me.vertices[me.loops[li].vertex_index].co
            n = cn[li].vector
            t = uv[li].uv
            # Blender (x, y, z) Z up  ->  game object space (x, z up, y)
            key = (round(p.x, 6), round(p.y, 6), round(p.z, 6), round(n.x, 4), round(n.y, 4), round(n.z, 4), round(t.x, 6), round(t.y, 6))
            if key not in remap:
                remap[key] = len(verts)
                verts.append((p.x, p.z, p.y, n.x, n.z, n.y, t.x, 1.0 - t.y))
            ids.append(remap[key])
        index += [ids[0], ids[2], ids[1]]       # the axis swap mirrors: keep the front face counter-clockwise
    with open(path, 'wb') as f:
        f.write(b'GDLPMSH1' + struct.pack('<II', len(verts), len(index)))
        for v in verts: f.write(struct.pack('<8f', *v))
        f.write(struct.pack(f'<{len(index)}I', *index))
    ev.to_mesh_clear()
    return len(verts), len(index) // 3


def preview(obj, path):
    sc = bpy.context.scene
    sc.cycles.samples = 96
    sc.render.resolution_x = sc.render.resolution_y = 640
    world = bpy.data.worlds.new('w'); sc.world = world; world.use_nodes = True
    sky = world.node_tree.nodes.new('ShaderNodeTexSky')
    try: sky.sky_type = 'NISHITA'
    except Exception: pass
    bg = world.node_tree.nodes['Background']; bg.inputs['Strength'].default_value = 0.35
    world.node_tree.links.new(sky.outputs['Color'], bg.inputs['Color'])
    bpy.ops.object.light_add(type='AREA', location=(2.2, -2.5, 3.0)); L = bpy.context.active_object
    L.data.energy = 420; L.data.size = 1.5; L.rotation_euler = (math.radians(45), 0, math.radians(40))
    bpy.ops.object.light_add(type='POINT', location=(-2.5, 1.5, 1.0)); bpy.context.active_object.data.energy = 120
    bpy.ops.mesh.primitive_plane_add(size=12, location=(0, 0, -1.15))
    gm = bpy.data.materials.new('ground'); nt, b, _ = nodes_of(gm); setp(b, nt, base=(0.25, 0.22, 0.18, 1), rough=0.8)
    assign(bpy.context.active_object, gm)
    bpy.ops.object.camera_add(location=(2.6, -3.2, 2.4)); cam = bpy.context.active_object
    cam.data.lens = 55
    d = Vector((0, 0, -0.1)) - cam.location
    cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
    sc.camera = cam
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)


def views(obj, d):
    """Look-dev renders from several angles: front, three-quarter, side, back, and the game's steep camera from above."""
    preview(obj, os.path.join(d, 'views_0.png'))
    sc = bpy.context.scene; cam = sc.camera
    for L in bpy.data.lights: L.energy *= 0.45
    sc.world.node_tree.nodes['Background'].inputs['Strength'].default_value = 0.2
    sc.render.filepath = os.path.join(d, 'views_0.png'); bpy.ops.render.render(write_still=True)
    sc.render.resolution_x = sc.render.resolution_y = 512
    for k, (az, el, dist) in enumerate(((0, 8, 4.6), (35, 22, 4.6), (90, 10, 4.6), (180, 15, 4.6), (10, 62, 4.8)), 1):
        a, e = math.radians(az - 90), math.radians(el)
        cam.location = (dist * math.cos(e) * math.cos(a), dist * math.cos(e) * math.sin(a), -0.1 + dist * math.sin(e))
        dd = Vector((0, 0, -0.1)) - cam.location
        cam.rotation_euler = dd.to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = os.path.join(d, f'views_{k}.png')
        bpy.ops.render.render(write_still=True)


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, fn in MODELS.items():
        if WANT and name not in WANT: continue
        reset()
        obj = fn()
        unwrap(obj)
        d = os.path.join(OUT, name); os.makedirs(d, exist_ok=True)
        bake_all(obj, d)
        nv, nt = export_mesh(obj, os.path.join(d, 'mesh.bin'))
        print(f'PROP {name}: {nv} vertices, {nt} triangles', flush=True)
        if PREVIEW: preview(obj, os.path.join(d, 'preview.png'))
        if VIEWS:
            sc = bpy.context.scene
            sc.view_settings.view_transform = 'Standard'      # display values as the game shows them (no AgX wash-out)
            views(obj, d)


if __name__ == "__main__": main()
