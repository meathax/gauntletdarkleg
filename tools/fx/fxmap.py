"""Build assets/fx/effect_map.json from traced moves (moves.json files) plus the disk's name directories.

  python -I tools/fx/fxmap.py build/agent_X/perf build/agent_X/perf2 --out assets/fx/effect_map.json \
      --evidence build/agent_X/effect_evidence.json

Schema (agreed with the core agent, version 1):
  {"version":1,"entries":[{"match":"exact|prefix|regex","name":..., "dir":"<disk dir glob>", "category":...,
   "element":..., "class":-1..7, "tier":..., "part":..., "weight":0..4, "actions":["0x46"], "flags":[...], "notes":...}]}
Names are object names (objects.rom object-name directory, 15 characters, as tools/fx/fxdisk.py reads them)
or texture names (texture-name directory). Entries seen in a trace carry the action ids / flags / frame timing
that drew them; the remaining names of the effect sets are classified from their names only (notes say so).
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fxdisk  # noqa: E402
import fxtrace  # noqa: E402

BASE = ["war", "val", "wiz", "arc", "dwf", "kni", "sor", "jes"]
CLASS_ELEMENT = ["fire", "holy", "arcane", "nature", "earth", "steel", "venom", "cartoon"]
WEIGHT = {"aura": 0, "pickup": 0, "shield": 0, "active": 0, "trail": 1, "shot": 1, "A": 2, "A_throw": 2,
          "B": 3, "setup": 3, "thrown": 3, "area": 3, "C": 4, "final": 4, "impact": 1, "none": 0}


def action_class(a):
    """(category, tier) of a player action id (docs/SPECIAL_ATTACKS.md)."""
    if a in (0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42):
        return "turbo", "A"
    if a in (0x43, 0x44):
        return "turbo", "A_throw"
    if a == 0x45:
        return "turbo", "B"
    if a == 0x46:
        return "turbo", "C"
    if a in (0x47, 0x48, 0x49):
        return "combo", "setup"
    if a in (0x71, 0x77):
        return "combo", "final"
    if 0x6F <= a <= 0x7A:
        return "combo", "thrown"
    if a in (0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A):
        return "shot", "A"     # weapon specials: W2 (plan section 4D)
    if 0x4A <= a <= 0x4F:
        return "shot", "shot"
    if a in (0x5C, 0x5D):
        return "magic", "area"
    if a in (0x5E, 0x5F):
        return "magic", "shot"
    return None


def name_rules(name, d):
    """Classification from the name alone: (category, element, tier, part) or None."""
    n = name.upper()
    cls_dir = re.match(r"/players/(\w+)/sfx", d)
    if re.match(r"BLOOD(HIT|DIE)", n) or n.startswith(("SPARKS", "HITCOL", "EXPSMALL", "EXPLOSION", "EXPRING")):
        return "impact", "neutral", "impact", "hit"
    if n.startswith("FIREHIT"):
        return "impact", "fire", "impact", "fire_hit"
    if n.startswith("NULLFX") or n == "AAANULLOBJ":
        return "impact", "neutral", "none", "null_carrier"
    if n.startswith("MAGICFX"):
        return "magic", "neutral", "area", "cast_flash"
    if n.startswith("BLOCKFX"):
        return "impact", "steel", "impact", "block"
    m = re.match(r"(FIRE|ACID|LIGHT|ELEC)DIE|HITDIE|DEATH(FIRE|ACID|ELEC|LIGHT|MAGIC|BLOOD)|DTH_", n)
    if m:
        el = {"FIRE": "fire", "ACID": "acid", "LIGHT": "light", "ELEC": "electric"}.get(m.group(1) or m.group(2) or "", "neutral")
        return "death", el, "impact", "death"
    if n.startswith("COMBO_SPH"):
        return "combo", "neutral", "setup", "sphere"
    m = re.match(r"COMBO_(YEL|BLU|RED|GRN)", n)
    if m:
        return "combo", "neutral", "setup", "card_" + m.group(1).lower()
    if n.startswith("FXCOMBO"):
        return "combo", "neutral", "setup", "card_tex"
    if n.startswith("MP_LIGHTREVOLVE"):
        return "magic", "light", "area", "orbit"
    m = re.match(r"MS_(FIRE|ELEC|LIGHT|ACID)", n)
    if m:
        return "magic", {"FIRE": "fire", "ELEC": "electric", "LIGHT": "light", "ACID": "acid"}[m.group(1)], "shield", "magic_shield"
    m = re.match(r"POT_(RED|BLU|YEL|GRE)_TW", n)
    if m:
        return "magic", {"RED": "fire", "BLU": "electric", "YEL": "light", "GRE": "acid"}[m.group(1)], "shot", "potion_shot"
    m = re.match(r"POT_(FIRE|ACID|LIGHT)(_EFX|_FX)?$|POT_ARC|FIRE_POTION|MAGIC_FX|MAGICFX", n)
    if m:
        el = {"FIRE": "fire", "ACID": "acid", "LIGHT": "light"}.get(m.group(1) or "", "arcane")
        return "magic", el, "area", "potion_fx"
    if re.match(r"(FIRE|ELEC|ACID)BREATHE|BOSS_BREATHE|HEAD_BREATHE", n):
        el = "fire" if n.startswith(("FIRE", "BOSS", "HEAD_BREATHEF")) else "electric" if "ELEC" in n or n.startswith("HEAD_BREATHEE") else "acid"
        return "shot", el, "A", "breath"
    if n.startswith("BOSSG_ELEC"):
        return "shot", "electric", "A", "boss_gauntlet"
    if n.startswith("BOSSG_ACID"):
        return "shot", "acid", "A", "boss_gauntlet"
    if n.startswith(("SUPERARROW", "SUPERXBOW", "SUPER_ARC")):
        return "shot", "nature", "A", "super_shot"
    if n.startswith("HAMMER_HD"):
        return "shot", "earth", "A", "hammer"
    if n.startswith(("WEP_STREAK", "STREAK")):
        return "shot", "neutral", "trail", "streak"
    if n.startswith("PHOENIX"):
        return "power", "fire", "active" if "ICON" not in n else "pickup", "phoenix"
    if n.startswith(("FW_SHLD", "L_SHLD", "RF_SHLD", "SHLD_ACTIVE")):
        el = "fire" if n.startswith("FW") else "electric" if n.startswith("L_") else "steel"
        return "power", el, "pickup" if "ICON" in n else "shield", "shield"
    if n.startswith(("CHROMEGOLD", "CHROMESILVER")):
        return "power", "steel", "active", "invulnerable"
    if n.startswith(("TURBO_GLOW", "TRBO", "TURBOPUP")):
        return "power", "neutral", "aura" if "GLOW" in n else "pickup", "turbo"
    if n.startswith("LEVELUP_"):
        return "power", "light", "active", "level_up"
    if n.startswith("GENDEST") or n.startswith("GEN_DEST"):
        return "impact", "fire", "impact", "generator_destroyed"
    if n.startswith("POISON"):
        return "impact", "acid", "impact", "poison_gas"
    if d.startswith(("/powerups", "/static", "/shop")):
        return "power", "neutral", "pickup", "pickup"
    if cls_dir:
        c = cls_dir.group(1)
        el = CLASS_ELEMENT[BASE.index(c)] if c in BASE else "neutral"
        if n.startswith("WEAP_HOLD"):
            return "shot", el, "aura", "held_glow"
        if n.startswith("WEAP_THROW"):
            return "shot", el, "trail", "throw_glow"
        if "THROW" in n or n.startswith("AXE_MIN") or n.startswith(("BOM_", "BOW_", "HAM_", "SWD_", "STF_")):
            return "shot", el, "shot", "thrown_weapon"
        if n.startswith("FAMILIAR"):
            return "power", el, "active" if "SPIT" not in n else "shot", "familiar"
        if re.match(r"\w{3}_(COMBO3|COMBO\dP)", n) and c in ("war", "dwf"):
            return "combo", el, "final", "class_prop"
        if "COMBO" in n:
            return "combo", el, "thrown", "class_prop"
        if re.search(r"_(POWERA|PWRA|TA1)", n):
            return "turbo", el, "A", "prop"
        if re.search(r"_(POWERB|PWRB|TA2)", n):
            return "turbo", el, "B", "prop"
        if re.search(r"_(POWERC|PWRC|TA3)", n):
            return "turbo", el, "C", "prop"
        if n.startswith(("PIXIE", "WIZ_HEAD", "DEM_FBALL", "FIRE_AXE")):
            return "power", el, "active", "familiar"
        if re.match(r"(YEL|BLU|RED|GRE)(_HANDGLOW|WEAP)", n):
            return "shot", el, "aura", "weapon_glow"
    return None


def family(name):
    """Prefix for flip-book / numbered families: NAME#03, NAME#3, NAMEF329 -> prefix match."""
    if name.startswith("#"):
        return name, "exact"          # unnamed object: "#<object index>" in its directory
    m = re.match(r"^(.*?)(#\d+|F\d{3})$", name)
    return (m.group(1) + m.group(2)[0], "prefix") if m else (name, "exact")


