r"""Generate the gothic sound design map (audio overhaul phase 3).

    python -I tools/audio/library_index.py
    python -I tools/audio/build_sound_map.py

Reads build/audio_library_index.json and docs/audio/sound_catalogue.json and writes
tools/audio/maps/sound_design.map (loaded by the player when Sound design = Enhanced) and
docs/audio/SOUND_DESIGN.md (every pool with the files it chose, for review by ear).

The design is a set of POOLS (library queries: words that must or may appear in a file's path, words that rule it
out, a duration window) and DESIGNS (game sound name patterns -> layers drawn from pools). Selection is
deterministic: files are scored by matched words, source quality and duration fit, and the best N are taken.
"""
import argparse, json, pathlib, re, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import boss_design  # boss bank cue rules and fixed pools (boss audio)

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOSS_CUES = ROOT / "docs/audio/boss_cues.json"
BOSS_DOC = ROOT / "docs/audio/BOSS_AUDIO.md"
MAP = ROOT / "tools/audio/maps/sound_design.map"
DOC = ROOT / "docs/audio/SOUND_DESIGN.md"

# Never wanted for a dark-fantasy game (matched against path words).
BANNED = set("""cartoon toon comedy comic funny cute boing squeaky scifi sci fi laser gun pistol rifle shotgun car cars vehicle
truck motorcycle motor engine train plane airplane aircraft jet helicopter phone telephone ringtone typewriter ui interface
button menu click notification robot robotic anime schoolgirl police detective officer christmas xylophone kalimba
traffic city urban crowd walla music song guitar piano beep glitch computer digital radio tv television office
toy quadcopter drone_ barbershop casino swimming volleyball hotel saxophone velcro thermometer advert announcer
fart burp kiss baby infographics retro chiptune chip motorcycles kawasaki aerojet jet climbing carabiner
wheelbarrow swatter downshifter striking""".split())  # striking: an Ogg Opus bell the decoder cannot read

