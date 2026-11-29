#!/usr/bin/env python3
"""Pack a scene written by tools/scene_export/export_scene.py into one binary
file for runtime/upscale/gdl_upscale_test.

usage: python -I tools/upscale/pack_scene.py SCENE_DIR OUT.bin

Format (little endian):
  8s  magic "GDLUPSC1"
  4I  nTex nVert nDraw nGroup
  14f camera right[3] up[3] fwd[3] eye[3] hfov near
  i   smokeTex (texture index used for the synthetic smoke plume, -1 = none)
  per texture: 3I w h cls (0 opaque, 1 alpha-tested, 2 blended) + w*h*4 RGBA8
  per vertex : 3f pos, 2f uv (v already in D3D convention), 4B rgba
  per draw   : 4I firstVertex vertexCount texture group
  per group  : 3f centre, I kind (0 static, 1 player, 2 spinning item, 3 sprite)
Requires Pillow.
"""
import json, os, struct, sys
from PIL import Image


def classify(im):
    h = im.getchannel("A").histogram()
    a0, mid, a255 = h[0], sum(h[1:255]), h[255]
    total = a0 + mid + a255
    if a0 == 0 and mid == 0:
        return 0
    if a255 == 0 or a0 == 0:
        return 2
    return 1 if mid < 0.35 * total else 2


def main():
    src, out = sys.argv[1], sys.argv[2]
    j = json.load(open(os.path.join(src, "scene.json")))
    nodes = {("node_%08X" % int(n["node"], 16)): n for n in j["nodes"]}
    mtl_tex = {}
    cur = None
    for line in open(os.path.join(src, "scene.mtl")):
        p = line.split()
        if not p:
            continue
        if p[0] == "newmtl":
            cur = p[1]
        elif p[0] == "map_Kd":
            mtl_tex[cur] = p[1]
    tex_index, textures = {}, []

    def tex_for(m):
        f = mtl_tex[m]
        if f not in tex_index:
            im = Image.open(os.path.join(src, f)).convert("RGBA")
            tex_index[f] = len(textures)
            textures.append((f, im, classify(im)))
        return tex_index[f]

    pos, uvs, verts, draws, groups = [], [], [], [], []
    group_of = {}
    player_group = None
    cur_obj, cur_mat = None, None
    run = None  # [first, count, tex, group]
    sums = {}
    for line in open(os.path.join(src, "scene.obj")):
        p = line.split()
        if not p:
            continue
        if p[0] == "v":
            c = [float(x) for x in p[4:7]] if len(p) >= 7 else [1.0, 1.0, 1.0]
            pos.append(([float(x) for x in p[1:4]], c))
        elif p[0] == "vt":
            uvs.append((float(p[1]), 1.0 - float(p[2])))
        elif p[0] == "o":
            cur_obj = p[1]
            run = None
        elif p[0] == "usemtl":
            cur_mat = p[1]
            run = None
        elif p[0] == "f":
            n = nodes.get(cur_obj)
            md = n["model_dir"] if n else "levels"
            if md.startswith("levels"):
                key, kind = "static", 0
            elif md.startswith("players"):
                key, kind = "player", 1
            elif n["triangles"] <= 2:
                key, kind = cur_obj, 3
            else:
                key, kind = cur_obj, 2
            if key not in group_of:
                group_of[key] = len(groups)
                groups.append([0.0, 0.0, 0.0, kind])
                sums[group_of[key]] = [0.0, 0.0, 0.0, 0]
            g = group_of[key]
            if run is None:
                run = [len(verts), 0, tex_for(cur_mat), g]
                draws.append(run)
            idx = [q.split("/") for q in p[1:]]
            for k in range(1, len(idx) - 1):
                for q in (idx[0], idx[k], idx[k + 1]):
                    pp, cc = pos[int(q[0]) - 1]
                    uv = uvs[int(q[1]) - 1] if len(q) > 1 and q[1] else (0.0, 0.0)
                    verts.append((pp, uv, cc))
                    s = sums[g]
                    s[0] += pp[0]; s[1] += pp[1]; s[2] += pp[2]; s[3] += 1
                run[1] += 3
    for g, s in sums.items():
        if s[3]:
            groups[g][0:3] = [s[0] / s[3], s[1] / s[3], s[2] / s[3]]
    smoke = -1
    for f in ("textures/tex_15_260.png", "textures/tex_15_261.png"):
        if os.path.exists(os.path.join(src, f)):
            if f not in tex_index:
                im = Image.open(os.path.join(src, f)).convert("RGBA")
                tex_index[f] = len(textures)
                textures.append((f, im, 2))
            smoke = tex_index[f]
            break
    cam = j["view"]["cam_matrix"]
    with open(out, "wb") as o:
        o.write(b"GDLUPSC1")
        o.write(struct.pack("<4I", len(textures), len(verts), len(draws), len(groups)))
        o.write(struct.pack("<14f", *cam[0:12], j["view"]["hfov"], j["view"]["near"]))
        o.write(struct.pack("<i", smoke))
        for f, im, cls in textures:
            o.write(struct.pack("<3I", im.width, im.height, cls))
            o.write(im.tobytes())
        for pp, uv, cc in verts:
            o.write(struct.pack("<5f4B", pp[0], pp[1], pp[2], uv[0], uv[1],
                                *[max(0, min(255, int(round(x * 255)))) for x in cc], 255))
        for d in draws:
            o.write(struct.pack("<4I", *d))
        for g in groups:
            o.write(struct.pack("<3fI", *g))
    cls_names = ["opaque", "alpha-tested", "blended"]
    count = [0, 0, 0]
    tri = [0, 0, 0]
    for d in draws:
        c = textures[d[2]][2]
        count[c] += 1
        tri[c] += d[1] // 3
    print("textures %d, vertices %d, draws %d, groups %d, smoke texture %d" %
          (len(textures), len(verts), len(draws), len(groups), smoke))
    for c in range(3):
        print("  %-12s draws %4d triangles %5d textures %s" % (
            cls_names[c], count[c], tri[c],
            " ".join(os.path.basename(t[0])[4:-4] for t in textures if t[2] == c)))
    print("  groups by kind:", [sum(1 for g in groups if g[3] == k) for k in range(4)])


if __name__ == "__main__":
    main()
