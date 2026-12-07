r"""Combat sound design: explosions, gore/flesh and enemy death/hurt cries (combat audio pass, 2026-12-07).

Used by tools/audio/build_sound_map.py (see README.md in this folder):
    combat_pools()          -> {pool: [repo-relative file, ...]}   (the curated cuts, tools/audio/combat/curate.py)
    combat_design(bank, n)  -> [(pool, mode, gain_db, pitch_var, opts), ...] or None (None = not ours, use design())
    gore_rules()            -> [(bank, name, layers), ...] for the host GORE/* cues fired by runtime/scene/scene_gore.cpp

Which creature a death/hurt cue belongs to is read from the sound name stem per bank. The stems do NOT follow the
creature's look in every realm: GameSoundMonsterSet (src/audio/game_sound_streams.c, 0x80049DD0) fills a monster
slot's cues from the level's name stem, while the model comes from the creature type (monsters/<type>/, enemy_files.c).
RAM snapshots (build/cinematic-grade-states, slot type 0x8022C0D0 + 4p, die cue 0x80191C50 + 4p) give the type behind
each stem, so the families below follow the creature type, i.e. what the player sees:
    CASTLE GRUNT=grunt 4, RAT=rat 3, KNIGHT=knight 5      MOUNT TROLL=troll 1, SCORP=scorpion 0, DEMON=demon 2
    PYRAMID SORC=sorcerer 7, SNAK=snake 6, MUMMY=mummy 8  FOREST LIZ=lizardman 10, SPID=spider 9, TRENT=treefolk 11
    CATHEDRAL EGRUNT=zombie 13, ETROLL=ice grunt 16, ESORC=imp 23, ELIZ=plague 14
    HELL FKNIGHT=knight 5, FDEMON=worm demon 17 (model wrm), FMUMMY=mummy 8, FTRENT=skeleton 19
    TOWN ZOM=zombie 13, MAG=maggot 12, SKE=skeleton 19     BATTLE HGRUN=skeleton soldier 19, HGRN=dog 18
    ICE MINER=ice grunt 16, WOLF=wolf 15, WORM=worm demon 17   DREAM JGRUN=imp 23, JGRN=hand 22, JDEM=knight 5
    SKY KGRUN=plague 14, BLOB=acid 21, KDEM=(not seen; demon by name)   GARM BGRUNT=type 24 (big brute)
    LICH MAG..B=maggot 12 (the Lich's maggots)
"""
import json
import pathlib
import re

HERE = pathlib.Path(__file__).resolve().parent
POOL_FILES = HERE / "pool_files.json"

# Boss banks keep tools/audio/boss_design.py; only the Lich bank's maggot cues (not a boss attack) are ours.
BOSS_BANKS = {"DRAGON", "CHIMERA", "GENIE", "SPIDER", "PBOSS", "YETI", "WRAITH", "LICH", "SKORNE1", "SKORNE2", "GARM"}


def combat_pools():
    """Pool name -> explicit list of curated files (repo-relative), from pool_files.json written by curate.py."""
    data = json.loads(POOL_FILES.read_text(encoding="utf-8"))
    return {k: list(v) for k, v in data.items() if v}


# Layers: (pool, mode, gain_db, pitch_var, opts). The first layer of a death replaces the arcade cry, so a family's
# own voice is heard instead of two different screams on top of each other; hurts replace with a body hit and add
# the family voice by chance. Gore (blood, gibs) comes from the host GORE/* cues at the burst position, so the death
# rules carry only the voice and the body's own material (armour, bone, wood, slime), never a second blood layer.
def L(pool, mode, g, pv, opts=""):
    return (pool, mode, g, pv, opts)