POOLS = {
    # name: (need_any_groups, want words, exclude words, (min_s, max_s), n)
    "stone_impact": ([["stone", "rock", "concrete", "brick", "rubble", "debris", "boulder", "pebble", "mining"],
                      ["impact", "hit", "smash", "crash", "break", "crumble", "hits", "slam", "thud", "drop"]],
                     "heavy debris crumble dark", "step footstep footsteps walk metal", (.12, 1.6), 8),
    "wood_impact": ([["wood", "wooden", "plank", "crate", "barrel", "log", "timber"],
                     ["impact", "hit", "smash", "break", "knock", "crash", "splinter", "hits", "snap", "destroy"]],
                    "heavy break splinter smash", "step footstep footsteps creak door metal blood squelch splat", (.12, 1.8), 8),
    "metal_impact": ([["metal", "metallic", "sword", "steel", "iron", "anvil", "shield", "blade", "armor", "armour"],
                      ["impact", "hit", "clash", "clang", "strike", "hits", "ring", "slam"]],
                     "sword clash resonant heavy blade", "step footstep footsteps", (.12, 2.2), 8),
    "body_hit": ([["punch", "flesh", "body", "gore", "meat", "squelch", "stab", "splat", "punches", "slap", "fight"]],
                 "punch body impact heavy flesh", "kiss clap applause metal swing", (.08, 1.2), 8),
    "gore": ([["gore", "splat", "splatter", "squish", "blood", "guts", "flesh", "squelch", "gore_", "dismember", "gib"]],
             "gore splat heavy wet", "", (.12, 1.8), 8),
    "bone": ([["bone", "bones", "skeleton", "skull"], ["crack", "snap", "crunch", "break", "rattle", "hit", "fall"]],
             "bone crack snap", "", (.08, 1.5), 6),
    "swing_whoosh": ([["whoosh", "swoosh", "swish", "swing", "woosh", "whip", "swipe"]],
                     "swing blade sword fast melee", "fire glass water car impact hit hits attack", (.1, .9), 8),
    "heavy_whoosh": ([["whoosh", "swing", "woosh", "swoosh", "swish"]], "heavy deep big large melee weapon",
                     "fire glass car impact hit ice break shatter debris", (.25, 1.8), 8),
    "fire_whoosh": ([["fire", "flame", "fireball", "burn", "blaze", "flames"],
                     ["whoosh", "burst", "woosh", "ignite", "blast", "swoosh", "ball", "torch", "breath"]],
                    "fireball whoosh burst deep", "extinguish putting water volcano lava", (.2, 2.2), 8),
    "explosion": ([["explosion", "explode", "explodes", "boom", "detonation", "explosions"]],
                  "explosion heavy debris big", "firework fireworks gun magic swoosh lava volcano gasoline fireball arrow burning", (.5, 3.5), 8),
    "rockfall": ([["rockfall", "rocks", "rubble", "debris", "avalanche", "landslide", "crumble", "collapse", "rock"],
                  ["fall", "falling", "collapse", "crumble", "debris", "avalanche", "slide", "rumble", "crash"]],
                 "rockfall rubble collapse heavy", "explosion metal", (.6, 4.5), 6),
    "stone_grind": ([["stone", "rock", "slab", "concrete", "boulder", "crypt", "tomb"],
                     ["grind", "drag", "slide", "scrape", "friction", "door", "move", "moving", "sliding", "dragging"]],
                    "heavy grind slide door", "step footstep metal wheelbarrow drop", (.5, 4.0), 6),
    "chain": ([["chain", "chains"]], "heavy rattle drag iron", "door spell arcane gear lock", (.3, 3.5), 8),
    "metal_mech": ([["winch", "crank", "gear", "gears", "mechanism", "ratchet", "lever", "latch", "pulley", "cog"]],
                   "heavy mechanism winch crank", "clock tape spring counting clockwork wire", (.2, 3.0), 8),
    "heavy_thud": ([["thud", "thump", "slam", "heavy", "boom"], ["impact", "door", "drop", "land", "thud", "hit", "slam"]],
                   "heavy thud deep low", "step footstep orc creature gore splat blood sword bell electric shockwave", (.2, 1.8), 8),
    "ice": ([["ice", "frozen", "glacier", "icy"], ["crack", "crush", "break", "shatter", "snap", "impact", "crushed", "cracking", "block"]],
            "crack break shatter heavy", "dry squeak", (.2, 3.0), 8),
    "wood_creak": ([["creak", "creaking", "creaks", "rope", "squeak"]], "wood wooden door creak old", "metal", (.4, 3.0), 8),
    "gate": ([["gate", "portcullis", "drawbridge", "door", "doors"], ["open", "opening", "close", "closing", "slam", "creak", "heavy", "iron"]],
             "heavy iron gate creak castle wooden", "car fridge", (.6, 4.5), 8),
    "splash": ([["splash", "splashes", "plunge", "water"], ["splash", "impact", "drop", "plunge", "splashes", "dive"]],
               "splash water impact", "rain bubble", (.2, 2.0), 8),
    "step_stone": ([["footstep", "footsteps", "step", "steps", "walk", "walking"],
                    ["stone", "rock", "concrete", "gravel", "dirt", "cobblestone", "tile", "ground"]],
                   "boot heavy stone", "snow water wood grass carpet monster metal", (.08, .55), 10),
    "step_wood": ([["footstep", "footsteps", "step", "steps"], ["wood", "wooden", "plank", "floor"]], "boot", "leaves", (.08, .55), 8),
    "step_metal": ([["footstep", "footsteps", "step", "steps"], ["metal", "metallic", "iron", "grate"]], "boot", "", (.08, .55), 8),
    "step_water": ([["footstep", "footsteps", "step", "steps", "wade", "wading"], ["water", "puddle", "mud", "wet", "splash"]], "", "gravel leaves snow", (.1, .8), 8),
    "lava": ([["lava", "magma", "bubbling", "bubble", "bubbles", "boil", "boiling", "volcano", "volcanic", "cauldron", "mud"]],
             "lava bubbling boiling volcano", "underwater aquarium", (.6, 4.0), 6),
    "thunder": ([["thunder", "lightning", "thunderclap", "storm"]], "thunder crack clap boom close", "rain hail window", (1.0, 8.0), 6),
    "bells": ([["bell", "bells", "church"]], "church bell tower toll large", "door doorbell bicycle shop small", (2.0, 12.0), 6),
    "magic_sparkle": ([["magic", "spell", "shimmer", "sparkle", "enchant", "enchantment", "chime", "twinkle", "magical", "fairy"]],
                      "magic shimmer enchantment light", "dark evil fire drone sword", (.3, 2.5), 8),
    "dark_magic": ([["magic", "spell", "evil", "dark", "curse", "ethereal", "sinister", "spellbound", "presence", "occult"]],
                   "evil dark spell magic", "shimmer sparkle fairy bright light chimes icicles", (.5, 3.5), 8),
    "energy": ([["energy", "power", "arc", "electric", "zap", "charge", "lightning", "spark", "surge"]],
               "arc power energy charge", "", (.3, 2.5), 8),
    "coins": ([["coin", "coins", "gold", "treasure", "jingle", "loot"]], "coins gold treasure pile", "", (.2, 1.6), 8),
    "keys": ([["key", "keys"]], "keys jingle ring", "keyboard", (.2, 1.4), 6),
    "potion": ([["potion", "bottle", "cork", "gulp", "drink", "drinking", "pour", "sip", "elixir"]], "potion cork gulp bottle", "", (.2, 1.8), 8),
    "arrow": ([["arrow", "arrows", "bow"], ["whoosh", "shot", "fly", "release", "twang", "by", "flyby", "shoot", "fire", "impact", "hit"]],
              "arrow whoosh bow", "", (.1, 1.2), 8),
    "bite": ([["bite", "chomp", "crunch", "chew", "eat", "eating", "munch", "snap"]], "bite chomp crunch", "apple chip carrot transition whip explosion shaker", (.1, 1.2), 8),
    # Creatures
    "orc": ([["orc", "goblin", "humanoid", "grunt", "monster", "creature", "brute", "barbarian", "warrior"],
             ["death", "die", "dying", "pain", "hurt", "attack", "yell", "roar", "growl", "scream", "grunt", "effort"]],
            "orc goblin monster growl death pain", "female girl woman baby child fire whoosh", (.25, 2.6), 10),
    "beast": ([["troll", "ogre", "giant", "beast", "monster", "bear", "large", "werewolf", "lion", "tiger"],
               ["growl", "roar", "death", "pain", "grunt", "groan", "snarl", "howl", "menacing"]],
              "beast monster roar growl deep", "female cat small horse fire whoosh pig", (.3, 3.2), 10),
    "undead": ([["zombie", "undead", "ghoul", "groan", "moan", "mummy", "corpse", "dead"]],
               "zombie undead groan moan", "female ice metal", (.3, 3.2), 10),
    "ethereal": ([["ghost", "ghostly", "ethereal", "spirit", "wail", "specter", "spectre", "phantom", "whisper", "whistle", "entity", "banshee"]],
                 "ghost ethereal wail entity death", "door male", (.4, 3.2), 10),
    "reptile": ([["lizard", "reptile", "raptor", "hatchling", "hiss", "hissing", "snake", "dinosaur", "rept"]],
                "hiss reptile raptor lizard", "lava volcano egg", (.2, 2.6), 8),
    "insect": ([["insect", "insectoid", "spider", "scorpion", "bug", "bugs", "chitter", "insc", "mandible"]],
               "insect insectoid spider attack", "cricket ambience meadow bee bees bumblebee flies cicada grasshopper", (.2, 2.6), 8),
    "demon": ([["demon", "demonic", "hell", "evil", "possessed", "beast", "devil", "infernal"],
               ["growl", "roar", "death", "scream", "laugh", "pain", "snarl", "voice", "vocal"]],
              "demon demonic growl roar", "female", (.3, 3.2), 10),
    "dragon": ([["dragon", "rex", "dinosaur", "roar", "monster", "beast", "giant", "herbivore"], ["roar", "growl", "bellow", "rex", "roars"]],
               "dragon roar rex huge large", "small cat pig", (1.0, 6.0), 8),
    "slime": ([["slime", "gooey", "goo", "squish", "splat", "mud", "gurgle", "gurgling", "aquatic", "ooze", "blob"]],
              "slime goo gurgling squish", "", (.2, 2.2), 8),
    "rat": ([["rat", "rats", "mouse", "mice", "squeak", "rodent"]], "rat squeak", "toy wings wing wood", (.2, 1.6), 6),
    "wings": ([["wing", "wings", "flap", "flapping", "flutter", "bat", "bats"]], "wing flap bat", "vocal death feeding buzz", (.2, 1.6), 8),
    "evil_laugh": ([["laugh", "laughing", "laughs", "cackle"]], "evil witch maniacal creepy villain monster demon", "female baby", (.6, 4.5), 6),
    "braam": ([["braam", "bram", "boom", "booms", "trailer", "downer", "drop", "impact"]], "braam dark epic huge trailer boom", "fireworks water gore ice splat spring wire item", (1.0, 7.0), 6),
}

