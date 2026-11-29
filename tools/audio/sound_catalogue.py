r"""Build the sound catalogue from sound-event logs (audio overhaul phase 1).

    python -I tools/audio/sound_catalogue.py --out docs/audio/sound_catalogue LOG.jsonl [LOG.jsonl ...]

Each LOG is written by the game with GDL_SOUND_EVENT_LOG=path (runtime/sound_events.cpp): one JSON object per
call of AudioPlaySound. A log's file name stem names its run (e.g. castle_1p). Writes OUT.json (machine-readable:
one record per sound id) and OUT.md (the human table, grouped by category). Only names and statistics are written,
never audio.
"""
import argparse, collections, json, pathlib, re, statistics

# Realm ids confirmed by the bot (docs/game_state_map.md section 6); others keep their number.
REALMS = {1: "castle", 2: "mountain", 3: "desert", 4: "forest", 7: "province", 9: "ice", 11: "first_journey"}

# First match wins. Patterns are matched against "BANK/NAME" in upper case.
CATEGORIES = [
    ("narrator", r"ENTERING|/S_[A-Z]\d+NAME|COFFINVOX|ANNOUNC|NARR|SPEECH|^VO|/VO_|SAY|TALK|WELCOME|NEEDS|ABOUT_TO|SHOT_THE|DONT_SHOOT|WIZARD_|WARRIOR_|VALKYR|ARCHER_|ELF_"),
    ("music", r"MAP_./S_MAP_|ORGANIST|MUSIC|SONG|THEME|TUNE|STING|JINGLE|FANFARE"),
    ("ui", r"MAPDOT|TALLY|CHOOSESEL|MOVESEL|/S_WARN|/S_NO$|SHOP_./S_SHOP|COIN|CREDIT|MENU|SELECT|CURSOR|CLICK|BEEP|TICK|START|CONTINUE|INITIAL|SCORE"),
    ("pickup", r"PKUP|FOOD|TREAS|GOLD|COIN|KEY|POTION|PICK|GRAB|GEM|RUNE|AMULET|ITEM|POWER|ARMOR|SHIELD"),
    ("player_attack", r"FBALL|SUPERSHOT|THUNDERHAMMER|SWING|SWORD|AXE|ARROW|BOW|SHOOT|FIRE|THROW|SLASH|MAGIC|SPELL|CAST|ZAP|TURBO|ATTACK"),
    ("impact", r"RICOCHET|HIT|IMPACT|SMACK|THUD|CRUNCH|SPLAT|STAB|BASH|PUNCH|SLAM|BREAK|SMASH|SHATTER"),
    ("player_voice", r"PLYRDMG|HURT|PAIN|OUCH|GRUNT_P|DIE_P|PLAYER|HERO|LEVEL_UP|YELL"),
    ("enemy", r"CLOWNLAF|SOREAT|SKORN|GRUNT|GHOST|DEMON|LOBBER|SORC|DEATH|SKEL|ORC|TROLL|LICH|GOLEM|SPIDER|BAT|RAT|WOLF|DRAGON|MONSTER|ENEMY|BOSS|GARG|ZOMBIE|MUMMY|SCORP|WORM|PLANT|YETI|IMP|KNIGHT|ROAR|GROWL|SNARL|HISS|SCREAM|DIE|DEATH"),
    ("environment", r"ELV|GENKILL|GENDAM|ROCKFALL|EMBER|WNDMILL|RIVER|TUNNEL|SPLASH|THNDER|THUNDER|FANBLADE|FLAP|PLANE|BOAT|BALOON|MINECAR|SECRETWALL|SECRETCLOCK|DOOR|GATE|LIFT|ELEV|TRAP|SPIKE|LEVER|SWITCH|BRIDGE|CHEST|BARREL|CRATE|EXIT|PORTAL|TELEPORT|GENERATOR|GEN_|FOOT|STEP|WATER|LAVA|WIND|FIRE|TORCH|RUMBLE|QUAKE|BELL|CHAIN|AMB"),
]