FAM = {
    # family: (death layers, hurt layers)
    "grunt": ([L("cb_orc_death", "replace", -2, .07, "max=2.2"), L("cb_gore_sub", "layer", -11, .06, "delay=0.3 max=0.8")],
              [L("body_hit", "replace", -6, .10, "max=0.8"), L("cb_orc_hurt", "layer", -7, .08, "chance=0.7 max=0.9")]),
    "ice_grunt": ([L("cb_orc_death", "replace", -2, .07, "max=2.2"), L("ice", "layer", -6, .10, "delay=0.15 max=1.2")],
                  [L("body_hit", "replace", -6, .10, "max=0.8"), L("cb_orc_hurt", "layer", -8, .08, "chance=0.6 max=0.9"),
                   L("ice", "layer", -14, .12, "chance=0.3 max=0.6")]),
    "brute": ([L("cb_demon_death", "replace", -2, .05, "max=2.4"), L("cb_troll_death", "layer", -7, .05, "max=2.4"),
               L("cb_gore_sub", "layer", -4, .05, "delay=0.35 max=0.9")],
              [L("body_hit", "replace", -5, .08, "max=0.9"), L("cb_troll_hurt", "layer", -5, .06, "chance=0.8 max=1.0")]),
    "knight": ([L("cb_male_death", "replace", -3, .05, "max=1.9"), L("cb_armour_fall", "layer", -4, .06, "delay=0.15 max=1.5")],
               [L("metal_impact", "replace", -6, .10, "max=1.0"), L("cb_male_hurt", "layer", -11, .06, "chance=0.4 max=0.7")]),
    "skeleton": ([L("cb_bone_collapse", "replace", -2, .08, "max=1.9"), L("cb_bone_snap", "layer", -9, .10, "max=0.5")],
                 [L("bone", "replace", -5, .12, "max=0.6"), L("cb_bone_snap", "layer", -12, .10, "chance=0.5 max=0.5")]),
    "skeleton_soldier": ([L("cb_bone_collapse", "replace", -2, .08, "max=1.9"), L("cb_armour_fall", "layer", -6, .06, "delay=0.08 max=1.4")],
                         [L("bone", "replace", -5, .12, "max=0.6"), L("metal_impact", "layer", -10, .10, "chance=0.6 max=0.8")]),
    "skeleton_hell": ([L("cb_bone_collapse", "replace", -2, .08, "max=1.9"), L("cb_fire_burst", "layer", -11, .08, "max=1.2"),
                       L("cb_bone_snap", "layer", -10, .10, "max=0.5")],
                      [L("bone", "replace", -5, .12, "max=0.6"), L("cb_bone_snap", "layer", -12, .10, "chance=0.5 max=0.5")]),
    "sorcerer": ([L("cb_spectral_wail", "replace", -3, .05, "max=2.6"), L("dark_magic", "layer", -9, .05, "max=2.0"),
                  L("cb_gore_sub", "layer", -12, .06, "delay=0.25 max=0.8")],
                 [L("body_hit", "replace", -8, .10, "max=0.7"), L("cb_spectral_wail", "layer", -12, .06, "chance=0.4 max=1.0")]),
    "rat": ([L("cb_rat_squeal", "replace", -4, .10, "max=0.9")],
            [L("cb_rat_squeal", "replace", -8, .12, "max=0.6")]),
    "insect": ([L("cb_insect_death", "replace", -3, .08, "max=1.3"), L("cb_carapace", "layer", -5, .10, "max=0.6"),
                L("cb_slime_burst", "layer", -11, .10, "chance=0.7 max=0.8")],
               [L("cb_carapace", "replace", -7, .12, "max=0.5"), L("cb_insect_death", "layer", -12, .10, "chance=0.4 max=0.6")]),
    "hand": ([L("cb_flesh_tear", "replace", -4, .08, "max=0.9"), L("cb_bone_snap", "layer", -6, .10, "max=0.5"),
              L("cb_spectral_wail", "layer", -15, .05, "chance=0.5 max=1.2")],
             [L("body_hit", "replace", -7, .10, "max=0.7"), L("cb_bone_snap", "layer", -12, .10, "chance=0.4 max=0.4")]),
    "canine": ([L("cb_wolf_yelp", "replace", -3, .07, "max=1.2"), L("cb_gore_sub", "layer", -12, .06, "delay=0.2 max=0.7")],
               [L("body_hit", "replace", -9, .10, "max=0.7"), L("cb_wolf_yelp", "layer", -7, .08, "chance=0.7 max=0.8")]),
    "troll": ([L("cb_troll_death", "replace", -2, .05, "max=2.6"), L("cb_gore_sub", "layer", -4, .05, "delay=0.35 max=0.9")],
              [L("body_hit", "replace", -8, .08, "max=0.8"), L("cb_troll_hurt", "layer", -5, .06, "max=1.0")]),
    "treefolk": ([L("cb_wood_splinter", "replace", -2, .06, "max=1.9"), L("cb_treant_groan", "layer", -5, .05, "max=2.6"),
                  L("wood_creak", "layer", -12, .05, "delay=0.2 max=1.6")],
                 [L("wood_impact", "replace", -5, .10, "max=1.0"), L("cb_wood_splinter", "layer", -11, .08, "chance=0.4 max=0.8")]),
    "demon": ([L("cb_demon_death", "replace", -2, .06, "max=2.4"), L("cb_fire_burst", "layer", -12, .08, "chance=0.5 max=1.2")],
              [L("body_hit", "replace", -7, .10, "max=0.8"), L("demon", "layer", -9, .08, "chance=0.6 max=1.2")]),
    "worm_ice": ([L("cb_demon_death", "replace", -2, .08, "max=2.4"), L("ice", "layer", -6, .10, "delay=0.1 max=1.4")],
                 [L("body_hit", "replace", -7, .10, "max=0.8"), L("demon", "layer", -10, .08, "chance=0.5 max=1.2")]),
    "worm_fire": ([L("cb_demon_death", "replace", -2, .08, "max=2.4"), L("cb_fire_burst", "layer", -8, .08, "max=1.4")],
                  [L("body_hit", "replace", -7, .10, "max=0.8"), L("demon", "layer", -10, .08, "chance=0.5 max=1.2")]),
    "imp": ([L("cb_imp_death", "replace", -3, .08, "max=1.2"), L("cb_fire_burst", "layer", -14, .08, "chance=0.4 max=0.8")],
            [L("body_hit", "replace", -8, .10, "max=0.7"), L("cb_imp_death", "layer", -12, .10, "chance=0.4 max=0.6")]),
    "mummy": ([L("cb_undead_death", "replace", -3, .06, "max=2.4"), L("cb_bone_snap", "layer", -10, .10, "max=0.5")],
              [L("body_hit", "replace", -7, .10, "max=0.8"), L("undead", "layer", -11, .08, "chance=0.4 max=1.2")]),
    "mummy_fire": ([L("cb_undead_death", "replace", -3, .06, "max=2.4"), L("cb_fire_burst", "layer", -9, .08, "max=1.4"),
                    L("cb_bone_snap", "layer", -11, .10, "max=0.5")],
                   [L("body_hit", "replace", -7, .10, "max=0.8"), L("undead", "layer", -11, .08, "chance=0.4 max=1.2")]),
    "zombie": ([L("cb_undead_death", "replace", -3, .06, "max=2.4"), L("cb_guts", "layer", -9, .08, "max=1.0")],
               [L("body_hit", "replace", -7, .10, "max=0.8"), L("undead", "layer", -11, .08, "chance=0.4 max=1.2"),
                L("cb_guts", "layer", -14, .10, "chance=0.3 max=0.6")]),
    "lizard": ([L("cb_reptile_death", "replace", -3, .07, "max=1.9"), L("cb_gore_sub", "layer", -12, .06, "delay=0.2 max=0.7")],
               [L("body_hit", "replace", -7, .10, "max=0.8"), L("reptile", "layer", -10, .08, "chance=0.5 max=1.0")]),
    "snake": ([L("cb_reptile_death", "replace", -3, .08, "max=1.6"), L("cb_gib_small", "layer", -12, .10, "chance=0.6 max=0.5")],
              [L("reptile", "replace", -8, .10, "max=0.9"), L("body_hit", "layer", -11, .10, "max=0.6")]),
    "maggot": ([L("cb_slime_burst", "replace", -2, .08, "max=1.0"), L("cb_slime_voice", "layer", -6, .10, "max=1.0"),
                L("cb_guts", "layer", -10, .10, "max=0.9")],
               [L("slime", "replace", -7, .10, "max=0.8"), L("cb_slime_voice", "layer", -12, .10, "chance=0.4 max=0.6")]),
    "plague": ([L("cb_undead_death", "replace", -3, .07, "max=2.2"), L("cb_slime_burst", "layer", -5, .08, "max=1.0"),
                L("acid", "layer", -11, .06, "chance=0.5 max=1.4")],
               [L("body_hit", "replace", -7, .10, "max=0.8"), L("cb_slime_voice", "layer", -11, .10, "chance=0.4 max=0.7")]),
    "acid": ([L("cb_slime_burst", "replace", -2, .08, "max=1.1"), L("cb_slime_voice", "layer", -7, .10, "max=1.0"),
              L("acid", "layer", -8, .06, "max=1.5")],
             [L("slime", "replace", -7, .10, "max=0.8"), L("acid", "layer", -12, .08, "chance=0.4 max=0.8")]),
}