# Creature families: game sound name stem -> (voice pools, extra layer pool or None).
FAMILIES = [
    (r"^(GRUNT|KGRUN|HGRUN|JGRUN|HGRN|JGRN|MINER)", ["orc"], None),
    (r"^(TROLL|PLG)", ["beast"], None),
    (r"^(ZOM|FMUMMY|MUMMY)", ["undead"], None),
    (r"^SKE", ["undead"], "bone"),
    (r"^(LIZ|ELIZ|SNAK)", ["reptile"], None),
    (r"^SCORP", ["insect"], None),
    (r"^(DEMON|FDEMON)", ["demon"], None),
    (r"^FKNIGHT", ["orc"], "metal_impact"),
    (r"^FTRENT", ["beast"], "wood_impact"),
    (r"^BLOB", ["slime"], None),
    (r"^(SORC|MAG)", ["ethereal"], "dark_magic"),
    (r"^(LICH|DRG|DRAGON|BLEGW)", ["dragon"], None),
    (r"^SKORN", ["dragon"], "braam"),
    (r"^RAT", ["rat"], None),
]


def design(bank, name):
    """Layers for one game sound: list of (pool, mode, gain_db, pitch_var, options)."""
    n = name[2:] if name.startswith("S_") else name
    far = n.endswith("FAR") or "FAR" in n[-4:]
    fg = -5 if far else 0
    for pat, voices, extra in FAMILIES:
        if re.match(pat, n):
            if "DIE" in n:
                L = [(voices[0], "layer", -4 + fg, .08, "max=2.6"), ("gore", "layer", -9 + fg, .1, "chance=0.75 max=1.4")]
            elif "HIT" in n:
                L = [("body_hit", "layer", -7 + fg, .1, "max=0.9"), (voices[0], "layer", -9 + fg, .1, "chance=0.4 max=1.4")]
            elif "BITE" in n or "EAT" in n:
                L = [("bite", "layer", -6 + fg, .08, "max=1"), (voices[0], "layer", -10 + fg, .1, "chance=0.5 max=1.4")]
            elif "ROAR" in n or "ENT" in n or "LAUGH" in n or "GEN" in n:
                L = [(voices[0], "layer", -3, .05, "max=5"), ("braam", "layer", -9, 0, "max=5")]
            else:
                L = [(voices[0], "layer", -6 + fg, .08, "max=2.4")]
            if extra and ("DIE" in n or "HIT" in n):
                L.append((extra, "layer", -9 + fg, .1, "max=1.4"))
            return L
    rules = [
        (r"^WEAPONHITSTON$", [("stone_impact", "replace", -2, .1, "max=1.2")]),
        (r"^WEAPONHITWOOD$", [("wood_impact", "replace", -2, .1, "max=1.2")]),
        (r"^WEAPONHITMETA$", [("metal_impact", "replace", -2, .1, "max=1.5")]),
        (r"^WEAPONHITREVE$", [("heavy_thud", "layer", -6, .1, "max=1"), ("body_hit", "layer", -9, .1, "max=0.8")]),
        (r"^RICOCHET$", [("metal_impact", "replace", -7, .15, "max=1")]),
        (r"^STEP(ROCK|STAIR)\d", [("step_stone", "replace", -10, .07, "max=0.5")]),
        (r"^STEPWOOD\d", [("step_wood", "replace", -10, .07, "max=0.5")]),
        (r"^STEPMET\d", [("step_metal", "replace", -10, .07, "max=0.5")]),
        (r"^STEPWATER\d", [("step_water", "replace", -9, .07, "max=0.7")]),
        (r"^ELVSTONESTP", [("heavy_thud", "replace", -5, .05, "max=1.4"), ("stone_impact", "layer", -9, .05, "max=1")]),
        (r"^ELVSTONE", [("stone_grind", "replace", -6, .05, "max=3")]),
        (r"^ELVCHAINSTP", [("metal_impact", "replace", -7, .05, "max=1.4")]),
        (r"^ELVCHAIN", [("chain", "replace", -5, .05, "max=3")]),
        (r"^ELVMETSTP", [("metal_impact", "replace", -7, .05, "max=1.4")]),
        (r"^ELVMET", [("metal_mech", "replace", -6, .05, "max=3")]),
        (r"^ELVICESTP", [("ice", "replace", -7, .05, "max=1.4")]),
        (r"^ELVICE", [("ice", "replace", -8, .05, "max=2.5")]),
        (r"^ELVROPESTP", [("heavy_thud", "replace", -7, .05, "max=1.2")]),
        (r"^ELVROPE", [("wood_creak", "replace", -6, .05, "max=3")]),
        (r"^GENKILL", [("explosion", "layer", -4, .08, "max=3"), ("rockfall", "layer", -9, .05, "max=2.5"),
                       ("dark_magic", "layer", -10, .05, "chance=0.6 max=2")]),
        (r"^GENDAM", [("stone_impact", "layer", -6, .1, "max=1"), ("dark_magic", "layer", -12, .1, "chance=0.4 max=1.5")]),
        (r"^BARREL_WOOD", [("wood_impact", "replace", -4, .08, "max=1.5")]),
        (r"^(BARREL_GAS|BARREL_EXPLO|MINECAREXPLO|SUICIDE_BOMB)", [("explosion", "replace", -3, .08, "max=3")]),
        (r"^LOBBER_BOMB$", [("explosion", "layer", -8, .12, "max=2")]),
        (r"^ROCK(FALL|BREAK)", [("rockfall", "replace", -5, .08, "max=3"), ("stone_impact", "layer", -8, .1, "max=1")]),
        (r"^EXITFLAME$", [("fire_whoosh", "replace", -5, .06, "max=2")]),
        (r"^LAVA", [("lava", "replace", -6, .06, "max=2.5")]),
        (r"^(SPLASH)$", [("splash", "replace", -6, .1, "max=1.5")]),
        (r"^THNDERSTRM$", [("thunder", "replace-2d", -4, .05, "max=7")]),
        (r"^CHBELLS$", [("bells", "replace-2d", -5, 0, "max=9")]),
        (r"^CHEST$", [("wood_creak", "replace", -7, .05, "max=1.6"), ("metal_mech", "layer", -10, .05, "max=1")]),
        (r"^SECRETWALL$", [("stone_grind", "replace", -4, .05, "max=3.5")]),
        (r"^GATE", [("gate", "replace", -5, .05, "max=3.5")]),
        (r"^FLAP$", [("wings", "layer", -8, .1, "max=1")]),
        (r"^SORTHROW$", [("swing_whoosh", "layer", -12, .12, "chance=0.85 max=0.7")]),
        (r"^SORTURBO", [("heavy_whoosh", "layer", -6, .08, "max=1.4"), ("energy", "layer", -9, .08, "max=1.5")]),
        (r"^(FBALL|SFIRE|ENEMYFIREBALL|BREATHFIRE)", [("fire_whoosh", "replace", -5, .1, "max=2")]),
        (r"^THUNDERHAMMER$", [("thunder", "layer", -4, .05, "max=4"), ("metal_impact", "layer", -6, .05, "max=1.4")]),
        (r"^(SUPERSHOT|TURBODEFENSE)$", [("energy", "layer", -6, .08, "max=1.6")]),
        (r"^(3WAYAXE|5WAYAXE|ENEMYAXE)$", [("heavy_whoosh", "layer", -7, .1, "max=1")]),
        (r"^ENEMYARROW$", [("arrow", "layer", -8, .1, "max=1")]),
        (r"^FLYERBALL$", [("dark_magic", "layer", -9, .1, "max=1.6")]),
        (r"^(AMULET|PICKUPMAGIC|PICKUPSPECIAL|PICKUPRUNE)", [("magic_sparkle", "layer-2d", -9, .05, "max=2")]),
        (r"^PICKUPKEY$", [("keys", "layer-2d", -8, .05, "max=1.2")]),
        (r"^POTION\d$", [("potion", "layer-2d", -8, .05, "max=1.6")]),
        (r"^PICKUPSHIELD$", [("metal_impact", "layer-2d", -10, .05, "max=1.2")]),
        (r"^PKUP(BRONZE|SILVER|GOLD)", [("coins", "layer-2d", -8, .05, "max=1.4")]),
        (r"^PLYRDMG\d?$", [("body_hit", "layer", -8, .1, "max=0.8")]),
        (r"^PLAYERDIES$", [("gore", "layer", -6, .05, "max=1.6"), ("braam", "layer-2d", -10, 0, "max=4")]),
        (r"^(SCORPBITE|SOREAT|SOREATSFX)$", [("bite", "layer", -7, .1, "max=1")]),
        (r"^CLOWNLAF$", [("evil_laugh", "layer", -12, .05, "chance=0.5 max=3")]),
    ]
    for pat, L in rules:
        if re.match(pat, n):
            return L
    return []


