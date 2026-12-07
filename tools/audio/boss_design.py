r"""Sound design rules for the eleven boss banks (boss audio, 2026-11-28).

Used by build_sound_map.py. Cue names come from docs/audio/boss_cues.json (tools/audio/boss_cues.py, read from the
game's own sound index), the meaning of each cue from the per-boss reports in docs/bosses/ (the critter WAD effect
and move names tie every cue to an attack) and from the sound index order. Every cue is a LAYER over the arcade
sample, never a replacement, so the arcade timing and the original character stay and the new sound only adds body.
The cue-to-attack mapping marked "string order" in the reports is read from the WAD, not run-verified.

Layers are (pool, mode, gain_db, pitch_var, options), the tuple build_sound_map.design() returns. Pools are either the
searched pools of build_sound_map.POOLS or the fixed pools below (hand-picked files, for the cues the search cannot
find: eagle screech, snake hiss, flame breath, wind).
"""
import re

# Fixed pools: name -> files relative to third_party/audio_library/sfx (checked against build/audio_library_index.json).
FIXED_POOLS = {
    # Chimera lion head and other big cats.
    "lion_roar": ["bigsoundbank/large_beast_growl/cat-roar-1-s1881.flac", "bigsoundbank/large_beast_growl/cat-roar-2-s1882.flac",
                  "bigsoundbank/large_beast_growl/cat-roar-3-s1883.flac", "soundbible/large_beast_growl/1416-Lion.wav", "wikimedia/beast_roars/Lion_raring-sound1TamilNadu178.ogg"],
    # Chimera eagle head, flying screeches.
    "eagle": ["soundbible/boss_dragon_roar/1497-Pterodactyl-Scream.wav", "soundbible/boss_dragon_roar/1860-Pterodactyl-Screech.wav",
              "mixkit/roars/creature-long-screech.wav", "sonniss/2026/344 Audio - Dinosaurs Vol. 1/ANMLRept_Raptor Flair_344 Audio_Dinosaurs.wav"],
    # Chimera snake head, drider, wraith snakes: hiss and rasping breath.
    "hiss": ["mixkit/spider_insect/monster-hiss.wav", "freesoundslibrary/demon_voices/vampire-hiss.mp3",
             "mixkit/roars/monster-breath.wav", "mixkit/roars/terrifying-creature-breath.wav"],
    # Acid / web / spit launches.
    "spit": ["opengameart/80-cc0-creature-sfx/spit_01.ogg", "opengameart/80-cc0-creature-sfx/spit_02.ogg",
             "opengameart/80-cc0-creature-sfx/spit_03.ogg"],
    # Genie whirlwind, yeti breath, wing wash, wraith blender.
    "wind_gust": ["sonniss/2026/344 Audio - Elemental Palette Designed Vol. 1/WINDDsgn_Wind, Rush, Whoosh, Long x5 01_344 Audio_Elemental Palette Designed Vol 1.wav",
                  "mixkit/magic/cinematic-whoosh-magic-gust.wav", "mixkit/whoosh_sword/deep-air-woosh.wav",
                  "mixkit/whoosh_sword/swirling-whoosh.wav", "bigsoundbank/wind/strong-wind-2-s0152.wav"],
    # Yeti frost breath and ice blades.
    "frost": ["mixkit/magic/icicles-spell-whoosh.wav", "mixkit/magic/thin-icicles-spell.wav",
              "archive_org/cold-winter-wind-sound-effect/Cold-winter-wind-sound-effect.mp3",
              # frost casts (Sonniss GDC, tools/audio/audit/fetch_sfx.py)
              "sonniss_archive/sfx_design/magic_ice/Magic_Spells_CastLong_Frost03.flac",
              "sonniss_archive/sfx_design/magic_ice/Magic_Spells_CastShort_Ice_General24.flac",
              "sonniss_archive/sfx_design/magic_ice/Magic_Spells_Impact_Ice13.flac",
              "sonniss_archive/sfx_design/magic_ice/MAGIC ICE Whoosh, Ice Bloc, Debris 01.flac"],
    # Dragon, chimera and skorne flame breath.
    "fire_breath": ["mixkit/roars/fire-breathing-dragon.wav", "soundbible/boss_dragon_roar/2127-Dragon-Fire-Breath-and-Roar.wav",
                    "mixkit/fire_explosion/aggressive-fire-flame.wav", "mixkit/fire_explosion/big-fire-flame-burning.wav",
                    "sonniss_archive/sfx_design/magic_fire/Steampunk Weapons - Firestorm Flamer - set_1.flac"],
    # Wraith: a dark shape passing and sweeping.
    "wraith_pass": ["mixkit/ghost/monster-wraith-passing-by.wav", "mixkit/ghost/ghostly-whoosh-passing.wav",
                    "mixkit/magic/terror-sweep-of-darkness.wav"],
}

# Searched pools this design adds to build_sound_map.POOLS (same format).
EXTRA_POOLS = {
    "glass": ([["glass"], ["shatter", "break", "smash", "crash", "breaking", "shatters", "shards"]],
              "glass shatter break smash", "bottle wine", (.2, 2.5), 6),
    "choir": ([["choir", "choral", "chant", "chanting", "gregorian"], ["swell", "transition", "echo", "horror", "tension", "huge", "shine", "cinematic"]],
              "choir swell huge horror", "partisans maldoror monks", (2.0, 12.0), 4),
}
LONG_OK = {"choir"}


MAX_STEPS = (0.9, 1.4, 2.4, 3.0, 5.0)  # clip caps in seconds; the engine decodes one clip per (file, cap), so few caps keep memory down


def L(pool, gain, pv=.08, opts="max=2.4", mode="layer"):
    """One layer. The max= cap is rounded up to the next of MAX_STEPS."""
    def snap(m):
        v = min((x for x in MAX_STEPS if x >= float(m.group(1)) - 1e-9), default=MAX_STEPS[-1])
        return f"max={v:g}"
    return (pool, mode, gain, pv, re.sub(r"max=([0-9.]+)", snap, opts))


def hit(voice, close):
    """Hit-far / hit-close: the body hit plus a chance of the boss voice (same shape as the creature families)."""
    d = 0 if close else -5
    return [L("body_hit", -7 + d, .1, "max=0.9"), L(voice, -9 + d, .1, "chance=0.4 max=1.4")]


def roar(voice, *extra):
    return [L(voice, -2, .05, "max=5"), L("braam", -9, 0, "max=5"), *extra]


KEY = [L("keys", -6, .05, "max=1.4", "layer-2d"), L("magic_sparkle", -8, .05, "max=2", "layer-2d"),
       L("braam", -10, 0, "max=4", "layer-2d")]