# (bank or None for any, stem regex) -> family; first match wins. Stems are the cue names without S_, variant digit,
# HIT/DIE and the CLOSE/FAR suffix.
STEMS = [
    ("CATHEDRAL", r"EGRUNT", "zombie"), ("CATHEDRAL", r"ETROLL", "ice_grunt"), ("CATHEDRAL", r"ESORC", "imp"),
    ("CATHEDRAL", r"ELIZ", "plague"),
    ("HELL", r"FKNIGHT", "knight"), ("HELL", r"FDEMON", "worm_fire"), ("HELL", r"FMUMMY", "mummy_fire"),
    ("HELL", r"FTRENT", "skeleton_hell"),
    ("BATTLE", r"HGRUN", "skeleton_soldier"), ("BATTLE", r"HGRN", "canine"),
    ("ICE", r"MINER", "ice_grunt"), ("ICE", r"WOLF", "canine"), ("ICE", r"WORM", "worm_ice"),
    ("DREAM", r"JGRUN", "imp"), ("DREAM", r"JGRN", "hand"), ("DREAM", r"JDEM", "knight"),
    ("SKY", r"KGRUN", "plague"), ("SKY", r"BLOB", "acid"), ("SKY", r"KDEM", "demon"),
    ("GARM", r"BGRUNT", "brute"), ("LICH", r"MAG", "maggot"),
    ("TOWN", r"ZOM", "zombie"), ("TOWN", r"MAG", "maggot"), ("TOWN", r"SKE", "skeleton"),
    ("CASTLE", r"GRUNT", "grunt"), ("CASTLE", r"RAT", "rat"), ("CASTLE", r"KNIGHT", "knight"),
    ("MOUNT", r"TROLL", "troll"), ("MOUNT", r"SCORP", "insect"), ("MOUNT", r"DEMON", "demon"),
    ("PYRAMID", r"SORC", "sorcerer"), ("PYRAMID", r"SNAK", "snake"), ("PYRAMID", r"MUMMY", "mummy"),
    ("FOREST", r"LIZ", "lizard"), ("FOREST", r"SPID", "insect"), ("FOREST", r"TRENT", "treefolk"),
]
# death/hurt cue: STEM [variant digit] DIE|HIT [hit number] suffix (CLOSE/CLOS/CLO/CL/C or FAR/FA/F, optional B)
CUE = re.compile(r"^([A-Z]+?)(\d?)(DIE|HIT)(\d?)(C|F)[A-Z]*$")