LONG_OK = {"dark_magic", "ethereal", "bells", "thunder", "lava", "braam", "magic_sparkle", "stone_grind", "chain",
           "metal_mech", "gate", "wood_creak", "explosion", "rockfall", "dragon", "demon", "beast", "undead"}


REALM_NAMES = {1: "castle", 2: "mountain", 3: "desert", 4: "forest", 5: "cathedral", 6: "hell", 7: "town",
               8: "battlefield", 9: "ice", 10: "dream", 11: "sky", 12: "secret"}
OGA_AMB = "opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_"
AMBIENCE = [  # (realm, gain_db, files)
    (1, -10, ["opengameart/ambience/loopable-dungeon-ambience/dungeon_ambient_1_0.ogg", "mixkit/ambience/damp-cavern-ambience.wav"]),
    (1, -18, ["99sounds/water-sounds/99Sounds Water Sounds/WATRDrip_Fast Dripping Water 01_SLK_WATERSOUNDS.wav",
              "bigsoundbank/cave_ambience_drips/cave-1-s2135.flac"]),
    (1, -19, ["bigsoundbank/wind/wind-from-inside-1-s1714.flac"]),
    (2, -11, ["sonniss/2026/344 Audio - Extreme Winds Vol. 1/WINDDsgn_EXT, Eye Of The Storm_344 Audio_Extreme Winds Vol 1.wav",
              OGA_AMB + "Weather_Mountain_Peak.mp3"]),
    (2, -20, ["bigsoundbank/wind/whistling-of-the-wind-2-s0155.wav"]),
    (3, -11, [OGA_AMB + "Weather_Desert_Wind.mp3", "mixkit/ambience/desert-ambience.wav"]),
    (3, -20, ["opengameart/superpowers-assets-sound-effects/sound effects/western-fps-2d/desert-ambience.ogg"]),
    (4, -11, [OGA_AMB + "Forest_Enviroments_Spooky_Forest.mp3", "mixkit/ambience/scary-woods-at-night.wav",
              OGA_AMB + "Forest_Enviroments_Forest_Night.mp3"]),
    (4, -19, ["sonniss/2026/Epic Stock Media - Strange Game Ambient Loops 3/DSGNSynth_Dark Loop Mystic Forest Tonal Steady Synth_ESM_SGA3.wav"]),
    (5, -12, ["bigsoundbank/wind/wind-from-inside-2-s1715.flac"]),
    (5, -21, ["wikimedia/chant_choir/KevinMacLeod_-_Gregorian_Chant.ogg", "wikimedia/chant_choir/GloriaGregorianChant.ogg"]),
    (5, -20, ["mixkit/cinematic/creepy-organ-drone.wav"]),
    (6, -10, ["opengameart/ghost/horror-sound-effects-library/Ambience_Hell_00.wav",
              "opengameart/ghost/horror-sound-effects-library/Ambience_Hell_01.wav",
              "opengameart/ghost/horror-sound-effects-library/Ambience_Hell_02.wav"]),
    (6, -16, ["mixkit/ambience/bubbling-volcano-lava.wav"]),
    (6, -19, ["sonniss/2026/344 Audio - Haunting Ambiences Vol. 5/FIRECrkl_Fire Crackling, Popping, Witch's Cauldron_344 Audio_Haunting Ambiences Vol 5.wav"]),
    (7, -12, ["bigsoundbank/wind/strong-wind-and-trees-1-s1450.flac", "bigsoundbank/night_forest_ambience/night-after-rain-s0621.wav"]),
    (7, -22, ["sonniss/2026/Ivo Vicic - Church Bells/25 Church Bells, Far Distance, Rural Soundscape Distant, Hills Ridge, Spring 02.wav"]),
    (8, -11, ["mixkit/ambience/evil-storm-atmosphere.wav"]),
    (8, -18, ["sonniss/2026/344 Audio - Ghostly Presences Vol. 1/AMBDsgn_Evil Spell Ambience_344 Audio_Ghostly Presences.wav"]),
    (9, -11, [OGA_AMB + "Weather_Winter_Wind.mp3", "archive_org/cold-winter-wind-sound-effect/Cold-winter-wind-sound-effect.mp3"]),
    (9, -19, ["sonniss/2026/Alexander Kopeikin - 100 kHz Designed Ice/ice, movement, ice drift, ice field cracking up, initial, wide-001.wav"]),
    (10, -12, ["sonniss/2026/Alexander Kopeikin - Emotion and Magic/magic, drone, tension, spellbound, evanescence-002.wav"]),
    (10, -19, ["opengameart/ghost/ghostly-humming/ghostly_humming.ogg"]),
    (11, -12, ["bigsoundbank/wind/whistling-of-the-wind-1-s0147.wav", "bigsoundbank/wind/wind-s0595.flac"]),
    (11, -21, ["bigsoundbank/wind/masts-whistling-1-s2443.flac"]),
    (12, -14, ["mixkit/ambience/cinematic-suspense-ambience.wav"]),
    ("default", -14, ["opengameart/ambience/dark-ambient-1/dark_ambient.wav"]),
]