def dir_glob(d):
    m = re.match(r"/players/(\w+)/sfx\w+", d)
    if m:
        return f"/players/{m.group(1)}/sfx*"
    m = re.match(r"/players/(\w+)/(yel|blu|red|gre)\d*$", d)
    if m:
        return f"/players/{m.group(1)}/*"     # body models (colour + level tier): WEAP_HOLD lives there
    if d.startswith("/powerups"):
        return "/powerups*"
    return d


def collect(paths):
    """Evidence per (dir glob, match name): actions, classes, slots, frame ranges."""
    ev = defaultdict(lambda: {"actions": set(), "move_classes": set(), "slots": set(), "first": [], "last": [], "len": [],
                              "flags": set(), "tex": set(), "owned": 0, "moves": 0, "dirs": set()})
    nmoves = 0
    for root in paths:
        for mj in sorted(Path(root).glob("*/moves.json")):
            rep = json.loads(mj.read_text(encoding="utf-8"))
            for m in rep["moves"]:
                nmoves += 1
                acts = [p[0] for p in m["phases"]]
                key_action = next((a for a in acts if action_class(a)), acts[0])
                for e in m["draws"]:
                    d = e["draw"]
                    if d["k"] != "obj" or not e["new"]:
                        continue
                    if not (e.get("owned") or e.get("slot_set") or e.get("nearest")):
                        continue
                    if not d["dir"].startswith(("/players/", "/weapons", "/powerups", "/static", "/shop")):
                        continue
                    if re.match(r"/players/\w+/(yel|blu|red|gre)", d["dir"]) and d["obj"] != "WEAP_HOLD":
                        continue
                    name, match = family(d["obj"])
                    k = (dir_glob(d["dir"]), name, match)
                    x = ev[k]
                    x["actions"].add(key_action)
                    x["move_classes"].add(m["class"])
                    x["slots"].add(m["player"])
                    x["first"].append(e["first"])
                    x["last"].append(e["last"])
                    x["len"].append(m["frames"])
                    x["dirs"].add(d["dir"])
                    x["owned"] += 1 if e.get("owned") else 0
                    x["moves"] += 1
                    for t in e["tex"]:
                        if not t.startswith("#") and ":" not in t:
                            x["tex"].add(t)
                    if m.get("magic_flags") or m.get("magic_flags_pending"):
                        x["flags"].add(f"magic:{m.get('magic_flags_pending') or m['magic_flags']:#x}")
                    if m.get("power_flags"):
                        x["flags"].add(f"power:{m['power_flags']:#x}")
                    if m.get("weapon"):
                        x["flags"].add(f"weapon:{m['weapon']:#x}")
    return ev, nmoves


