"""Turns a generated model (GLB with one base-colour texture, e.g. from TRELLIS) into the raw bake of a pickup model.

    blender -b --factory-startup -P tools/props3d/trellis_post.py -- IN.glb OUT_DIR/<name> [--tris N] [--rot X,Y,Z] [--preview]
    python tools/props3d/prop_recipes.py OUT_DIR/<name> RECIPE[:key=value,...]

Steps here: import, join, clean (merge by distance, drop loose bits smaller than 2 % of the model), turn upright (--rot
degrees, Blender axes; the model turns about Z and shows its XZ outline), decimate to --tris (default 6000), unwrap, bake
from the full-resolution mesh onto the decimated one: base colour (raw.png, levels lifted), tangent normal (DirectX),
ambient occlusion, edge / cavity (curv.png: 0.5 flat, brighter on outward edges) and the texel's place in the model
(pos.png: x across, y up, z depth, each 0..1 of the bounds; the recipes use it to tell a stopper from a flask). The
generator gives colour only: prop_recipes.py then paints albedo / roughness / metallic / emission per item (plain
Python, so a recipe can be tuned without baking again). Output layout = make_props.py's, so pack_props.py packs both.
"""
import bpy, bmesh, math, os, struct, sys
import numpy as np

ARGS = sys.argv[sys.argv.index('--') + 1:]
SRC, OUT = ARGS[0], os.path.abspath(ARGS[1])


def opt(name, default):
    return ARGS[ARGS.index(name) + 1] if name in ARGS else default


TRIS = int(opt('--tris', 6000))
ROT = [math.radians(float(v)) for v in opt('--rot', '0,0,0').split(',')]
BAKE = 1024


def hsv(rgb):
    mx, mn = rgb.max(-1), rgb.min(-1)
    d = mx - mn
    h = np.zeros_like(mx)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    m = d > 1e-6
    hr = ((g - b) / np.where(m, d, 1)) % 6; hg = (b - r) / np.where(m, d, 1) + 2; hb = (r - g) / np.where(m, d, 1) + 4
    h = np.where(mx == r, hr, np.where(mx == g, hg, hb)) / 6.0
    h = np.where(m, h, 0.0)
    return h, np.where(mx > 1e-6, d / np.maximum(mx, 1e-6), 0.0), mx


def smooth(lo, hi, x):
    t = np.clip((x - lo) / max(hi - lo, 1e-6), 0, 1)
    return t * t * (3 - 2 * t)


def select_only(o):
    for x in bpy.context.view_layer.objects: x.select_set(False)
    o.select_set(True); bpy.context.view_layer.objects.active = o


def image(name, non_color):
    img = bpy.data.images.new(name, BAKE, BAKE, alpha=False, float_buffer=False)
    img.colorspace_settings.name = 'Non-Color' if non_color else 'sRGB'
    return img


def pixels(img):
    a = np.empty(BAKE * BAKE * 4, np.float32); img.pixels.foreach_get(a)
    return a.reshape(BAKE, BAKE, 4)