def words(entry):
    return set(entry["tags"])


def choose(index, spec, long_ok=False):
    need, want, excl, (lo, hi), n = spec
    want, excl = set(want.split()), set(excl.split()) | BANNED
    scored = []
    for e in index:
        w = words(e)
        if w & excl or not all(w & set(g) for g in need):
            continue
        s = e["seconds"]
        if s < lo or s > (240 if long_ok else hi * 6):  # long files are allowed; the rule's max= trims them
            continue
        score = 3 * sum(len(w & set(g)) > 0 for g in need) + 2 * len(w & want) + e["rank"] * 0.6
        score -= 0.4 * max(0.0, (s - hi) / hi)  # prefer files that already fit the window
        if e["rate"] >= 44100: score += 0.5
        scored.append((score, e["path"], e))
    scored.sort(key=lambda t: (-t[0], t[1]))
    picked, seen_dirs, seen_stems = [], {}, set()
    for score, path, e in scored:
        stem = re.sub(r"[^a-z0-9]", "", path.rsplit("/", 1)[-1].rsplit(".", 1)[0].lower())
        if stem in seen_stems:  # the same recording in another format
            continue
        d = path.rsplit("/", 1)[0]
        if seen_dirs.get(d, 0) >= max(2, n // 3):  # spread picks across packs
            continue
        seen_dirs[d] = seen_dirs.get(d, 0) + 1
        seen_stems.add(stem)
        picked.append(e)
        if len(picked) >= n:
            break
    return picked


BOSS_ORDER = ["DRAGON", "CHIMERA", "GENIE", "SPIDER", "PBOSS", "YETI", "WRAITH", "LICH", "SKORNE1", "SKORNE2", "GARM"]


def write_boss_doc(boss, cat, pools):
    """docs/audio/BOSS_AUDIO.md: every boss-bank cue with its arcade role, logged plays and the designed layers."""
    logged = {(s["bank"], s["name"]): s for s in cat["sounds"]}
    doc = ["# Boss audio", "",
           "Generated by `tools/audio/build_sound_map.py` from `docs/audio/boss_cues.json` (`tools/audio/boss_cues.py`, read from the "
           "game sound index `/audio/aud_data.rom`), the rules in `tools/audio/boss_design.py` and the per-boss reports in `docs/bosses/`. "
           "Names and ids only, never audio. A cue is keyed `BANK/NAME` in `tools/audio/maps/sound_design.map`; every boss rule is a "
           "layer over the arcade sample, so arcade timing is untouched. Pools are listed in `SOUND_DESIGN.md`; the boss-only pools "
           "(`lion_roar`, `eagle`, `hiss`, `spit`, `wind_gust`, `frost`, `fire_breath`, `wraith_pass`, `glass`, `choir`) are defined in `boss_design.py`.", "",
           "`plays` counts calls in the logged runs behind `sound_catalogue.md` (most boss fights were never logged; the 2026-11-28 boss "
           "reviews list the plays they saw, marked `seen`). `layers` shows pool (gain dB).", ""]
    total = designed = 0
    for bank in BOSS_ORDER:
        info = boss[bank]
        doc += [f"## {info['boss']} ({info['level']}, bank `{bank}` = 0x{info['bank_no']:02X}, `{info['critter_wad']}.wad`, boss type 0x{info['boss_type']:02X})", "",
                "| cue | id | plays | role | layers |", "| --- | --- | ---: | --- | --- |"]
        for c in info["cues"]:
            name = c["name"]
            if "VOX" in name or name == "S_ENDVOX":
                continue  # narrator lines (defeat, rune, continue, 4 keys)
            note = boss_design.NOTES.get(bank, {}).get(name, "")
            layers = boss_design.boss_layers(bank, name)
            if layers is None and (bank, name) in logged:
                layers = design(bank, name)
            plays = logged.get((bank, name), {}).get("count", 0)
            total += 1
            if layers:
                designed += 1
                txt = ", ".join(f"{p} ({g})" for p, _, g, _, _ in layers if pools.get(p))
            else:
                txt = "original only"
            doc.append(f"| {name} | 0x{c['id']:08X} | {plays} | {note or 'shared cue of the bank (not a boss attack)'} | {txt} |")
        for name, note in boss_design.SYNTHETIC.get(bank, {}).items():
            layers = boss_design.boss_layers(bank, name)
            total += 1
            designed += bool(layers)
            txt = ", ".join(f"{p} ({g})" for p, _, g, _, _ in layers if pools.get(p))
            doc.append(f"| {name} | host | 0 | {note} | {txt} |")
        doc.append("")
    doc += ["## Silent moves", "",
            "These moves have no cue in the arcade data (`NULLFX` or no sound slot), so the arcade game is silent there and the sound map alone "
            "cannot add anything: the sound engine reacts to `AudioPlaySound` events. The host-side boss move tap adds the cue "
            "(`SoundEngine::boss_tap` in `runtime/sound_engine.cpp`, `host` rows above):", "",
            "| boss | watched moves | host cue | voice layers |", "| --- | --- | --- | --- |"]
    doc += [f"| {a} | {c} | {d} | {e} |" for a, _, c, d, e in boss_design.SILENT_MOVES]
    doc += ["",
            "How it works: on every `SoundEngine::update` (once per DCS PCM block, where the engine already reads guest RAM) the tap checks "
            "boss level in play (`0x8021CC00` = 0x400F, no bank load, level type `0x8021D16C` in 0x1E..0x28, `G_BOSS_FIGHT` `0x8021D168` = "
            "`0x80236990`). It reads the boss critter record(s) (stride 0x288; Chimera records 0..3 = body, eagle, lion, snake head): "
            "`CRT_MOVE` int16 at +0x100 indexes the type record's move table (`type+0x100`, 0x80 bytes per move, name at +8, count at "
            "`type+0xEC`); `CRT_MOVE_USED` (+0x1AC, float per move = game time of its last use) detects a restart of the same move. "
            "A cue fires when the move index changes, or the use time of the current move advances by more than 0.25 s, and the move name "
            "matches the table in `SoundEngine::boss_cue` (ROAR/TAUNT, plus START for the Dragon). The first sight of a fight only "
            "learns the state. The cue plays at the boss (`record + 0x30`, followed while it moves plausibly) and never touches the "
            "game: guest RAM is only read. `SoundEngine::trigger(bank, name, pos, pos_addr, game_time)` is the public entry point; "
            "`GDL_BOSS_CUE_LOG=path` logs every raised cue, `boss_cues` is in the `GDL_SOUND_ENGINE_STATS` line. Test: "
            "`tests/sound_boss_tap_tests.cpp`.", "",
            f"{designed} of {total} non-narration boss-bank cues have layers."]
    BOSS_DOC.write_text("\n".join(doc) + "\n", encoding="utf-8", newline="\n")


def main():
    global MAP, DOC, BOSS_DOC
    ap = argparse.ArgumentParser(description="Generate the sound design map and its review document.")
    ap.add_argument("--map-out", help="write the map here instead of tools/audio/maps/sound_design.map (scratch builds)")
    ap.add_argument("--doc-out", help="write the review document here instead of docs/audio/SOUND_DESIGN.md")
    ap.add_argument("--boss-doc-out", help="write the boss audio catalogue here instead of docs/audio/BOSS_AUDIO.md")
    args = ap.parse_args()
    if args.map_out: MAP = pathlib.Path(args.map_out)
    if args.doc_out: DOC = pathlib.Path(args.doc_out)
    if args.boss_doc_out: BOSS_DOC = pathlib.Path(args.boss_doc_out)
    index = json.loads((ROOT / "build/audio_library_index.json").read_text(encoding="utf-8"))
    cat = json.loads((ROOT / "docs/audio/sound_catalogue.json").read_text(encoding="utf-8"))
    pools = {name: choose(index, spec, name in LONG_OK | boss_design.LONG_OK)
             for name, spec in {**POOLS, **boss_design.EXTRA_POOLS}.items()}
    by_rel = {e["path"].split("/sfx/", 1)[-1]: e for e in index}
    for name, files in boss_design.FIXED_POOLS.items():
        missing_fixed = [f for f in files if f not in by_rel]
        if missing_fixed:
            print("MISSING FIXED POOL FILES:", name, *missing_fixed, sep="\n  ")
        pools[name] = [by_rel[f] for f in files if f in by_rel]
    rel = lambda p: "../../../" + p
    lines = ["# Gothic sound design map. Generated by tools/audio/build_sound_map.py; edit the generator, not this file.",
             "# KEY MODE GAIN_DB PITCH_VAR [OPTIONS] FILE... (docs/audio/SOUND_ENGINE.md)", "master_gain_db -3", ""]
    designed, untouched = [], []
    # Boss banks: every cue of the sound index, logged or not (tools/audio/boss_cues.py), designed by boss_design.
    boss = json.loads(BOSS_CUES.read_text(encoding="utf-8"))["banks"]
    logged = {(s["bank"], s["name"]) for s in cat["sounds"]}
    static = [{"bank": b, "name": c["name"], "id_hex": f"0x{c['id']:08X}", "count": 0, "category": "boss"}
              for b, v in boss.items() for c in v["cues"] if (b, c["name"]) not in logged]
    static += [{"bank": b, "name": n, "id_hex": "host", "count": 0, "category": "boss"}
               for b, names in boss_design.SYNTHETIC.items() for n in names]
    for s in sorted(cat["sounds"] + static, key=lambda s: (s["bank"], s["name"])):
        if not s["bank"] or not s["name"]:
            continue
        layers = boss_design.boss_layers(s["bank"], s["name"]) if s["bank"] in boss else None
        if layers is None and s["category"] != "boss":
            layers = design(s["bank"], s["name"])
        if not layers:
            if s["category"] != "boss":  # silent boss-bank cues (narration, legendary weapon) are not catalogue sounds
                untouched.append(s)
            continue
        key = f"{s['bank']}/{s['name']}"
        used = []
        for pool, mode, gain, pv, opts in layers:
            files = pools.get(pool, [])
            if not files:
                continue
            used.append(pool)
            quoted = " ".join(f'"{rel(f["path"])}"' for f in files)
            lines.append(f"{key} {mode} {gain} {pv} {opts} {quoted}")
        if used:
            designed.append((s, [f"{u} ({m})" for u, m in zip(used, [l[1] for l in layers if pools.get(l[0])])]))
    lines += ["", "# Ambience beds per realm (in play only; 2.5 s crossfades): ambience REALM GAIN_DB [max=S] FILE..."]
    lib = ROOT / "third_party/audio_library/sfx"
    missing = []
    for realm, gain, files in AMBIENCE:
        ok = [f for f in files if (lib / f).exists()]
        missing += [f for f in files if f not in ok]
        if ok:
            label = REALM_NAMES.get(realm, realm) if realm != "default" else "default"
            lines.append(f"ambience {realm} {gain} max=24 " + " ".join(f'"../../../third_party/audio_library/sfx/{f}"' for f in ok)
                         + f"  # {label}")
    if missing:
        print("MISSING AMBIENCE FILES:", *missing, sep="\n  ")
    MAP.parent.mkdir(parents=True, exist_ok=True)
    MAP.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    doc = ["# Sound design", "", "Generated by `tools/audio/build_sound_map.py` (pools and designs live there). The player loads",
           "`tools/audio/maps/sound_design.map` when Settings > Audio > Sound design is Enhanced.", "",
           f"{len(designed)} game sounds designed ({sum(s['count'] for s, _ in designed)} of "
           f"{sum(s['count'] for s in cat['sounds'])} logged plays); {len(untouched)} keep only the original "
           "(narrator, music, menus, coins, character voices and a few unidentified sounds).", "", "## Pools", ""]
    for name, files in pools.items():
        doc.append(f"### {name} ({len(files)})")
        doc += [f"- `{f['path'].split('/sfx/', 1)[-1]}` ({f['seconds']:.1f} s, {f['source']})" for f in files] or ["- (no match)"]
        doc.append("")
    doc += ["## Ambience", "", "| realm | gain | beds |", "| --- | ---: | --- |"]
    doc += [f"| {REALM_NAMES.get(r, r)} | {g} dB | {'; '.join(f.rsplit('/', 1)[-1] for f in fs)} |" for r, g, fs in AMBIENCE]
    doc += ["", "## Designed sounds", "", "| sound | plays | layers |", "| --- | ---: | --- |"]
    doc += [f"| {s['bank']}/{s['name']} | {s['count']} | {', '.join(u)} |" for s, u in sorted(designed, key=lambda t: -t[0]['count'])]
    DOC.write_text("\n".join(doc) + "\n", encoding="utf-8", newline="\n")
    write_boss_doc(boss, cat, pools)
    empty = [k for k, v in pools.items() if not v]
    print(f"{len(designed)} sounds designed, {len(untouched)} untouched, {len(lines) - 4} rules -> {MAP}")
    print("pool sizes:", " ".join(f"{k}:{len(v)}" for k, v in pools.items()))
    if empty: print("EMPTY POOLS:", " ".join(empty))


if __name__ == "__main__":
    main()