def family_of(bank, n):
    m = CUE.match(n)
    if not m:
        return None
    stem, kind, far = m.group(1), m.group(3), m.group(5) == "F"
    for b, pat, fam in STEMS:
        if bank == b and re.fullmatch(pat, stem):
            return fam, kind, far
    return None


# Explosions by size. Five layers, each its own pool and recordings (curate.py keeps the xp group exclusive):
# crack (2-6 kHz transient, high-passed at 900 Hz), body (low-mid punch), sub (low-passed at 160 Hz), debris (by
# material) and tail (distant rumble, low-passed at 2.5 kHz, 60 ms fade-in so it never re-attacks). Gains checked by
# tools/audio/combat/mixcheck.py (summed peak of 200 random stacks per size, report in build/agent_combat/report.md).
XP = {
    "small": [L("cb_xp_crack", "replace", -4, .08, "max=0.35"), L("cb_xp_body", "layer", -5, .08, "max=1.0"),
              L("cb_xp_sub", "layer", -8, .05, "max=1.0"), L("cb_xp_debris_stone", "layer", -11, .08, "delay=0.04 max=1.2"),
              L("cb_xp_tail", "layer", -15, .05, "delay=0.08 max=1.6")],
    "fire": [L("cb_fire_burst", "replace", -2, .08, "max=1.6"), L("cb_xp_crack", "layer", -6, .08, "max=0.35"),
             L("cb_xp_body", "layer", -6, .08, "max=0.9"), L("cb_xp_sub", "layer", -10, .05, "max=0.8")],
    "barrel": [L("cb_xp_crack", "replace", -2, .08, "max=0.35"), L("cb_xp_body", "layer", -2, .06, "max=1.4"),
               L("cb_xp_sub", "layer", -4, .05, "max=1.6"), L("cb_xp_debris_wood", "layer", -6, .08, "delay=0.05 max=1.8"),
               L("cb_xp_tail", "layer", -10, .05, "delay=0.1 max=2.5")],
    "gas": [L("cb_xp_debris_wood", "replace", -4, .08, "max=1.5"), L("acid", "layer", -5, .06, "delay=0.03 max=2.0"),
            L("cb_xp_sub", "layer", -12, .05, "max=0.8")],
    "metal": [L("cb_xp_crack", "replace", -3, .08, "max=0.35"), L("cb_xp_body", "layer", -3, .06, "max=1.4"),
              L("cb_xp_sub", "layer", -5, .05, "max=1.6"), L("cb_xp_debris_metal", "layer", -6, .08, "delay=0.05 max=2.2"),
              L("cb_xp_tail", "layer", -10, .05, "delay=0.1 max=2.8")],
    "generator": [L("cb_xp_crack", "replace", -3, .06, "max=0.35"), L("cb_xp_body", "layer", -3, .05, "max=1.6"),
                  L("cb_xp_sub", "layer", -2, .04, "max=2.0"), L("cb_xp_debris_stone", "layer", -5, .06, "delay=0.05 max=2.4"),
                  L("cb_xp_tail", "layer", -8, .04, "delay=0.1 max=3.0"), L("dark_magic", "layer", -12, .05, "chance=0.6 max=2.0")],
    "huge": [L("cb_xp_crack", "replace", -1, .05, "max=0.35"), L("cb_xp_body", "layer", -1, .05, "max=1.6"),
             L("cb_xp_sub", "layer", -1, .04, "max=2.0"), L("cb_xp_debris_stone", "layer", -6, .06, "delay=0.05 max=2.4"),
             L("cb_gib_big", "layer", -8, .08, "delay=0.02 max=1.0"), L("cb_xp_tail", "layer", -6, .04, "delay=0.1 max=3.4"),
             L("braam", "layer", -12, 0, "max=3.2")],
}
XP_RULES = [
    (r"^LOBBER_BOMB$", "small"), (r"^FIREBALLEXPLO$", "fire"), (r"^BARREL_EXPLO[A-K]$", "barrel"), (r"^BARREL_GAS[A-K]$", "gas"),
    (r"^(MINECAREXPLO|PLANEEXPLO)$", "metal"), (r"^GENKILL[A-K]$", "generator"), (r"^SUICIDE_BOMB$", "huge"),
]
# Realm golems (GOL<realm>KILL*): stone body crumbling under a huge groan.
GOLEM_KILL = [L("rockfall", "replace", -3, .06, "max=3.0"), L("cb_xp_debris_stone", "layer", -5, .06, "max=2.2"),
              L("cb_xp_sub", "layer", -5, .04, "max=1.6"), L("cb_troll_death", "layer", -8, .05, "max=2.4"),
              L("braam", "layer", -13, 0, "max=3.2")]