def save(arr, path, non_color):
    img = image('out', non_color)
    a = np.ones((BAKE, BAKE, 4), np.float32)
    if arr.ndim == 2: a[..., :3] = arr[..., None]
    else: a[..., :3] = arr[..., :3]
    img.pixels.foreach_set(a.ravel()); img.filepath_raw = path; img.file_format = 'PNG'; img.save()
    bpy.data.images.remove(img)


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'; sc.cycles.device = 'GPU'
    try:
        prefs = bpy.context.preferences.addons['cycles'].preferences
        prefs.compute_device_type = 'OPTIX'; prefs.get_devices()
        for d in prefs.devices: d.use = True
    except Exception:
        sc.cycles.device = 'CPU'
    bpy.ops.import_scene.gltf(filepath=SRC)
    meshes = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    select_only(meshes[0])
    for o in meshes: o.select_set(True)
    if len(meshes) > 1: bpy.ops.object.join()
    hi = bpy.context.view_layer.objects.active
    hi.parent = None if hi.parent is None else hi.parent
    bpy.ops.object.parent_clear(type='CLEAR_KEEP_TRANSFORM')
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    hi.rotation_mode = 'XYZ'                                # glTF objects come in with quaternion rotation
    hi.rotation_euler = ROT
    bpy.ops.object.transform_apply(rotation=True)
    for o in list(bpy.context.scene.objects):
        if o != hi: bpy.data.objects.remove(o)
    # clean: weld, drop small loose islands
    bm = bmesh.new(); bm.from_mesh(hi.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    seen, islands = set(), []
    for v in bm.verts:
        if v in seen: continue
        stack, isl = [v], []
        seen.add(v)
        while stack:
            x = stack.pop(); isl.append(x)
            for e in x.link_edges:
                y = e.other_vert(x)
                if y not in seen: seen.add(y); stack.append(y)
        islands.append(isl)
    total = len(bm.verts)
    junk = [v for isl in islands if len(isl) < 0.02 * total for v in isl]
    bmesh.ops.delete(bm, geom=junk, context='VERTS')
    bm.to_mesh(hi.data); bm.free()
    print(f'POST source: {len(hi.data.polygons)} faces, {len(islands)} islands, {len(junk)} loose vertices dropped', flush=True)
    select_only(hi); bpy.ops.object.shade_smooth()
    # low: decimated copy with its own UVs
    lo = hi.copy(); lo.data = hi.data.copy(); bpy.context.collection.objects.link(lo); lo.name = 'low'
    select_only(lo)
    tri = sum(len(p.vertices) - 2 for p in lo.data.polygons)
    if tri > TRIS:
        m = lo.modifiers.new('dec', 'DECIMATE'); m.ratio = TRIS / tri
        bpy.ops.object.modifier_apply(modifier='dec')
    while lo.data.uv_layers: lo.data.uv_layers.remove(lo.data.uv_layers[0])
    bpy.ops.object.mode_set(mode='EDIT'); bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=math.radians(60), island_margin=0.01)
    bpy.ops.uv.pack_islands(margin=0.006)
    bpy.ops.object.mode_set(mode='OBJECT')
    try: bpy.ops.object.shade_auto_smooth(angle=math.radians(50))
    except Exception: bpy.ops.object.shade_smooth()
    lo.data.materials.clear()
    mat = bpy.data.materials.new('bake'); mat.use_nodes = True
    tex = mat.node_tree.nodes.new('ShaderNodeTexImage'); mat.node_tree.nodes.active = tex
    lo.data.materials.append(mat)
    # high: emit its base colour so the bake carries display colours (metals bake black as diffuse)
    for slot in hi.material_slots:
        nt = slot.material.node_tree
        bsdf = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED'); outn = next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL')
        em = nt.nodes.new('ShaderNodeEmission')
        inp = bsdf.inputs['Base Color']
        if inp.is_linked: nt.links.new(inp.links[0].from_socket, em.inputs['Color'])
        else: em.inputs['Color'].default_value = tuple(inp.default_value)
        slot.material['_bsdf'] = bsdf.name; slot.material['_em'] = em.name
        nt.links.new(em.outputs['Emission'], outn.inputs['Surface'])
    ext = max(hi.dimensions)
    sc.render.bake.use_selected_to_active = True
    sc.render.bake.cage_extrusion = 0.03 * ext; sc.render.bake.max_ray_distance = 0.08 * ext
    sc.render.bake.margin = 12
    for x in bpy.context.view_layer.objects: x.select_set(False)
    hi.select_set(True); lo.select_set(True); bpy.context.view_layer.objects.active = lo
    sc.cycles.samples = 4
    img_a = image('albedo', False); tex.image = img_a
    bpy.ops.object.bake(type='EMIT')
    for slot in hi.material_slots:                          # back to the surface shader for the normal bake
        nt = slot.material.node_tree
        outn = next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL')
        nt.links.new(nt.nodes[slot.material['_bsdf']].outputs['BSDF'], outn.inputs['Surface'])
    img_n = image('normal', True); tex.image = img_n
    sc.render.bake.normal_space = 'TANGENT'; sc.render.bake.normal_g = 'NEG_Y'
    bpy.ops.object.bake(type='NORMAL')
    sc.render.bake.use_selected_to_active = False
    select_only(lo); hi.hide_render = True
    sc.cycles.samples = 64
    img_o = image('ao', True); tex.image = img_o
    bpy.ops.object.bake(type='AO')
    # edge / cavity from the full mesh (pointiness), and each texel's place in the decimated model
    hi.hide_render = False
    for slot in hi.material_slots:
        nt = slot.material.node_tree
        outn = next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL'); em = nt.nodes[slot.material['_em']]
        geo = nt.nodes.new('ShaderNodeNewGeometry')
        for l in list(em.inputs['Color'].links): nt.links.remove(l)
        nt.links.new(geo.outputs['Pointiness'], em.inputs['Color'])
        nt.links.new(em.outputs['Emission'], outn.inputs['Surface'])
    sc.render.bake.use_selected_to_active = True
    for x in bpy.context.view_layer.objects: x.select_set(False)
    hi.select_set(True); lo.select_set(True); bpy.context.view_layer.objects.active = lo
    sc.cycles.samples = 4
    img_c = image('curv', True); tex.image = img_c
    bpy.ops.object.bake(type='EMIT')
    sc.render.bake.use_selected_to_active = False
    select_only(lo); hi.hide_render = True
    from mathutils import Vector
    bb = [Vector(c) for c in lo.bound_box]
    mn = Vector((min(c.x for c in bb), min(c.y for c in bb), min(c.z for c in bb)))
    mx = Vector((max(c.x for c in bb), max(c.y for c in bb), max(c.z for c in bb)))
    nt = mat.node_tree
    geo = nt.nodes.new('ShaderNodeNewGeometry'); mp = nt.nodes.new('ShaderNodeMapping'); em = nt.nodes.new('ShaderNodeEmission')
    sz = [max(mx[i] - mn[i], 1e-6) for i in range(3)]
    mp.vector_type = 'POINT'
    mp.inputs['Scale'].default_value = (1 / sz[0], 1 / sz[1], 1 / sz[2])
    mp.inputs['Location'].default_value = (-mn[0] / sz[0], -mn[1] / sz[1], -mn[2] / sz[2])
    nt.links.new(geo.outputs['Position'], mp.inputs['Vector']); nt.links.new(mp.outputs['Vector'], em.inputs['Color'])
    outm = next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL'); bs = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
    nt.links.new(em.outputs['Emission'], outm.inputs['Surface'])
    img_p = image('pos', True); tex.image = img_p; nt.nodes.active = tex
    bpy.ops.object.bake(type='EMIT')
    nt.links.new(bs.outputs['BSDF'], outm.inputs['Surface'])
    os.makedirs(OUT, exist_ok=True)
    pp = pixels(img_p)[..., :3]
    save(np.stack([pp[..., 0], pp[..., 2], pp[..., 1]], -1), os.path.join(OUT, 'pos.png'), True)      # x, up, depth
    save(pixels(img_c)[..., 0], os.path.join(OUT, 'curv.png'), True)
    alb = pixels(img_a)[..., :3].copy()                     # a byte sRGB image: .pixels holds the stored (display) values
    ao = pixels(img_o)[..., 0]
    # levels: the generator's texture is dark (lighting baked down); stretch so the brightest 2 % reach 0.92, then a
    # gamma that puts the median value at 0.55, hue kept (same factor on the three channels). Texels outside the islands are black: ignored.
    v = alb.max(-1); used = v > 0.03
    k = min(2.6, 0.92 / max(float(np.percentile(v[used], 98)), 1e-3))
    alb = np.clip(alb * k, 0, 1)
    v = np.maximum(alb.max(-1, keepdims=True), 1e-4)
    med = float(np.median(v[used[..., None]])) if used.any() else 0.5
    g = float(np.clip(math.log(0.55) / math.log(min(max(med, 0.02), 0.98)), 0.45, 1.0))    # median value -> 0.55
    alb = alb * (np.power(v, g) / v)
    print(f'POST levels: gain {k:.2f}, median {med:.2f}, gamma {g:.2f}', flush=True)
    save(np.clip(alb, 0, 1), os.path.join(OUT, 'raw.png'), False)
    save(pixels(img_n), os.path.join(OUT, 'normal.png'), True)
    save(ao, os.path.join(OUT, 'ao.png'), True)
    # mesh.bin (same layout as make_props.py)
    me = lo.data; me.calc_loop_triangles()
    uv = me.uv_layers.active.data; cn = me.corner_normals
    verts, index, remap = [], [], {}
    for t in me.loop_triangles:
        ids = []
        for li in t.loops:
            p = me.vertices[me.loops[li].vertex_index].co; n = cn[li].vector; c = uv[li].uv
            key = (round(p.x, 6), round(p.y, 6), round(p.z, 6), round(n.x, 4), round(n.y, 4), round(n.z, 4), round(c.x, 6), round(c.y, 6))
            if key not in remap:
                remap[key] = len(verts); verts.append((p.x, p.z, p.y, n.x, n.z, n.y, c.x, 1.0 - c.y))
            ids.append(remap[key])
        index += [ids[0], ids[2], ids[1]]
    with open(os.path.join(OUT, 'mesh.bin'), 'wb') as f:
        f.write(b'GDLPMSH1' + struct.pack('<II', len(verts), len(index)))
        for v in verts: f.write(struct.pack('<8f', *v))
        f.write(struct.pack(f'<{len(index)}I', *index))
    print(f'POST {os.path.basename(OUT)}: {len(verts)} vertices, {len(index) // 3} triangles, size {tuple(round(d, 3) for d in lo.dimensions)}', flush=True)
    if '--preview' in ARGS:                                  # the model as the game first shows it: seen from -Y (front), Z up
        tex.image = bpy.data.images.load(os.path.join(OUT, 'raw.png'))
        nt.links.new(tex.outputs['Color'], bs.inputs['Base Color'])
        bs.inputs['Roughness'].default_value = 0.6
        bpy.data.objects.remove(hi)
        world = bpy.data.worlds.new('w'); sc.world = world; world.use_nodes = True
        world.node_tree.nodes['Background'].inputs['Color'].default_value = (0.5, 0.5, 0.55, 1)
        world.node_tree.nodes['Background'].inputs['Strength'].default_value = 1.2
        d = max(lo.dimensions)
        c = sum((Vector(b) for b in lo.bound_box), Vector()) / 8
        for i, (x, y) in enumerate(((0, -3.2), (3.2, 0))):
            bpy.ops.object.camera_add(location=(c.x + x * d, c.y + y * d, c.z + 0.6 * d)); cam = bpy.context.active_object
            cam.rotation_euler = (c - cam.location).to_track_quat('-Z', 'Y').to_euler(); cam.data.lens = 60
            sc.camera = cam; sc.cycles.samples = 16; sc.render.resolution_x = sc.render.resolution_y = 256
            sc.view_settings.view_transform = 'Standard'
            sc.render.filepath = os.path.join(OUT, f'preview{i}.png'); bpy.ops.render.render(write_still=True)

main()
