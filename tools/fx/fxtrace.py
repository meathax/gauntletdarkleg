"""Offline per-frame draw trace from guest RAM images (read only).

Input: raw 8 MiB guest RAM images written by the auto-player's dump option (GDL_AUTOPLAY_DUMP /
GDL_AUTOPLAY_DUMP_AT, runtime/autoplay.cpp; one image per game frame at most) or gdl_port snapshots.
For every image it records
  * the four player records (G_PLAYERS 0x8021E3F0, stride 0x964; offsets from src/game/player_action.h):
    class, state, action, request, animation frame, rage, potions and their kinds, power / weapon / magic
    flags, the ten timed power slots, events;
  * every drawn scene object (the MBTraverseNodes walk of tools/scene_export/export_scene.py) with model
    directory, object name, the names of the textures its mesh draws (texture override applied as the
    renderer does), distance to each player and whether it hangs under a player's node;
  * particle systems (node type 12, texture record psys+0x84), world sprites (type 8) and polygon lists (type 6)
    with their texture names.
Texture / object names come from the objects.rom name directories (tools/fx/fxdisk.py).
Nothing is written to any game file; RAM images are deleted after tracing unless --keep is given.
"""
from __future__ import annotations

import argparse
import json
import math
import re
import struct
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fxdisk  # noqa: E402

SCENE_EXPORT = fxdisk.MAIN / "tools" / "scene_export"
sys.path.insert(0, str(SCENE_EXPORT))
import export_scene as es  # noqa: E402

G_FRAME, G_STATE, G_GAME_TIME, G_LEVEL = 0x8021CC18, 0x8021CC00, 0x8021CF58, 0x8021CBE8
G_PLAYERS, PSTRIDE = 0x8021E3F0, 0x964
CLASSES = ["war", "val", "wiz", "arc", "dwf", "kni", "sor", "jes", "min", "fal", "jac", "tig", "ogr", "uni", "med", "hye"]
# The player action-name table at 0x8012C848 (read from guest RAM), index = action id (+0x228).
ACTIONS = ("READY DEFEND1 DEFEND2 DEFENDR DEFENDLEFT DEFENDRIGHT DEFENDBACK DEFENDBACK SHOVE WALK1 WALK2 RUN1 RUN2 SHIELD_READY SHIELD_RUN PIVOTL PIVOTR PUSH PUSHED HITREACT DEATHGRABS DEATHGRAB DEATHGRABR ATTSTART ATTSLOW1 ATTSLOW1R ATTQUICK1 ATTQUICK2 ATTQUICK3 ATTQUICK2R ATTQUICK3R ATTQ3RIGHT ATTQ2RIGHT ATTQ3RIGHTR ATTQ2RIGHTR ATTQ3LEFT ATTQ2LEFT ATTQ3LEFTR ATTQ2LEFTR ATTQ2180 ATTQ3180 ATTQ2180R ATTQ3180R ATTQ2180L ATTQ3180L ATTQ2180LR ATTQ3180LR ATTSTEP1 ATTSTEP2 ATTSTEP3 ATTSTEP2R ATTSTEP3R ATTQ3TOSTEP1 ATTQ3TOSTEP1R ATTWALK2 ATTWALK2R ATTLOW1 ATTLOW2 ATTLOWR ATTLOWK ATTLOWKR ATTPWRALOW ATTPWRALOWR ATTPWRACLOSE ATTPWRACLOSER ATTPWRAMED ATTPWRAMEDR ATTPWRATHROW ATTPWRATHROWR ATTPWRB ATTPWRC COMBOACT1 COMBOACT2 COMBOACT3 THROW1S THROW2S THROW1 THROW2 THROW1R THROW2R SSHOT1 SSHOT2 SSHOTR ATTBREATHE ATTBREATHER ATTCHOP ATTCHOPR ATTFIREL ATTFIRELR ATTFIRER ATTFIRERR ATTACK1 MAGICS MAGICR THROWPOTIONS THROWPOTIONR STUN2 VICTORY START INIT DEATH PICK STUN1 WEBREACT HITREACT HITREACT FALLDOWN GETUP FALLFRNT GETUP2 FLYUP COMBOWAR1 COMBOWAR2 COMBOWAR3 COMBOVAL COMBOWIZ COMBOARC COMBODWF1 COMBODWF2 COMBODWF3 COMBOKNI COMBOSOR COMBOJES GRABBED").split()
ACTION_NAMES = {i: n for i, n in enumerate(ACTIONS)}
# Actions traced as moves (sections A-E of docs/SPECIAL_ATTACKS.md); consecutive ones form one move.
SPECIAL = set(range(0x14, 0x17)) | set(range(0x2F, 0x5B)) | set(range(0x5C, 0x60)) | set(range(0x6F, 0x7C))
# Directories whose draws are scenery, not effects (kept out of the per-move effect lists, still in the raw trace).
SCENERY = re.compile(r"^/(levels|maps|items/level|generators|monsters|font|select|worldsel)")