def categorise(bank, name):
    key = f"{bank}/{name}".upper()
    for cat, pat in CATEGORIES:
        if re.search(pat, key):
            return cat
    return "uncategorised"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("logs", nargs="+")
    a = ap.parse_args()
    recs = {}
    totals = collections.Counter()
    for path in map(pathlib.Path, a.logs):
        run = path.stem
        last_t = {}
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            try:
                e = json.loads(line)
            except json.JSONDecodeError:
                continue
            sid = e["id"]
            r = recs.setdefault(sid, {"id": sid, "id_hex": f"0x{sid & 0xFFFFFFFF:08X}", "bank_no": e["bank_no"],
                                      "index": e["index"], "bank": e["bank"], "name": e["name"], "dcs": set(),
                                      "count": 0, "runs": collections.Counter(), "realms": collections.Counter(),
                                      "states": collections.Counter(), "positional": 0, "cue": 0, "vol": [],
                                      "prio": collections.Counter(), "gaps": []})
            if not r["name"] and e["name"]:
                r["name"], r["bank"] = e["name"], e["bank"]
            r["dcs"].add(e["dcs"])
            r["count"] += 1
            r["runs"][run] += 1
            r["realms"][REALMS.get(e["realm"], f"realm_{e['realm']}") if e["state"] == 0x400F else "front_end"] += 1
            r["states"][f"0x{e['state']:X}"] += 1
            if "vol" in e:
                r["cue"] += 1
                r["vol"].append(e["vol"])
                r["prio"][e["prio"]] += 1
            if "pos" in e:
                r["positional"] += 1
            if sid in last_t and e["t"] >= last_t[sid]:
                r["gaps"].append(e["t"] - last_t[sid])
            last_t[sid] = e["t"]
            totals[run] += 1
    out = []
    for r in sorted(recs.values(), key=lambda r: (r["bank_no"], r["index"])):
        vols = r["vol"]
        out.append({
            "id": r["id"], "id_hex": r["id_hex"], "bank_no": r["bank_no"], "index": r["index"],
            "bank": r["bank"], "name": r["name"], "category": categorise(r["bank"], r["name"]),
            "dcs_index": sorted(r["dcs"]), "count": r["count"], "runs": dict(r["runs"]),
            "realms": dict(r["realms"]), "states": dict(r["states"]),
            "positional_fraction": round(r["positional"] / r["count"], 3),
            "cue_resolved_fraction": round(r["cue"] / r["count"], 3),
            "volume": {"min": min(vols), "max": max(vols), "median": statistics.median(vols)} if vols else None,
            "priority": dict(r["prio"]),
            "median_repeat_s": round(statistics.median(r["gaps"]), 3) if r["gaps"] else None,
            "replacement": None,  # phase 2+: filled with the new layered sound design
        })
    base = pathlib.Path(a.out)
    base.parent.mkdir(parents=True, exist_ok=True)
    base.with_suffix(".json").write_text(json.dumps({"runs": dict(totals), "sounds": out}, indent=1), encoding="utf-8", newline="\n")
    by_cat = collections.defaultdict(list)
    for s in out:
        by_cat[s["category"]].append(s)
    lines = ["# Sound catalogue", "",
             "Generated by `tools/audio/sound_catalogue.py` from sound-event logs (`GDL_SOUND_EVENT_LOG`, "
             "`runtime/sound_events.cpp`). Do not edit by hand; the `replacement` field of the JSON is where phase 2 "
             "attaches new sound designs. The eleven boss banks are listed statically in `BOSS_AUDIO.md` "
             "(`tools/audio/boss_cues.py`), because most boss fights were never logged.", "",
             f"{len(out)} distinct sounds, {sum(totals.values())} calls across {len(totals)} runs: "
             + ", ".join(f"{k} {v}" for k, v in sorted(totals.items())), ""]
    for cat in sorted(by_cat, key=lambda c: -sum(s["count"] for s in by_cat[c])):
        ss = sorted(by_cat[cat], key=lambda s: -s["count"])
        lines += [f"## {cat} ({len(ss)} sounds, {sum(s['count'] for s in ss)} calls)", "",
                  "| id | bank | name | calls | where | positional | vol (median) | repeat (s) |",
                  "| --- | --- | --- | ---: | --- | ---: | ---: | ---: |"]
        for s in ss:
            where = ", ".join(f"{k} {v}" for k, v in sorted(s["realms"].items(), key=lambda kv: -kv[1])[:4])
            vol = s["volume"]["median"] if s["volume"] else ""
            lines.append(f"| {s['id_hex']} | {s['bank']} | {s['name'] or '?'} | {s['count']} | {where} | "
                         f"{s['positional_fraction']:.0%} | {vol} | {s['median_repeat_s'] if s['median_repeat_s'] is not None else ''} |")
        lines.append("")
    base.with_suffix(".md").write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"{len(out)} sounds, {sum(totals.values())} calls -> {base}.json/.md")


if __name__ == "__main__":
    main()