# Unnamed object runs of /weapons (tools/fx/fxobjects.py on a RAM image: object index -> mesh texture).
# The magic area blast of each potion colour is one of these 13-object flip-books (2 frames per object).
WEAPONS_RUNS = [
    (range(66, 81), "death", "electric", "impact", "elec_death_flipbook",
     "texture #664 (unnamed); drawn on enemies killed by the blue (electric) blast"),
    (range(103, 116), "magic", "acid", "area", "blast_flipbook", "texture POT_ACID: green potion area blast (MP_ACID)"),
    (range(116, 129), "magic", "electric", "area", "blast_flipbook", "texture POT_ARC: blue potion area blast (MP_ELEC)"),
    (range(129, 142), "magic", "fire", "area", "blast_flipbook", "texture POT_FIRE_EFX: red potion area blast (MP_FIRE)"),
    (range(142, 155), "magic", "light", "area", "blast_flipbook",
     "texture #663 (unnamed): yellow potion area blast (MP_LIGHT), by elimination; not traced"),
]


def turbo_magic_ring(entries):
    """MS_<colour>_SHIELD is not a defensive power-up: it is the Turbo+Magic cast (magic flag 2, PlayerMagicAttack kind 1,
    FN_MAGIC_RING: area 25, strength 0.25, attached to the caster's node), drawn for about 70 frames."""
    for e in entries:
        if e["dir"] == "/weapons" and e["name"].startswith("MS_"):
            e.update(category="magic", tier="shield", part="turbo_magic_ring", weight=2)
            e["flags"] = sorted(set(e["flags"]) | {"magic:0x3"})
            if "0x5c" not in e["actions"]:
                e["actions"] = sorted(set(e["actions"]) | {"0x5c"})
            e["notes"] = ("Turbo+Magic ring (magic flag 2; MAGICS 0x5C with Turbo held): damaging ring on the caster, weight 2 by "
                          "what it draws; " + e["notes"])