class Ram(es.Snap):
    def __init__(self, data: bytes):
        # a raw auto-player RAM image is exactly 8 MiB; a gdl_port snapshot has RAM at file offset 824
        self.r = data if len(data) == es.RAM_SIZE else data[es.RAM_OFFSET:es.RAM_OFFSET + es.RAM_SIZE]


def hero(s: Ram, i: int) -> dict:
    p = G_PLAYERS + i * PSTRIDE
    n = s.i32(p + 0x778)
    powers = []
    for k in range(10):
        # slot: +0 seconds left (negative = no time limit), +4 kind, +8 strength, +0xC flags (player_powers.c).
        # A slot is live while its seconds are non-zero; kind 9 and kind 5 shot slots have strength 0.
        amt, kind, t, fl = struct.unpack_from("<fifI", s.r, p + 0x108 + 16 * k - es.BASE)
        if amt != 0:
            powers.append([kind, round(t, 2), round(amt, 2), fl])
    return {"p": i, "class": s.i32(p + 8), "state": s.i32(p + 0xC8), "node": s.u32(p + 0xC),
            "action": s.i32(p + 0x228), "request": s.i32(p + 0x22C), "anim": round(s.f32(p + 0x78), 2),
            "rage": round(s.f32(p + 0x75C), 2), "health": round(s.f32(p + 0x758), 1),
            "potions": n, "potion_kinds": [s.u32(p + 0x77C + 4 * k) for k in range(max(0, min(n, 16)))],
            "power_flags": s.u32(p + 0xF4), "flags_f8": s.u32(p + 0xF8), "weapon": s.u32(p + 0xFC),
            "magic_flags": s.u16(p + 0x8F2), "action_class": s.i32(p + 0x87C), "events": s.u32(p + 0x88C),
            "powers": powers, "pos": [round(v, 2) for v in s.floats(p + 0x34, 3)]}


def subtree(s: Ram, node: int, limit: int = 4000) -> set:
    out, stack = set(), [s.u32(node + 0x1C)] if node and s.ok(node, 0x6C) else []
    while stack and len(out) < limit:
        n = stack.pop()
        while n and s.ok(n, 0x6C) and n not in out and len(out) < limit:
            out.add(n)
            c = s.u32(n + 0x1C)
            if c:
                stack.append(c)
            n = s.u32(n + 0x20)
    return out