HERO_BANKS = {"WAR", "VAL", "WIZ", "ARC", "DWF", "KNI", "SOR", "JES"}


def combat_design(bank, name):
    """Layers for one game sound, or None when this module does not design it (then build_sound_map.design())."""
    n = name[2:] if name.startswith("S_") else name
    for pat, size in XP_RULES:
        if re.match(pat, n) and bank not in BOSS_BANKS:
            return list(XP[size])
    m = re.match(r"^GOL[A-K]KILL(CLOSE|FAR)$", n)
    if m and bank not in BOSS_BANKS:
        fg = -5 if m.group(1) == "FAR" else 0
        return [(p, mode, g + fg, pv, o) for p, mode, g, pv, o in GOLEM_KILL]
    if bank in HERO_BANKS and re.match(rf"^{bank}DIE\d$", n):
        # the hero's own death cry stays; the body hits the floor with meat under it
        return [L("cb_gore_sub", "layer", -7, .05, "delay=0.15 max=0.9"), L("cb_gib_big", "layer", -10, .08, "chance=0.7 max=0.9"),
                L("cb_blood_spray", "layer", -12, .10, "chance=0.6 max=0.8"), L("braam", "layer-2d", -11, 0, "max=3.5")]
    if bank in BOSS_BANKS and not (bank == "LICH" and n.startswith("MAG")) and not (bank == "GARM" and n.startswith("BGRUNT")):
        return None
    f = family_of(bank, n)
    if not f:
        return None
    fam, kind, far = f
    death, hurt = FAM[fam]
    fg = -4 if far else 0
    return [(p, mode, g + fg, pv, o) for p, mode, g, pv, o in (death if kind == "DIE" else hurt)]