def apply_weapons_runs(entries):
    seen = set()
    for e in entries:
        if e["dir"] == "/weapons" and e["name"].startswith("#"):
            i = int(e["name"][1:])
            for rng, cat, el, tier, part, note in WEAPONS_RUNS:
                if i in rng:
                    e.update(category=cat, element=el, tier=tier, part=part, weight=WEIGHT[tier], notes=note + "; " + e["notes"])
                    e["class"] = -1
                    seen.add(i)
    for rng, cat, el, tier, part, note in WEAPONS_RUNS:
        for i in rng:
            if i not in seen:
                entries.append({"match": "exact", "name": f"#{i}", "dir": "/weapons", "category": cat, "element": el, "class": -1,
                                "tier": tier, "part": part, "weight": WEIGHT[tier], "actions": [], "flags": [],
                                "notes": note + "; not drawn in any trace"})
    return entries


def merge_unnamed(entries):
    """Unnamed objects ("#index") with the same directory and classification become one regex entry."""
    keep, groups = [], defaultdict(list)
    for e in entries:
        if e["name"].startswith("#"):
            groups[(e["dir"], e["category"], e["element"], e["class"], e["tier"], e["part"])].append(e)
        else:
            keep.append(e)
    for key, es_ in groups.items():
        idx = sorted(int(e["name"][1:]) for e in es_)
        acts = sorted({a for e in es_ for a in e["actions"]})
        flags = sorted({f for e in es_ for f in e["flags"]})
        first = es_[0]
        keep.append(dict(first, match="regex" if len(idx) > 1 else "exact",
                         name=("^#(%s)$" % "|".join(map(str, idx))) if len(idx) > 1 else f"#{idx[0]}", actions=acts, flags=flags,
                         notes=f"unnamed objects (no entry in the object-name directory; #N = object index N of the directory): "
                               f"{len(idx)} objects {idx[0]}..{idx[-1]}; " + first["notes"]))
    return keep