class Tracer:
    def __init__(self, packs: fxdisk.Packs):
        self.packs = packs
        self.mesh_tex = {}

    def model_dir(self, s, m):
        return "/" + s.cstr(es.G_MODEL_NAMES + m * 0x30).strip("/").lower()

    def tex_name(self, s, tid):
        if tid is None or tid < 0 or (tid >> 16) >= max(s.i32(es.G_MODEL_COUNT), 0):
            return None
        d = self.model_dir(s, tid >> 16)
        texs = self.packs.names(d)[1]
        i = tid & 0xFFFF
        return d, (texs[i] if i < len(texs) and texs[i] else "#%d" % i)

    def record_tid(self, s, rec):
        for m in range(min(max(s.i32(es.G_MODEL_COUNT), 0), 0x700)):
            base, tbl = s.u32(es.G_MODEL_BASE + 4 * m), s.u32(es.G_MODEL_TEX + 4 * m)
            if not s.ok(base, 0x68):
                continue
            n = s.i32(base + 0x64)
            if n > 0 and tbl <= rec < tbl + n * 0x50 and (rec - tbl) % 0x50 == 0:
                return (m << 16) | ((rec - tbl) // 0x50)
        return None

    def object_textures(self, s, o):
        key = (o.objdef, o.lod, s.u32(o.objdef + 0xC + o.lod * 0x20 + 0x10) if s.ok(o.objdef, 0x8C) else 0)
        if key not in self.mesh_tex:
            g = es.decode_object(s, o, Counter())
            self.mesh_tex[key] = sorted({t[3] for t in g.tris if t[3] is not None}) if g else []
        tids = list(self.mesh_tex[key])
        if o.tex_override:
            tids = [o.tex_override if (o.tex_sel < -1 or (o.tex_sel >= 0 and (t & 0xFFFF) == o.tex_sel)) else t for t in tids]
            if not tids and o.tex_sel < -1:
                tids = [o.tex_override]
        return tids

    def frame(self, s: Ram) -> dict:
        view = es.read_view(s)
        heroes = [hero(s, i) for i in range(4)]
        hero_nodes = {}
        for h in heroes:
            if h["state"] > 0 and h["node"]:
                for n in subtree(s, h["node"]):
                    hero_nodes.setdefault(n, h["p"])
        objs, others, _ = es.walk_tree(s, view["view_matrix"], include_all=True)
        hero_pos = {h["p"]: h["pos"] for h in heroes if h["state"] > 0}
        cam = view["cam_matrix"]
        draws = []
        for o in objs:
            m = o.obj_id >> 16
            d = self.model_dir(s, m)
            if not o.vis & 0x10 and SCENERY.match(d):
                continue                      # culled scenery: not needed for effects
            onames = self.packs.names(d)[0]
            oi = o.obj_id & 0xFFFF
            texs = []
            for t in self.object_textures(s, o):
                n = self.tex_name(s, t)
                if n:
                    texs.append(n[1] if n[0] == d else "%s:%s" % (n[0], n[1]))
            world = es.xform(cam, o.mv[9:12])
            dist = {p: round(math.dist(world, q), 1) for p, q in hero_pos.items()}
            draws.append({"k": "obj", "dir": d, "obj": onames[oi] if oi < len(onames) and onames[oi] else "#%d" % oi,
                          "tex": texs, "owner": hero_nodes.get(o.node, -1), "dist": dist, "node": o.node, "pos": [round(v, 2) for v in world], "vis": 1 if o.vis & 0x10 else 0,
                          "transp": o.transparency})
        for n in others:
            t, pay = n["type"], n["payload"]
            tids = []
            if t == 12 and s.ok(pay, 0x90):
                tids = [self.record_tid(s, s.u32(pay + 0x84))]
            elif t == 8 and s.ok(pay, 0x28):
                tids = [s.u32(pay)]
            elif t == 6:
                h, k = s.u32(pay + 4) if s.ok(pay + 4) else 0, 0
                while h and s.ok(h, 0x24) and k < 64:
                    if not s.u8(h + 1):
                        tids.append(s.u32(h + 4))
                    h, k = s.u32(h + 0x1C), k + 1
            else:
                continue
            names = sorted({"%s:%s" % nm for nm in (self.tex_name(s, x) for x in tids if x is not None) if nm})
            if names:
                draws.append({"k": {12: "psys", 8: "sprite", 6: "poly"}[t], "tex": names,
                              "owner": hero_nodes.get(n["node"], -1), "node": n["node"]})
        return {"frame": s.u32(G_FRAME), "state": s.u32(G_STATE), "level": s.u32(G_LEVEL),
                "time": round(s.f32(G_GAME_TIME), 3), "heroes": [h for h in heroes if h["state"] > 0], "draws": draws}


def image_time(p: Path) -> float:
    m = re.match(r"t_([0-9.e+-]+)\.bin$", p.name)
    return float(m.group(1)) if m else -1.0


def trace_dir(dump_dir: Path, out: Path, keep=False, disk=fxdisk.DEFAULT_DISK, skip_time=None) -> int:
    tr = Tracer(fxdisk.Packs(disk))
    images = sorted((p for p in dump_dir.glob("t_*.bin")), key=image_time)
    if skip_time is not None:       # the identity-check image outside the windows is not part of the trace
        images = [p for p in images if abs(image_time(p) - skip_time) > 1e-6 or p.unlink()]
    seen, count = set(), 0
    with out.open("w", encoding="utf-8") as f:
        for p in images:
            s = Ram(p.read_bytes())
            fr = s.u32(G_FRAME)
            if fr not in seen:
                seen.add(fr)
                rec = tr.frame(s)
                rec["board_seconds"] = image_time(p)
                f.write(json.dumps(rec, separators=(",", ":")) + "\n")
                count += 1
            if not keep:
                p.unlink()
    return count


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("dumps", type=Path, help="directory of t_*.bin RAM images, or one image / snapshot")
    ap.add_argument("--out", type=Path, required=True, help="JSON-lines trace")
    ap.add_argument("--keep", action="store_true", help="keep the RAM images (default: delete after tracing)")
    ap.add_argument("--disk", type=Path, default=fxdisk.DEFAULT_DISK)
    a = ap.parse_args()
    if a.dumps.is_file():
        rec = Tracer(fxdisk.Packs(a.disk)).frame(Ram(a.dumps.read_bytes()))
        a.out.write_text(json.dumps(rec, indent=1), encoding="utf-8")
        print("1 frame")
    else:
        print(trace_dir(a.dumps, a.out, a.keep, a.disk), "frames")