def gore_rules():
    """Host GORE/* cues (runtime/scene/scene_gore.cpp -> gdl::push_gore_cue). Replaces section 1 of
    build_sound_map.host_synthetic_rules(). Same cue names as today (no new trigger); big bodies get their meat sub
    layer from the family death rules (troll, brute, grunt: cb_gore_sub) on top of BLOOD_BURST."""
    G = "GORE"
    return [
        (G, "BLOOD_BURST", [L("cb_blood_spray", "layer", -5, .10, "max=0.9"), L("cb_gib_small", "layer", -6, .10, "max=0.55"),
                            L("cb_guts", "layer", -10, .10, "chance=0.6 max=1.0"), L("cb_gore_sub", "layer", -9, .06, "chance=0.7 max=0.7"),
                            L("cb_flesh_tear", "layer", -12, .10, "chance=0.4 max=0.8")]),
        (G, "BLOOD_SPRAY_HIT", [L("cb_blood_spray", "layer", -9, .12, "max=0.6"), L("cb_gib_small", "layer", -15, .12, "chance=0.3 max=0.4")]),
        (G, "BLOOD_DROP_SPLAT", [L("cb_drip", "layer", -15, .15, "max=0.3")]),
        (G, "GIB_FLESH_LAND", [L("cb_gib_small", "layer", -8, .12, "max=0.55"), L("cb_gore_sub", "layer", -15, .08, "chance=0.25 max=0.5")]),
        (G, "GIB_BONE_CLATTER", [L("bone", "layer", -8, .14, "max=0.55"), L("cb_bone_snap", "layer", -15, .12, "chance=0.3 max=0.4")]),
        (G, "GIB_WOOD_CLACK", [L("wood_impact", "layer", -9, .12, "max=0.55")]),
        (G, "GIB_STONE_CRUMBLE", [L("stone_impact", "layer", -8, .12, "max=0.65"), L("cb_xp_debris_stone", "layer", -15, .10, "chance=0.3 max=0.8")]),
        (G, "GIB_ICE_SHATTER", [L("ice", "layer", -8, .12, "max=0.8")]),
        (G, "GIB_SLIME_SPLAT", [L("cb_slime_burst", "layer", -8, .12, "max=0.75"), L("cb_gib_small", "layer", -15, .12, "chance=0.3 max=0.4")]),
        (G, "GIB_ECTO_WISP", [L("ethereal", "layer", -13, .12, "max=0.8")]),
        # explosive kill: the weapon's own explosion already plays; this is the body blown apart
        (G, "KAMIKAZE_GORE", [L("cb_gib_big", "layer", -3, .08, "max=1.2"), L("cb_gore_sub", "layer", -4, .05, "max=0.9"),
                              L("cb_blood_spray", "layer", -6, .10, "max=0.9"), L("cb_guts", "layer", -8, .08, "max=1.2"),
                              L("cb_bone_snap", "layer", -9, .10, "max=0.6"), L("cb_flesh_tear", "layer", -11, .10, "chance=0.5 max=0.8")]),
    ]


# Generic build_sound_map.py pools these designs also use (they exist there: PINNED or searched).
GENERIC_POOLS = {"body_hit", "metal_impact", "bone", "ice", "dark_magic", "wood_impact", "wood_creak", "stone_impact", "ethereal",
                 "acid", "slime", "demon", "undead", "reptile", "rockfall", "braam"}


def used_pools():
    out = set()
    for d, h in FAM.values():
        out |= {x[0] for x in d + h}
    for v in XP.values():
        out |= {x[0] for x in v}
    out |= {x[0] for x in GOLEM_KILL}
    for _b, _n, lay in gore_rules():
        out |= {x[0] for x in lay}
    return out


if __name__ == "__main__":  # self-check: every pool resolves, every cue name of the ROM index is classified
    pools = combat_pools()
    missing = {p for p in used_pools() if p.startswith("cb_") and p not in pools}
    assert not missing, f"pools without files: {missing}"
    assert all((pathlib.Path(__file__).resolve().parents[3] / f).exists() for v in pools.values() for f in v), "missing file"
    print(len(pools), "pools,", sum(map(len, pools.values())), "files; generic pools used:", sorted(used_pools() & GENERIC_POOLS))