def build(paths, packs):
    ev, nmoves = collect(paths)
    entries, done = [], set()

    def classify(name, d, evid):
        rule = name_rules(name, d)
        cm = re.match(r"/players/(\w+)/", d)
        cls = BASE.index(cm.group(1)) if cm and cm.group(1) in BASE else -1
        acts = sorted(evid["actions"]) if evid else []
        by_action = None
        if acts:
            # the move that drew it decides category / tier unless the name is a shared impact / death / card effect
            ac = [action_class(a) for a in acts if action_class(a)]
            if ac:
                tiers = {t for _, t in ac}
                order = ["C", "final", "B", "thrown", "setup", "area", "A", "A_throw", "shot", "trail"]
                tier = next((t for t in order if t in tiers), sorted(tiers)[0])
                by_action = (next(c for c, t in ac if t == tier), tier)
        if rule:
            # the name decides what it is; the traced move refines the tier when it agrees on the category
            # (a thrown weapon drawn by ATTPWRATHROW stays a shot, its actions list says where else it flies)
            cat, el, tier, part = rule
            if by_action and by_action[0] == cat and (cat, tier) in (("turbo", "A"), ("combo", "thrown"), ("magic", "trail")):
                tier = by_action[1]       # A -> A_throw, a class combo prop drawn by the initiator -> setup, POT_*_TW -> shot
        elif by_action:
            cat, tier = by_action
            el = CLASS_ELEMENT[cls] if cls >= 0 else "neutral"
            part = "prop"
        else:
            return None
        if cls == 7 and el not in ("neutral",):
            el = "cartoon" if cat in ("turbo", "combo", "shot") else el
        return cat, el, cls, tier, part

    for (dg, name, match), x in sorted(ev.items()):
        c = classify(name, dg, x)
        if not c:
            continue
        cat, el, cls, tier, part = c
        f0, f1 = min(x["first"]), max(x["last"])
        notes = (f"traced in {x['moves']} move(s): frames {f0}-{f1} from the move start (moves of {min(x['len'])}-{max(x['len'])} "
                 f"frames at 30/s); movers {sorted(fxtrace.CLASSES[c] for c in x['move_classes'])}, slots "
                 f"{sorted('P%d' % (s + 1) for s in x['slots'])}; {'attached to the mover' if x['owned'] else 'free in the world'}")
        if x["tex"]:
            notes += f"; textures {sorted(x['tex'])[:8]}"
        entries.append({"match": match, "name": name, "dir": dg, "category": cat, "element": el, "class": cls, "tier": tier,
                        "part": part, "weight": WEIGHT[tier], "actions": [f"{a:#04x}" for a in sorted(x["actions"])],
                        "flags": sorted(x["flags"]), "notes": notes})
        done.add((dg, name))
    entries = merge_unnamed(apply_weapons_runs(entries))
    turbo_magic_ring(entries)
    traced = sum(1 for e in entries if e["actions"])
    # names of the effect sets that no trace drew: classified from the name only
    dirs = [d for d in packs.dirs() if re.match(r"/players/(%s)/sfx" % "|".join(BASE), d)] + ["/weapons", "/powerups2", "/static"]
    for d in dirs:
        objs, texs = packs.names(d)
        for name in objs:
            if not name:
                continue
            fam, match = family(name)
            dg = dir_glob(d)
            if (dg, fam) in done:
                continue
            c = classify(fam, d, None)
            if not c:
                continue
            cat, el, cls, tier, part = c
            done.add((dg, fam))
            entries.append({"match": match, "name": fam, "dir": dg, "category": cat, "element": el, "class": cls, "tier": tier,
                            "part": part, "weight": WEIGHT[tier], "actions": [], "flags": [],
                            "notes": "not drawn in any trace; classified from its name only"})
    turbo_magic_ring(entries)
    return {"version": 1, "entries": entries}, traced, nmoves, ev


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("perf", nargs="+", help="directories holding <run>/moves.json")
    ap.add_argument("--out", required=True)
    ap.add_argument("--disk", type=Path, default=fxdisk.DEFAULT_DISK)
    a = ap.parse_args()
    m, traced, nmoves, _ = build(a.perf, fxdisk.Packs(a.disk))
    Path(a.out).write_text(json.dumps(m, indent=1) + "\n", encoding="utf-8")
    print(f"{len(m['entries'])} entries ({traced} traced, from {nmoves} moves) -> {a.out}")


if __name__ == "__main__":
    main()