# bank -> [(regex on the sound name, layers)], first match wins.
BOSS_DESIGN = {
    # ---------------------------------------------------------------- B6 Dragon
    "DRAGON": [
        (r"^S_DRGBREEZ$", [L("fire_breath", -4, .06, "max=2.8"), L("fire_whoosh", -7, .08, "max=2"), L("dragon", -13, .05, "chance=0.4 max=2")]),
        (r"^S_DRGSPIT$", [L("fire_whoosh", -5, .1, "max=1.8"), L("heavy_whoosh", -10, .1, "max=1")]),
        (r"^S_DRGPHIT$", [L("explosion", -6, .1, "max=2.4"), L("fire_whoosh", -11, .1, "max=1.5"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_DRGTALON$", [L("heavy_whoosh", -5, .1, "max=1"), L("body_hit", -9, .1, "max=0.9"), L("bone", -13, .1, "chance=0.4 max=1")]),
        (r"^S_DRGWING$", [L("wings", -4, .08, "max=1.6"), L("heavy_whoosh", -9, .08, "max=1.4"), L("wind_gust", -13, .08, "chance=0.5 max=1.6")]),
        (r"^S_DRGDEATH$", [L("dragon", -2, .05, "max=5"), L("braam", -8, 0, "max=5"), L("explosion", -8, .05, "chance=0.7 max=3"),
                           L("rockfall", -9, .05, "max=3")]),
        (r"^S_DRGHITFAR$", hit("dragon", False)),
        (r"^S_DRGHITCLOSE$", hit("dragon", True)),
        (r"^S_DRGPAIN$", [L("dragon", -6, .08, "max=2.4"), L("body_hit", -12, .1, "max=0.9")]),
        (r"^S_FIREHOLE2$", [L("fire_whoosh", -12, .1, "chance=0.5 max=1.6"), L("lava", -13, .1, "chance=0.4 max=2")]),
        # Not boss cues: the per-level weapon throw/fly/hit/pickup set. The old design put a dragon roar on them (the "BLEGW"
        # prefix matched the dragon voice family), so they get plain weapon layers.
        (r"^S_BLEGWTHROW$", [L("heavy_whoosh", -6, .1, "max=1")]),
        (r"^S_BLEGWFLY$", [L("swing_whoosh", -9, .12, "max=0.9")]),
        (r"^S_BLEGWHIT$", [L("metal_impact", -8, .1, "max=1.2"), L("body_hit", -10, .1, "max=0.9")]),
        # Host-side roar (boss move tap, runtime/sound_engine.cpp): START / TAUNT / ROAR moves are silent in the arcade data.
        (r"^S_DRGROAR$", roar("dragon", L("fire_breath", -13, .05, "chance=0.4 max=3"))),
        (r"^S_GENKILLB6$", [L("explosion", -4, .08, "max=3"), L("rockfall", -9, .05, "max=2.5"), L("dark_magic", -10, .05, "chance=0.6 max=2")]),
    ],
    # ---------------------------------------------------------------- A5 Chimera (1 snake, 2 lion, 3 eagle, 4 body)
    "CHIMERA": [
        (r"^S_CHIMSPIT1$", [L("spit", -5, .1, "max=0.8"), L("slime", -8, .1, "max=1"), L("hiss", -9, .1, "chance=0.5 max=1.4")]),
        (r"^S_CHIMSPIT2$", [L("fire_whoosh", -5, .1, "max=1.8"), L("lion_roar", -10, .1, "chance=0.5 max=1.4")]),
        (r"^S_CHIMSPIT3$", [L("energy", -7, .1, "max=1.5"), L("eagle", -9, .1, "chance=0.6 max=1.4")]),
        (r"^S_CHIMSPIT4$", [L("fire_whoosh", -6, .1, "max=1.8"), L("dark_magic", -11, .1, "max=1.5")]),
        (r"^S_CHIMBREEZE1$", [L("fire_breath", -6, .06, "max=2.4"), L("hiss", -8, .08, "max=2")]),
        (r"^S_CHIMBREEZE2$", [L("fire_breath", -5, .06, "max=2.4"), L("lion_roar", -9, .08, "chance=0.6 max=2")]),
        (r"^S_CHIMBREEZE3$", [L("fire_breath", -6, .06, "max=2.4"), L("eagle", -8, .08, "max=2")]),
        (r"^S_CHIMBREEZE4$", [L("fire_breath", -3, .05, "max=3"), L("explosion", -10, .08, "chance=0.6 max=2.5"), L("beast", -9, .05, "max=3")]),
        (r"^S_CHIMPHIT1$", [L("slime", -5, .1, "max=1.2"), L("gore", -11, .1, "chance=0.5 max=1.2")]),
        (r"^S_CHIMPHIT2$", [L("explosion", -7, .1, "max=2.2"), L("fire_whoosh", -11, .1, "max=1.5")]),
        (r"^S_CHIMPHIT3$", [L("energy", -6, .1, "max=1.6"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_CHIMPAIN1$", [L("hiss", -5, .08, "max=2"), L("reptile", -7, .08, "max=2")]),
        (r"^S_CHIMPAIN2$", [L("lion_roar", -5, .08, "max=2.4")]),
        (r"^S_CHIMPAIN3$", [L("eagle", -5, .08, "max=2")]),
        (r"^S_CHIMPAIN4$", [L("beast", -5, .08, "max=2.4"), L("body_hit", -12, .1, "max=0.9")]),
        (r"^S_CHIMDEATH1$", [L("hiss", -3, .08, "max=2.4"), L("reptile", -5, .08, "max=2.4"), L("gore", -9, .1, "chance=0.8 max=1.6")]),
        (r"^S_CHIMDEATH2$", [L("lion_roar", -3, .06, "max=3"), L("gore", -8, .1, "chance=0.8 max=1.6")]),
        (r"^S_CHIMDEATH3$", [L("eagle", -3, .06, "max=2.6"), L("gore", -8, .1, "chance=0.8 max=1.6")]),
        (r"^S_CHIMDEATH4$", [L("beast", -2, .05, "max=5"), L("braam", -8, 0, "max=5"), L("gore", -8, .08, "max=2"),
                             L("explosion", -11, .05, "chance=0.6 max=3")]),
        (r"^S_CHIMJUMP[12]$", [L("heavy_thud", -4, .08, "max=1.4"), L("stone_impact", -9, .1, "max=1"), L("rockfall", -14, .1, "chance=0.3 max=2")]),
        (r"^S_CHIMHITFAR$", hit("beast", False)),
        (r"^S_CHIMHITCLOSE$", hit("beast", True)),
        (r"^S_CHIMBITE$", [L("bite", -5, .08, "max=1"), L("lion_roar", -10, .1, "chance=0.5 max=1.4"), L("body_hit", -10, .1, "max=0.9")]),
        (r"^S_CHIMROAR1$", [L("hiss", -3, .06, "max=3"), L("reptile", -5, .06, "max=3")]),
        (r"^S_CHIMROAR2$", [L("lion_roar", -2, .05, "max=5"), L("braam", -11, 0, "max=5")]),
        (r"^S_CHIMROAR3$", [L("eagle", -2, .05, "max=3"), L("wind_gust", -12, .05, "chance=0.5 max=3")]),
        (r"^S_CHIMROAR4$", roar("beast", L("lion_roar", -8, .05, "chance=0.5 max=5"))),
        (r"^S_ELVSTONEAB$", [L("stone_grind", -6, .05, "max=3")]),
        (r"^S_ELVSTONESTPAB$", [L("heavy_thud", -5, .05, "max=1.4"), L("stone_impact", -9, .05, "max=1")]),
    ],
    # ---------------------------------------------------------------- C5 Genie (djinn)
    "GENIE": [
        (r"^S_DJINNAWAKE$", roar("beast", L("dark_magic", -6, .05, "max=4"), L("wind_gust", -12, .05, "max=3"))),
        (r"^S_DJINNROAR$", roar("beast", L("dark_magic", -6, .05, "max=4"), L("wind_gust", -12, .05, "max=3"))),
        (r"^S_DJINNSWING[12]$", [L("swing_whoosh", -5, .1, "max=1"), L("heavy_whoosh", -8, .1, "max=1.2"), L("metal_impact", -13, .1, "chance=0.4 max=1.2")]),
        (r"^S_DJINNSPIT$", [L("energy", -6, .1, "max=1.6"), L("dark_magic", -10, .1, "max=1.5")]),
        (r"^S_DJINNBEAM$", [L("energy", -4, .06, "max=2.8"), L("dark_magic", -9, .06, "max=2.5"), L("thunder", -14, .06, "chance=0.4 max=2.5")]),
        (r"^S_DJINNWHIRL[12]$", [L("wind_gust", -3, .08, "max=3"), L("dark_magic", -10, .08, "max=2.5")]),
        (r"^S_DJINNPAIN$", [L("ethereal", -5, .08, "max=2.4"), L("beast", -9, .08, "max=2")]),
        (r"^S_DJINNDEATH$", [L("ethereal", -3, .05, "max=4"), L("glass", -6, .06, "max=2"), L("explosion", -7, .06, "max=3"),
                             L("magic_sparkle", -10, .05, "chance=0.7 max=2.5"), L("braam", -9, 0, "max=5")]),
        (r"^S_DJINNHIT$", [L("body_hit", -9, .1, "max=0.9"), L("ethereal", -13, .1, "chance=0.4 max=1.4")]),
        (r"^S_DJINNPHIT[1-4]$", [L("energy", -7, .1, "max=1.4"), L("stone_impact", -10, .1, "max=1")]),
    ],
    # ---------------------------------------------------------------- D5 Drider (bank SPIDER)
    "SPIDER": [
        (r"^S_DRIDGEN$", [L("insect", -4, .06, "max=3"), L("slime", -10, .06, "chance=0.5 max=1.5")]),
        (r"^S_DRIDTAUNT$", [L("insect", -4, .06, "max=2.6"), L("hiss", -7, .06, "max=2.6")]),
        (r"^S_DRIDROAR$", roar("insect", L("hiss", -6, .05, "max=3"))),
        (r"^S_DRIDATTACK[123]$", [L("swing_whoosh", -4, .1, "max=0.9"), L("body_hit", -11, .1, "chance=0.5 max=0.9")]),
        (r"^S_DRIDATTACK4$", [L("swing_whoosh", -5, .1, "max=1"), L("insect", -10, .1, "chance=0.5 max=1.4")]),
        (r"^S_DRIDATTACK5$", [L("slime", -6, .1, "max=1.2"), L("swing_whoosh", -9, .1, "max=0.9")]),
        (r"^S_DRIDATTACK6$", [L("spit", -5, .1, "max=0.8"), L("slime", -8, .1, "max=1.2"), L("hiss", -10, .1, "chance=0.5 max=1.4")]),
        (r"^S_DRIDATTACK[789]$", [L("heavy_whoosh", -5, .1, "max=1.2"), L("insect", -8, .1, "max=1.6")]),
        (r"^S_DRIDATTACK10$", [L("heavy_thud", -6, .08, "max=1.2"), L("body_hit", -8, .1, "max=0.9")]),
        (r"^S_DRIDATTACK11$", [L("heavy_whoosh", -7, .08, "max=1.4"), L("insect", -8, .08, "max=2"), L("step_stone", -9, .08, "max=0.55")]),
        (r"^S_DRIDSPLAT$", [L("slime", -4, .1, "max=1.4"), L("gore", -10, .1, "chance=0.5 max=1.2")]),
        (r"^S_DRIDPHIT$", [L("slime", -5, .1, "max=1.2"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_DRIDDEATH$", [L("insect", -2, .05, "max=3.2"), L("gore", -6, .08, "max=1.8"), L("slime", -8, .08, "max=1.4"),
                            L("braam", -9, 0, "max=4")]),
        (r"^S_DRIDHITFAR$", hit("insect", False)),
        (r"^S_DRIDHITCLOSE$", hit("insect", True)),
    ],
    # ---------------------------------------------------------------- K5 Plague Fiend
    "PBOSS": [
        (r"^S_PLGGEN$", roar("beast", L("slime", -8, .06, "max=2.5"))),
        (r"^S_PLGLAUGH$", [L("evil_laugh", -5, .05, "max=4"), L("beast", -8, .05, "max=3"), L("braam", -11, 0, "max=4")]),
        (r"^S_PLGREADY$", [L("beast", -5, .06, "max=2.5"), L("slime", -9, .06, "max=1.5")]),
        (r"^S_PLGATTCK[12]$", [L("bite", -4, .08, "max=1"), L("slime", -8, .1, "max=1.2"), L("body_hit", -10, .1, "max=0.9")]),
        (r"^S_PLGATTCK3$", [L("slime", -4, .08, "max=1.4"), L("spit", -8, .1, "max=0.8"), L("heavy_whoosh", -10, .1, "max=1")]),
        (r"^S_PLGPHIT3$", [L("slime", -4, .1, "max=1.4"), L("gore", -9, .1, "chance=0.6 max=1.2")]),
        (r"^S_PLGATTCK4$", [L("heavy_thud", -4, .08, "max=1.4"), L("slime", -8, .08, "max=1.4"), L("stone_impact", -10, .08, "max=1")]),
        (r"^S_PLGPHIT5$", [L("slime", -5, .1, "max=1.4"), L("stone_impact", -9, .1, "max=1")]),
        (r"^S_PLGATTCK5$", [L("heavy_whoosh", -4, .08, "max=1.4"), L("slime", -7, .08, "max=1.4")]),
        (r"^S_PLGATTCK8$", [L("slime", -4, .08, "max=1.8"), L("splash", -8, .08, "max=1.5")]),
        (r"^S_PLGATTCK9$", [L("wind_gust", -5, .06, "max=2.6"), L("slime", -6, .06, "max=2.4"), L("hiss", -9, .06, "max=2.4")]),
        (r"^S_PLGATTCK10$", [L("slime", -4, .08, "max=1.6"), L("heavy_whoosh", -8, .08, "max=1.2")]),
        (r"^S_PLGPAIN$", [L("beast", -5, .08, "max=2.4"), L("slime", -8, .08, "max=1.4")]),
        (r"^S_PLGHITFAR$", hit("beast", False)),
        (r"^S_PLGHITCLOSE$", hit("beast", True)),
        (r"^S_PLGDETH$", [L("beast", -2, .05, "max=5"), L("slime", -5, .06, "max=2.5"), L("gore", -6, .08, "max=2"),
                          L("braam", -9, 0, "max=5"), L("explosion", -12, .05, "chance=0.5 max=3")]),
    ],
    # ---------------------------------------------------------------- I5 Yeti
    "YETI": [
        (r"^S_YETIAVALANCHE$", [L("rockfall", -3, .05, "max=4.5"), L("wind_gust", -9, .05, "max=3"), L("ice", -9, .08, "chance=0.6 max=2.5")]),
        (r"^S_YETISTEP$", [L("heavy_thud", -4, .08, "max=1.2"), L("step_stone", -10, .08, "max=0.55"), L("ice", -14, .1, "chance=0.3 max=1")]),
        (r"^S_YETIPAIN$", [L("beast", -4, .08, "max=2.6"), L("body_hit", -12, .1, "max=0.9")]),
        (r"^S_YETIBLOW$", [L("frost", -3, .06, "max=3"), L("wind_gust", -7, .06, "max=3"), L("beast", -12, .06, "chance=0.5 max=2.5")]),
        (r"^S_YETIBLADES$", [L("ice", -4, .08, "max=2"), L("glass", -8, .08, "max=1.6"), L("heavy_thud", -8, .08, "max=1.2")]),
        (r"^S_YETIBALL$", [L("heavy_whoosh", -5, .1, "max=1.2"), L("beast", -10, .1, "chance=0.5 max=1.4")]),
        (r"^S_YETISWIPE$", [L("heavy_whoosh", -4, .1, "max=1.1"), L("body_hit", -9, .1, "max=0.9"), L("beast", -10, .1, "chance=0.4 max=1.4")]),
        (r"^S_YETISHATTER$", [L("ice", -2, .06, "max=3"), L("glass", -5, .06, "max=2.2"), L("rockfall", -11, .06, "chance=0.6 max=2.5")]),
        (r"^S_YETIGRAB$", [L("body_hit", -6, .08, "max=0.9"), L("beast", -7, .08, "max=1.6"), L("bone", -13, .1, "chance=0.4 max=1")]),
        (r"^S_YETIPHIT$", [L("ice", -6, .1, "max=1.6"), L("stone_impact", -9, .1, "max=1")]),
        (r"^S_YETIHITFAR$", [*hit("beast", False), L("frost", -18, .1, "chance=0.3 max=1.4")]),
        (r"^S_YETIHITCLOSE$", [*hit("beast", True), L("frost", -14, .1, "chance=0.3 max=1.4")]),
        (r"^S_YETIDEATH$", [L("beast", -2, .05, "max=5"), L("ice", -4, .06, "max=3"), L("glass", -7, .06, "max=2.2"),
                            L("rockfall", -8, .05, "max=3"), L("braam", -9, 0, "max=5")]),
        (r"^S_YETIROAR$", roar("beast", L("frost", -9, .05, "max=3"), L("rockfall", -14, .05, "chance=0.4 max=3"))),
        (r"^S_ICEBREAKY$", [L("ice", -5, .08, "max=2.4"), L("glass", -10, .1, "chance=0.5 max=1.4")]),
        (r"^S_ELVICEI5$", [L("ice", -8, .05, "max=2.5")]),
        (r"^S_ELVICESTPI5$", [L("ice", -7, .05, "max=1.4")]),
    ],
    # ---------------------------------------------------------------- J5 Wraith
    "WRAITH": [
        (r"^S_WRAITHENT$", [L("ethereal", -3, .05, "max=5"), L("braam", -8, 0, "max=5"), L("dark_magic", -10, .05, "max=3"),
                            L("wraith_pass", -11, .05, "max=3.5")]),
        (r"^S_WRAITHROAR$", [L("ethereal", -3, .05, "max=5"), L("braam", -8, 0, "max=5"), L("dark_magic", -10, .05, "max=3"),
                             L("wraith_pass", -11, .05, "chance=0.6 max=3")]),
        (r"^S_WRAITHDTH$", [L("ethereal", -2, .05, "max=5"), L("dark_magic", -6, .05, "max=3.5"), L("magic_sparkle", -10, .05, "chance=0.7 max=3"),
                            L("braam", -9, 0, "max=5"), L("choir", -12, 0, "chance=0.5 max=5")]),
        (r"^S_WRAPAIN$", [L("ethereal", -4, .08, "max=2.6")]),
        (r"^S_WRAIPHIT$", [L("dark_magic", -7, .1, "max=1.6"), L("energy", -10, .1, "max=1.2")]),
        (r"^S_WRAIHITFAR$", [L("body_hit", -14, .1, "max=0.9"), L("ethereal", -12, .1, "chance=0.5 max=1.4")]),
        (r"^S_WRAIHITCLOSE$", [L("body_hit", -9, .1, "max=0.9"), L("ethereal", -9, .1, "chance=0.5 max=1.4")]),
        (r"^S_WRAITHATK[12]$", [L("heavy_whoosh", -5, .1, "max=1.1"), L("ethereal", -10, .1, "chance=0.5 max=1.4")]),
        (r"^S_WRAITHATK3$", [L("heavy_whoosh", -4, .08, "max=1.6"), L("wind_gust", -9, .08, "max=2")]),
        (r"^S_WRAITHATK4$", [L("swing_whoosh", -4, .08, "max=1.1"), L("heavy_whoosh", -8, .08, "max=1.2"), L("metal_impact", -14, .1, "chance=0.4 max=1.2")]),
        (r"^S_WRAITHATK[56]$", [L("heavy_whoosh", -6, .08, "max=1.4"), L("ethereal", -10, .08, "chance=0.5 max=1.6")]),
        (r"^S_WRAITHATK7$", [L("swing_whoosh", -7, .1, "max=1"), L("dark_magic", -8, .1, "max=1.6")]),
        (r"^S_WRAITHATK8$", [L("energy", -6, .1, "max=1.4"), L("heavy_whoosh", -11, .1, "max=1")]),
        (r"^S_WRAITHATK9$", [L("hiss", -4, .08, "max=2"), L("reptile", -8, .08, "max=2")]),
        (r"^S_WRAITHATK10$", [L("dark_magic", -5, .08, "max=2"), L("energy", -8, .08, "max=1.6")]),
        (r"^S_WRAITHATK11$", [L("energy", -4, .08, "max=1.6"), L("thunder", -12, .08, "chance=0.5 max=2.5")]),
    ],
    # ---------------------------------------------------------------- G5 Lich: undead layers, not the old dragon ones
    "LICH": [
        (r"^S_LICHENT$", roar("undead", L("ethereal", -7, .05, "max=4"), L("rockfall", -10, .05, "chance=0.6 max=3"))),
        (r"^S_LICHROAR$", [L("undead", -2, .05, "max=5"), L("ethereal", -6, .05, "max=4"), L("braam", -9, 0, "max=5"), L("gore", -13, .08, "chance=0.4 max=1.6")]),
        (r"^S_LICHTNT$", [L("undead", -4, .06, "max=3"), L("evil_laugh", -9, .05, "chance=0.5 max=3.5")]),
        (r"^S_LICHDETH$", [L("undead", -2, .05, "max=5"), L("bone", -6, .08, "max=1.5"), L("gore", -7, .08, "max=2"),
                           L("ethereal", -7, .05, "max=4"), L("braam", -9, 0, "max=5")]),
        (r"^S_LICHPAIN$", [L("undead", -4, .08, "max=2.6"), L("ethereal", -10, .08, "chance=0.5 max=2")]),
        (r"^S_LICHHITFAR$", [L("body_hit", -12, .1, "max=0.9"), L("bone", -13, .1, "chance=0.5 max=1.2"), L("undead", -14, .1, "chance=0.4 max=1.4")]),
        (r"^S_LICHHITCLOSE$", [L("body_hit", -7, .1, "max=0.9"), L("bone", -9, .1, "chance=0.5 max=1.2"), L("undead", -9, .1, "chance=0.4 max=1.4")]),
        (r"^S_LICHATK1$", [L("heavy_whoosh", -4, .08, "max=1.3"), L("metal_impact", -11, .1, "chance=0.5 max=1.2")]),
        (r"^S_LICHATK2$", [L("heavy_whoosh", -5, .08, "max=1.3"), L("stone_impact", -8, .1, "max=1"), L("dark_magic", -12, .1, "chance=0.5 max=1.5")]),
        (r"^S_LICHATK3$", [L("heavy_thud", -4, .08, "max=1.4"), L("stone_impact", -8, .1, "max=1"), L("bone", -13, .1, "chance=0.4 max=1")]),
        (r"^S_LICHATK4$", [L("dark_magic", -6, .08, "max=2"), L("energy", -9, .08, "max=1.6")]),
        (r"^S_LICHPHIT$", [L("dark_magic", -7, .1, "max=1.6"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_LICHSPIT$", [L("dark_magic", -5, .08, "max=1.6"), L("spit", -8, .1, "max=0.8"), L("slime", -10, .1, "max=1.2")]),
        (r"^S_LICHMEAT$", [L("gore", -5, .08, "max=1.6"), L("body_hit", -9, .1, "max=0.9")]),
        (r"^S_LICHGRIP$", [L("bone", -6, .08, "max=1.2"), L("body_hit", -8, .1, "max=0.9")]),
        (r"^S_LICHCONJ$", [L("dark_magic", -3, .06, "max=3"), L("ethereal", -8, .06, "max=3"), L("energy", -10, .06, "max=2")]),
        (r"^S_LICHHAND$", [L("bone", -5, .08, "max=1.4"), L("undead", -9, .08, "max=1.6")]),
        (r"^S_LICHTHROW$", [L("heavy_whoosh", -5, .08, "max=1.2"), L("bone", -9, .1, "max=1.2")]),
        (r"^S_LICHCRACK$", [L("bone", -3, .08, "max=1.4"), L("body_hit", -9, .1, "max=0.9")]),
    ],
    # ---------------------------------------------------------------- E2 Skorne 1 (demon lord: demon voice, not dragon)
    "SKORNE1": [
        (r"^S_SKORN1GEN[123]$", [L("demon", -4, .06, "max=4"), L("braam", -9, 0, "max=5")]),
        (r"^S_SKORN1ROAR$", roar("demon", L("beast", -7, .05, "max=4"), L("thunder", -13, .05, "chance=0.5 max=4"))),
        (r"^S_SKORN1TAUNT$", [L("demon", -4, .06, "max=3"), L("evil_laugh", -8, .05, "max=4"), L("braam", -12, 0, "max=4")]),
        (r"^S_SKORN1DEATH$", [L("demon", -2, .05, "max=5"), L("explosion", -5, .06, "max=3"), L("rockfall", -8, .05, "max=3"),
                              L("gore", -9, .08, "max=2"), L("braam", -7, 0, "max=5"), L("choir", -11, 0, "max=6")]),
        (r"^S_SKORN1ATTCK1$", [L("heavy_whoosh", -4, .08, "max=1.2"), L("body_hit", -9, .1, "max=0.9"), L("demon", -11, .1, "chance=0.4 max=1.4")]),
        (r"^S_SKORN1ATTCK2$", [L("body_hit", -5, .08, "max=0.9"), L("bone", -10, .1, "chance=0.5 max=1"), L("demon", -9, .1, "max=1.6")]),
        (r"^S_SKORN1ATTCK3$", [L("energy", -4, .08, "max=1.8"), L("thunder", -10, .08, "chance=0.5 max=2.5")]),
        (r"^S_SKORN1ATTCK4$", [L("slime", -5, .08, "max=1.4"), L("dark_magic", -9, .08, "max=1.6"), L("spit", -10, .1, "chance=0.6 max=0.8")]),
        (r"^S_SKORN1ATTCK5$", [L("energy", -3, .06, "max=3"), L("dark_magic", -8, .06, "max=2.5")]),
        (r"^S_SKORN1ATTCK[67]$", [L("heavy_thud", -3, .08, "max=1.6"), L("rockfall", -8, .08, "max=2.5"), L("stone_impact", -8, .1, "max=1")]),
        (r"^S_SKORN1ATTCK8$", [L("fire_whoosh", -4, .08, "max=2"), L("lava", -9, .08, "max=2.5"), L("explosion", -12, .08, "chance=0.5 max=2.5")]),
        (r"^S_SKORN1ATTCK10$", [L("wings", -4, .08, "max=1.6"), L("heavy_whoosh", -6, .08, "max=1.4"), L("wind_gust", -10, .08, "max=2")]),
        (r"^S_SKORN1PHIT1$", [L("body_hit", -7, .1, "max=0.9"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_SKORN1PHIT2$", [L("energy", -7, .1, "max=1.4"), L("dark_magic", -10, .1, "max=1.4")]),
        (r"^S_SKORN1PHIT3$", [L("explosion", -8, .1, "max=2")]),
        (r"^S_SKORN1HITFAR$", [L("body_hit", -12, .1, "max=0.9"), L("demon", -14, .1, "chance=0.4 max=1.4"), L("braam", -14, .1, "max=1.4")]),
        (r"^S_SKORN1HITCLOS$", [L("body_hit", -7, .1, "max=0.9"), L("demon", -9, .1, "chance=0.4 max=1.4")]),
    ],
    # ---------------------------------------------------------------- F2 Skorne 2 (fire)
    "SKORNE2": [
        (r"^S_SKORN2GEN$", [L("demon", -4, .06, "max=4"), L("braam", -9, 0, "max=5"), L("fire_whoosh", -11, .06, "chance=0.6 max=2")]),
        (r"^S_SKORN2ROAR$", roar("demon", L("beast", -7, .05, "max=4"), L("fire_breath", -11, .05, "chance=0.6 max=4"))),
        (r"^S_SKORN2TAUNT$", [L("demon", -4, .06, "max=3"), L("evil_laugh", -8, .05, "max=4"), L("braam", -12, 0, "max=4")]),
        (r"^S_SKORN2DEATH$", [L("demon", -2, .05, "max=5"), L("explosion", -4, .06, "max=3"), L("fire_whoosh", -8, .06, "max=2"),
                              L("rockfall", -8, .05, "max=3"), L("braam", -7, 0, "max=5"), L("choir", -9, 0, "max=8")]),
        (r"^S_SKORN2ATTCK1$", [L("heavy_whoosh", -4, .08, "max=1.2"), L("body_hit", -9, .1, "max=0.9"), L("demon", -11, .1, "chance=0.4 max=1.4")]),
        (r"^S_SKORN2ATTCK2$", [L("body_hit", -5, .08, "max=0.9"), L("bone", -10, .1, "chance=0.5 max=1"), L("demon", -9, .1, "max=1.6")]),
        (r"^S_SKORN2ATTCK[34]$", [L("fire_whoosh", -4, .08, "max=1.8"), L("explosion", -11, .08, "chance=0.4 max=2"), L("demon", -12, .1, "chance=0.4 max=1.2")]),
        (r"^S_SKORN2ATTCK5$", [L("energy", -3, .06, "max=3"), L("dark_magic", -8, .06, "max=2.5")]),
        (r"^S_SKORN2ATTCK9$", [L("stone_impact", -4, .08, "max=1.2"), L("rockfall", -8, .08, "max=2.5"), L("heavy_thud", -9, .08, "max=1.2")]),
        (r"^S_SKORN2ATTCK10$", [L("wings", -4, .08, "max=1.6"), L("heavy_whoosh", -6, .08, "max=1.4"), L("wind_gust", -10, .08, "max=2")]),
        (r"^S_SKORN2ATTCK1[12]$", [L("fire_whoosh", -5, .08, "max=2"), L("dark_magic", -9, .08, "max=1.8")]),
        (r"^S_SKORN2ATTCK13$", [L("energy", -3, .06, "max=3"), L("thunder", -8, .06, "max=4"), L("magic_sparkle", -11, .06, "max=2.5")]),
        (r"^S_SKORN2PHIT1$", [L("body_hit", -7, .1, "max=0.9"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_SKORN2PHIT2$", [L("energy", -7, .1, "max=1.4"), L("dark_magic", -10, .1, "max=1.4")]),
        (r"^S_SKORN2PHIT3$", [L("explosion", -8, .1, "max=2"), L("fire_whoosh", -11, .1, "max=1.5")]),
        (r"^S_SKORN2HITFAR$", [L("body_hit", -12, .1, "max=0.9"), L("demon", -14, .1, "chance=0.4 max=1.4"), L("braam", -14, .1, "max=1.4")]),
        (r"^S_SKORN2HITCLOS$", [L("body_hit", -7, .1, "max=0.9"), L("demon", -9, .1, "chance=0.4 max=1.4")]),
    ],
    # ---------------------------------------------------------------- H4 Garm (stone gargoyle)
    "GARM": [
        (r"^S_GARMATK1$", [L("fire_whoosh", -4, .08, "max=1.8"), L("dark_magic", -8, .08, "max=1.8")]),
        (r"^S_GARMATK2$", [L("heavy_thud", -3, .08, "max=1.6"), L("stone_impact", -6, .08, "max=1.2"), L("rockfall", -9, .08, "max=2.5")]),
        (r"^S_GARMATK3$", [L("energy", -3, .06, "max=2.4"), L("thunder", -9, .06, "chance=0.6 max=3")]),
        (r"^S_GARMATK4$", [L("fire_whoosh", -5, .08, "max=1.8"), L("dark_magic", -8, .08, "max=1.8"), L("explosion", -12, .08, "chance=0.4 max=2")]),
        (r"^S_GARMATK5$", [L("dark_magic", -5, .08, "max=2"), L("energy", -8, .08, "max=1.6")]),
        (r"^S_GARMPAIN$", [L("demon", -5, .08, "max=2.4"), L("stone_impact", -10, .1, "max=1")]),
        (r"^S_GARMROAR$", [L("demon", -2, .05, "max=5"), L("stone_grind", -8, .05, "max=3"), L("braam", -8, 0, "max=5")]),
        (r"^S_GARMTAUNT$", [L("demon", -4, .06, "max=3"), L("stone_grind", -10, .06, "max=3"), L("braam", -12, 0, "max=4")]),
        (r"^S_GARMDETH$", [L("rockfall", -2, .05, "max=4"), L("stone_impact", -4, .06, "max=1.6"), L("explosion", -6, .06, "max=3"),
                           L("demon", -4, .05, "max=4"), L("braam", -8, 0, "max=5"), L("choir", -11, 0, "max=8")]),
        (r"^S_GARMPHIT$", [L("explosion", -8, .1, "max=2"), L("stone_impact", -9, .1, "max=1")]),
        (r"^S_GARMHITFAR$", [L("stone_impact", -9, .1, "max=1"), L("heavy_thud", -12, .1, "max=1")]),
        (r"^S_GARMHITCLOSE$", [L("stone_impact", -5, .1, "max=1"), L("heavy_thud", -8, .1, "max=1"), L("demon", -12, .1, "chance=0.3 max=1.4")]),
        (r"^S_GARM3GEN$", [L("demon", -4, .06, "max=4"), L("braam", -9, 0, "max=5")]),
    ],
}
# The key a boss drops (S_BOSSKEYA..K in each boss bank).
for _rules in BOSS_DESIGN.values():
    _rules.append((r"^S_BOSSKEY[A-K]$", KEY))

# Cues that exist only on the host: raised by the boss move tap in runtime/sound_engine.cpp (SoundEngine::boss_tap) when a
# boss enters a ROAR / TAUNT move that has no sound in the arcade data. Not in the sound index, so not in boss_cues.json.
SYNTHETIC = {
    "DRAGON": {"S_DRGROAR": "host cue: START / TAUNT / ROAR move (silent in the arcade data)"},
    "CHIMERA": {"S_CHIMROAR1": "host cue: snake head ROAR move (record 3)", "S_CHIMROAR2": "host cue: lion head ROAR move (record 2)",
                "S_CHIMROAR3": "host cue: eagle head ROAR move (record 1)", "S_CHIMROAR4": "host cue: body ROAR move (record 0)"},
    "GENIE": {"S_DJINNROAR": "host cue: TAUNT / ROAR move (START already plays S_DJINNAWAKE)"},
    "YETI": {"S_YETIROAR": "host cue: TAUNT / ROAR move"},
    "WRAITH": {"S_WRAITHROAR": "host cue: TAUNT / ROAR move (ROARFX has sound slot NULLFX)"},
}

# Moves the tap watches (boss, bank, moves, host cue, voice layers); the other bosses have roar cues of their own.
SILENT_MOVES = [
    ("Dragon", "DRAGON", "START (animation ROAR), TAUNT, ROAR", "DRAGON/S_DRGROAR", "dragon + braam (+ fire_breath)"),
    ("Chimera", "CHIMERA", "ROAR of the body and of each head", "CHIMERA/S_CHIMROAR1..4 (snake, lion, eagle, body)", "hiss+reptile / lion_roar / eagle / beast"),
    ("Genie", "GENIE", "TAUNT, ROAR (START plays S_DJINNAWAKE)", "GENIE/S_DJINNROAR", "beast + dark_magic + wind_gust"),
    ("Yeti", "YETI", "TAUNT, ROAR", "YETI/S_YETIROAR", "beast + frost"),
    ("Wraith", "WRAITH", "TAUNT, ROAR (ROARFX sound slot NULLFX)", "WRAITH/S_WRAITHROAR", "ethereal + braam + dark_magic"),
]


def boss_layers(bank, name):
    """Layers for a boss-bank cue, or None when this design has no rule for it."""
    for pat, layers in BOSS_DESIGN.get(bank, []):
        if re.match(pat, name):
            return layers
    return None


# What each cue is for, from the per-boss reports (critter WAD effect and move names; "string order" = slot pairing read
# from the WAD, not run-verified). Cues not listed are shared voice/legendary-weapon/arena cues of the bank.
NOTES = {
    "DRAGON": {"S_DRGBREEZ": "fire breath (BREATH*, FBREATH*; seen, 16 plays/130 s)", "S_DRGSPIT": "fireball launch (FBALL*; seen)",
               "S_DRGPHIT": "fireball impact (FBALL_EXP; seen)", "S_DRGTALON": "claw swipe (CLAWL/R; seen)", "S_DRGWING": "wing flap (FLAP; seen)",
               "S_DRGDEATH": "death", "S_DRGHITFAR": "hit, far (seen)", "S_DRGHITCLOSE": "hit, close", "S_DRGPAIN": "pain",
               "S_FIREHOLE2": "arena lava vent (45 plays/130 s)", "S_GENKILLB6": "generator destroyed (arena)", "S_BOSSKEYB": "boss key"},
    "CHIMERA": {"S_CHIMSPIT1": "acid ball launch, snake head", "S_CHIMSPIT2": "fire ball launch, lion head", "S_CHIMSPIT3": "eagle ball launch",
                "S_CHIMSPIT4": "extra launch slot (string order)", "S_CHIMBREEZE1": "snake fire breath", "S_CHIMBREEZE2": "lion fire breath",
                "S_CHIMBREEZE3": "eagle fire breath", "S_CHIMBREEZE4": "SUPER fire breath (SUPERFIREFX)", "S_CHIMPHIT1": "acid ball impact",
                "S_CHIMPHIT2": "fire ball impact", "S_CHIMPHIT3": "eagle ball impact", "S_CHIMPAIN1": "pain, snake", "S_CHIMPAIN2": "pain, lion",
                "S_CHIMPAIN3": "pain, eagle", "S_CHIMPAIN4": "pain, body", "S_CHIMDEATH1": "snake head dies (STUMPS)", "S_CHIMDEATH2": "lion head dies (STUMPL)",
                "S_CHIMDEATH3": "eagle head dies (STUMPE)", "S_CHIMDEATH4": "body death (seen)", "S_CHIMJUMP1": "jump / stomp (STEPL+JUMPL)",
                "S_CHIMJUMP2": "jump / stomp (STEPR+JUMPR)", "S_CHIMHITFAR": "hit, far (seen)", "S_CHIMHITCLOSE": "hit, close", "S_CHIMBITE": "bite (lion, snake)",
                "S_BOSSKEYA": "boss key (seen)"},
    "GENIE": {"S_DJINNAWAKE": "wake-up roar on START (seen once)", "S_DJINNSWING1": "scimitar swing (CLAW1A)", "S_DJINNSWING2": "scimitar swing (CLAW2L/R)",
              "S_DJINNSPIT": "eye beam launch (EYEBEAM0)", "S_DJINNBEAM": "eye beam (EYEBEAM2)", "S_DJINNWHIRL1": "whirlwind", "S_DJINNWHIRL2": "whirlwind",
              "S_DJINNPAIN": "pain", "S_DJINNDEATH": "death, shatters into shards", "S_DJINNHIT": "hit", "S_DJINNPHIT1": "beam / projectile impact",
              "S_DJINNPHIT2": "beam / projectile impact", "S_DJINNPHIT3": "beam / projectile impact", "S_DJINNPHIT4": "beam / projectile impact",
              "S_BOSSKEYC": "boss key"},
    "SPIDER": {"S_DRIDGEN": "idle / generator", "S_DRIDTAUNT": "taunt", "S_DRIDATTACK1": "whip melee (ATTACK1-3)", "S_DRIDATTACK2": "whip melee",
               "S_DRIDATTACK3": "whip melee", "S_DRIDATTACK4": "attack 4",
               "S_DRIDATTACK5": "web ball", "S_DRIDATTACK6": "spit ball", "S_DRIDATTACK7": "lunge (ATTACK7)", "S_DRIDATTACK8": "lunge (ATTACK8)",
               "S_DRIDATTACK9": "lunge (ATTACK9)", "S_DRIDATTACK10": "kick back", "S_DRIDATTACK11": "charge / charge mad", "S_DRIDDEATH": "death",
               "S_DRIDPHIT": "projectile impact", "S_DRIDHITFAR": "hit, far", "S_DRIDHITCLOSE": "hit, close", "S_DRIDSPLAT": "web / spit splat",
               "S_DRIDROAR": "roar", "S_BOSSKEYD": "boss key"},
    "PBOSS": {"S_PLGGEN": "idle / generator (seen)", "S_PLGATTCK1": "bite (ATCK2)", "S_PLGATTCK2": "bite", "S_PLGATTCK3": "acid fireball (FBALL)",
              "S_PLGATTCK4": "stomp", "S_PLGATTCK5": "tentacle sweep", "S_PLGATTCK8": "spray L/R", "S_PLGATTCK9": "breath", "S_PLGATTCK10": "attack 10",
              "S_PLGLAUGH": "laugh / taunt (seen)", "S_PLGPHIT3": "acid ball impact", "S_PLGPHIT5": "stomp impact", "S_PLGPAIN": "pain",
              "S_PLGHITFAR": "hit, far (seen)", "S_PLGHITCLOSE": "hit, close", "S_PLGREADY": "ready", "S_PLGDETH": "death", "S_BOSSKEYK": "boss key"},
    "YETI": {"S_YETIAVALANCHE": "avalanche (ATTACK8FXB)", "S_YETISTEP": "stomp (ATTACK4)", "S_YETIPAIN": "pain", "S_YETIBLOW": "frost breath (ATTACK3)",
             "S_YETIBLADES": "ice blades / pound (ATTACK12)", "S_YETIBALL": "rock throw (ATTACK8)", "S_YETISWIPE": "swipe L/R (ATTACK5/6)",
             "S_YETISHATTER": "death shatter (DEATHFX)", "S_YETIGRAB": "grab (ATTACK11)", "S_YETIPHIT": "projectile impact", "S_YETIHITFAR": "hit, far",
             "S_YETIHITCLOSE": "hit, close; claws/smacks", "S_YETIDEATH": "death", "S_BOSSKEYI": "boss key",
             "S_ICEBREAKY": "arena ice breaking (seen)"},
    "WRAITH": {"S_WRAITHATK1": "swipe L/R (ATK1/2)", "S_WRAITHATK3": "blender", "S_WRAITHATK4": "spinblade", "S_WRAITHATK5": "stretch R/L",
               "S_WRAITHATK7": "web / palm throw", "S_WRAITHATK8": "pecker shot", "S_WRAITHATK9": "snakes", "S_WRAITHATK10": "green ball (GBALL)",
               "S_WRAITHATK11": "bolt", "S_WRAPAIN": "pain", "S_WRAITHENT": "entry (GENFX)", "S_WRAITHDTH": "death (DEATHFX)", "S_WRAIPHIT": "projectile impact",
               "S_WRAIHITFAR": "hit, far", "S_WRAIHITCLOSE": "hit, close", "S_BOSSKEYJ": "boss key"},
    "LICH": {"S_LICHATK1": "axe swings (ATTACK1,2,3,5)", "S_LICHATK2": "forward axe / poke / spike", "S_LICHATK3": "stomp (ATTACK9)", "S_LICHATK4": "attack 4",
             "S_LICHPAIN": "pain", "S_LICHROAR": "roar (ROARFX; seen)", "S_LICHTNT": "taunt", "S_LICHDETH": "death", "S_LICHENT": "entry from the grave (seen)",
             "S_LICHSPIT": "spit (string order)", "S_LICHMEAT": "meat (string order)", "S_LICHGRIP": "grip (string order)", "S_LICHCONJ": "conjure (string order)",
             "S_LICHHAND": "hand (string order)", "S_LICHTHROW": "throw (string order)", "S_LICHCRACK": "crack (string order)", "S_LICHPHIT": "projectile impact",
             "S_LICHHITFAR": "hit, far (seen)", "S_LICHHITCLOSE": "hit, close", "S_BOSSKEYG": "boss key"},
    "SKORNE1": {"S_SKORN1GEN1": "arena generator", "S_SKORN1GEN2": "arena generator", "S_SKORN1GEN3": "arena generator", "S_SKORN1ROAR": "roar (ROARFX)",
                "S_SKORN1TAUNT": "taunt", "S_SKORN1DEATH": "death (BOSSDEATHFX)", "S_SKORN1ATTCK1": "claw", "S_SKORN1ATTCK2": "grab", "S_SKORN1ATTCK3": "electric ball x3",
                "S_SKORN1ATTCK4": "acid ball x3", "S_SKORN1ATTCK5": "eye beam", "S_SKORN1ATTCK6": "stomp left", "S_SKORN1ATTCK7": "stomp right",
                "S_SKORN1ATTCK8": "fountain", "S_SKORN1ATTCK10": "wing attack", "S_SKORN1PHIT1": "grab hit", "S_SKORN1PHIT2": "eye beam hit",
                "S_SKORN1PHIT3": "projectile impact", "S_SKORN1HITFAR": "hit, far (seen)", "S_SKORN1HITCLOS": "hit, close", "S_ROCKBREAKE": "arena rocks (seen)"},
    "SKORNE2": {"S_SKORN2GEN": "summons", "S_SKORN2ROAR": "roar", "S_SKORN2TAUNT": "taunt", "S_SKORN2DEATH": "death (BOSSDEATHFX, BOSSDTHFX2)",
                "S_SKORN2ATTCK1": "claw", "S_SKORN2ATTCK2": "grab", "S_SKORN2ATTCK3": "fire ball x3 left", "S_SKORN2ATTCK4": "fire ball right",
                "S_SKORN2ATTCK5": "eye beam", "S_SKORN2ATTCK9": "ground spikes", "S_SKORN2ATTCK10": "wing attack", "S_SKORN2ATTCK11": "attack 11 (string order)",
                "S_SKORN2ATTCK12": "attack 12 (string order)", "S_SKORN2ATTCK13": "large light (BOSSATK13FX)", "S_SKORN2PHIT1": "grab hit",
                "S_SKORN2PHIT2": "eye beam hit", "S_SKORN2PHIT3": "projectile impact", "S_SKORN2HITFAR": "hit, far", "S_SKORN2HITCLOS": "hit, close",
                "S_ROCKBREAKF2": "arena rocks (seen)"},
    "GARM": {"S_GARMATK1": "head fireball (ATCK1)", "S_GARMATK2": "stomp, left hand (ATCK2)", "S_GARMATK3": "zap L/R (ATCK3)", "S_GARMATK4": "fireballs L/R (ATCK4)",
             "S_GARMATK5": "attack 5 (string order)", "S_GARMPAIN": "pain", "S_GARMROAR": "roar", "S_GARMTAUNT": "taunt / start", "S_GARMDETH": "death",
             "S_GARMPHIT": "projectile impact", "S_GARMHITFAR": "hit, far", "S_GARMHITCLOSE": "hit, close", "S_GARM3GEN": "arena generator"},
}
