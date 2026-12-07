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
import argparse, fnmatch, json, pathlib, re, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import boss_cues    # full ROM sound index reader (/audio/aud_data.rom)
import boss_design  # boss bank cue rules and fixed pools (boss audio)
from footsteps import pools as footstep_pools  # tools/audio/footsteps/pools.py
import importlib.util as _ilu
_spec = _ilu.spec_from_file_location("combat_pools", pathlib.Path(__file__).resolve().parent / "combat/pools.py")
combat = _ilu.module_from_spec(_spec); _spec.loader.exec_module(combat)  # explosions, gore, creature deaths (combat/README.md)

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
wheelbarrow swatter downshifter striking casket handle riverbed""".split())  # Ogg Opus files the Vorbis decoder cannot read

POOLS = {
    # name: (need_any_groups, want words, exclude words, (min_s, max_s), n)
    "stone_impact": ([["stone", "rock", "concrete", "brick", "rubble", "debris", "boulder", "pebble", "mining"],
                      ["impact", "hit", "smash", "crash", "break", "crumble", "hits", "slam", "thud", "drop"]],
                     "heavy debris crumble dark", "step footstep footsteps walk metal", (.12, 1.6), 14),
    "wood_impact": ([["wood", "wooden", "plank", "crate", "barrel", "log", "timber"],
                     ["impact", "hit", "smash", "break", "knock", "crash", "splinter", "hits", "snap", "destroy"]],
                    "heavy break splinter smash", "step footstep footsteps creak door metal blood squelch splat", (.12, 1.8), 10),
    "metal_impact": ([["metal", "metallic", "sword", "steel", "iron", "anvil", "shield", "blade", "armor", "armour"],
                      ["impact", "hit", "clash", "clang", "strike", "hits", "ring", "slam"]],
                     "sword clash resonant heavy blade", "step footstep footsteps arrow target tire file", (.12, 2.2), 10),
    "body_hit": ([["punch", "flesh", "body", "gore", "meat", "squelch", "stab", "splat", "punches", "slap", "fight"]],
                 "punch body impact heavy flesh", "kiss clap applause metal swing rip arm", (.08, 1.2), 16),
    "gore": ([["gore", "splat", "splatter", "squish", "blood", "guts", "flesh", "squelch", "gore_", "dismember", "gib"]],
             "gore splat heavy wet", "", (.12, 1.8), 8),
    "bone": ([["bone", "bones", "skeleton", "skull"], ["crack", "snap", "crunch", "break", "rattle", "hit", "fall"]],
             "bone crack snap", "", (.08, 1.5), 8),
    "swing_whoosh": ([["whoosh", "swoosh", "swish", "swing", "woosh", "whip", "swipe"]],
                     "swing blade sword fast melee", "fire glass water car impact hit hits attack whip snap clank wobble drop sliding", (.1, .9), 14),
    "heavy_whoosh": ([["whoosh", "swing", "woosh", "swoosh", "swish"]], "heavy deep big large melee weapon",
                     "fire glass car impact hit ice break shatter debris scrape metallic firecracker trapped call response gulpy", (.25, 1.8), 12),
    "fire_whoosh": ([["fire", "flame", "fireball", "burn", "blaze", "flames"],
                     ["whoosh", "burst", "woosh", "ignite", "blast", "swoosh", "ball", "torch", "breath"]],
                    "fireball whoosh burst deep", "extinguish putting water volcano lava", (.2, 2.2), 10),
    "explosion": ([["explosion", "explode", "explodes", "boom", "detonation", "explosions"]],
                  "explosion heavy debris big", "firework fireworks gun magic swoosh lava volcano gasoline fireball arrow burning wizard woosh far away", (.5, 3.5), 10),
    "rockfall": ([["rockfall", "rocks", "rubble", "debris", "avalanche", "landslide", "crumble", "collapse", "rock"],
                  ["fall", "falling", "collapse", "crumble", "debris", "avalanche", "slide", "rumble", "crash"]],
                 "rockfall rubble collapse heavy", "explosion metal", (.6, 4.5), 8),
    "stone_grind": ([["stone", "rock", "slab", "concrete", "boulder", "crypt", "tomb"],
                     ["grind", "drag", "slide", "scrape", "friction", "door", "move", "moving", "sliding", "dragging"]],
                    "heavy grind slide door", "step footstep metal wheelbarrow drop", (.5, 4.0), 6),
    "chain": ([["chain", "chains"]], "heavy rattle drag iron", "door spell arcane gear lock", (.3, 3.5), 10),
    "metal_mech": ([["winch", "crank", "gear", "gears", "mechanism", "ratchet", "lever", "latch", "pulley", "cog"]],
                   "heavy mechanism winch crank", "clock tape spring counting clockwork wire", (.2, 3.0), 10),
    "heavy_thud": ([["thud", "thump", "slam", "heavy", "boom"], ["impact", "door", "drop", "land", "thud", "hit", "slam"]],
                   "heavy thud deep low", "step footstep orc creature gore splat blood sword bell electric shockwave", (.2, 1.8), 10),
    "ice": ([["ice", "frozen", "glacier", "icy"], ["crack", "crush", "break", "shatter", "snap", "impact", "crushed", "cracking", "block"]],
            "crack break shatter heavy", "dry squeak", (.2, 3.0), 10),
    "wood_creak": ([["creak", "creaking", "creaks", "rope", "squeak"]], "wood wooden door creak old", "metal costal marina docks pier floor ice", (.4, 3.0), 8),
    "gate": ([["gate", "portcullis", "drawbridge", "door", "doors"], ["open", "opening", "close", "closing", "slam", "creak", "heavy", "iron"]],
             "heavy iron gate creak castle wooden", "car fridge microwave fridge", (.6, 4.5), 10),
    "splash": ([["splash", "splashes", "plunge", "water"], ["splash", "impact", "drop", "plunge", "splashes", "dive"]],
               "splash water impact", "rain bubble coinsplash coin slime", (.2, 2.0), 8),
    "gore_splat": ([["gore", "splat", "splatter", "squish", "squelch", "blood", "guts", "viscera", "flesh", "meat"]],
                   "gore viscera splat squelch wet blood heavy", "metal sword wood door drip bones cracks", (.1, 1.6), 14),
    "gore_drip": ([["blood", "gore", "splat", "squish", "slime", "water", "drip", "drop", "wet"],
                   ["splat", "squelch", "drip", "drop", "splash", "spill", "slime", "wet"]],
                  "blood spill splat squelch drip", "rainstorm ambience loop ocean waterfall bass jump footstep towel sword", (.06, .75), 8),
    "wolf": ([["wolf", "dog", "hound", "canine", "beast"],
              ["growl", "snarl", "bark", "howl", "bite", "wolf", "roar", "pain", "death"]],
             "wolf growl snarl hound", "horse cat pig bird singing deer sika rut", (.15, 2.6), 8),
    "death_whistle": ([["death", "whistle", "aztec", "wraith", "ghost", "banshee", "reaper", "shriek", "ethereal"],
                       ["whistle", "shriek", "wail", "scream", "presence", "entity", "ghostly"]],
                      "aztec death whistle shriek wail sinister", "door train police referee hmn male", (.3, 4.0), 8),
    "waterfall": ([["waterfall", "water", "river", "stream", "cascade", "rapids"],
                   ["waterfall", "river", "stream", "flow", "rushing", "cascade", "pour"]],
                  "waterfall river rushing", "drip toilet sink underwater mountains", (.8, 6.0), 6),
    "clock": ([["clock", "tick", "tock", "ticking", "pendulum", "chime", "watch"]],
              "clock tick ticking antique", "alarm digital loop bpm bell", (.2, 2.5), 6),
    "wind": ([["wind", "gust", "howl", "howling", "breeze", "storm", "gale"]],
             "wind howl gust eerie dark", "chime bell plamen loop percussion dogs dog breathing rain window", (.6, 5.0), 6),
    "birds_bats": ([["crow", "raven", "vulture", "bat", "bats", "hawk", "eagle", "bird", "wings"],
                    ["caw", "crow", "raven", "bat", "flap", "wing", "screech", "cry"]],
                   "crow raven bat screech", "chicken rooster duck parrot mouse buzz feeding", (.2, 2.5), 8),
    "lava": ([["lava", "magma", "bubbling", "bubble", "bubbles", "boil", "boiling", "volcano", "volcanic", "cauldron", "mud"]],
             "lava bubbling boiling volcano", "underwater aquarium quenching slime", (.6, 4.0), 6),
    "thunder": ([["thunder", "lightning", "thunderclap", "storm"]], "thunder crack clap boom close", "rain hail window electric shockwave static crackles", (1.0, 8.0), 6),
    "bells": ([["bell", "bells", "church"]], "church bell tower toll large", "door doorbell bicycle shop small", (2.0, 12.0), 6),
    "magic_sparkle": ([["magic", "spell", "shimmer", "sparkle", "enchant", "enchantment", "chime", "twinkle", "magical", "fairy"]],
                      "magic shimmer enchantment light", "dark evil fire drone sword zap electro earth", (.3, 2.5), 8),
    "dark_magic": ([["magic", "spell", "evil", "dark", "curse", "ethereal", "sinister", "spellbound", "presence", "occult"]],
                   "evil dark spell magic", "shimmer sparkle fairy bright light chimes icicles fire healing", (.5, 3.5), 10),
    "energy": ([["energy", "power", "arc", "electric", "zap", "charge", "lightning", "spark", "surge"]],
               "arc power energy charge", "up", (.3, 2.5), 8),
    "coins": ([["coin", "coins", "gold", "treasure", "jingle", "loot"]], "coins gold treasure pile", "", (.2, 1.6), 10),
    "keys": ([["key", "keys"]], "keys jingle ring", "keyboard", (.2, 1.4), 6),
    "potion": ([["potion", "bottle", "cork", "gulp", "drink", "drinking", "pour", "sip", "elixir"]], "potion cork gulp bottle", "champagne sparkling drinking", (.2, 1.8), 10),
    "arrow": ([["arrow", "arrows", "bow"], ["whoosh", "shot", "fly", "release", "twang", "by", "flyby", "shoot", "fire", "impact", "hit"]],
              "arrow whoosh bow", "", (.1, 1.2), 8),
    "bite": ([["bite", "chomp", "crunch", "chew", "eat", "eating", "munch", "snap"]], "bite chomp crunch", "apple chip carrot transition whip explosion shaker", (.1, 1.2), 8),
    # Creatures
    "orc": ([["orc", "goblin", "humanoid", "grunt", "monster", "creature", "brute", "barbarian", "warrior"],
             ["death", "die", "dying", "pain", "hurt", "attack", "yell", "roar", "growl", "scream", "grunt", "effort"]],
            "orc goblin monster growl death pain", "female girl woman baby child fire whoosh sea", (.25, 2.6), 12),
    "beast": ([["troll", "ogre", "giant", "beast", "monster", "bear", "large", "werewolf", "lion", "tiger"],
               ["growl", "roar", "death", "pain", "grunt", "groan", "snarl", "howl", "menacing"]],
              "beast monster roar growl deep", "female cat small horse fire whoosh pig demon", (.3, 3.2), 12),
    "undead": ([["zombie", "undead", "ghoul", "groan", "moan", "mummy", "corpse", "dead"]],
               "zombie undead groan moan", "female ice metal screeching breath", (.3, 3.2), 12),
    "ethereal": ([["ghost", "ghostly", "ethereal", "spirit", "wail", "specter", "spectre", "phantom", "whisper", "whistle", "entity", "banshee"]],
                 "ghost ethereal wail entity death", "door male ambiance ambience output blood drip", (.4, 3.2), 10),
    "reptile": ([["lizard", "reptile", "raptor", "hatchling", "hiss", "hissing", "snake", "dinosaur", "rept"]],
                "hiss reptile raptor lizard", "lava volcano egg", (.2, 2.6), 10),
    "insect": ([["insect", "insectoid", "spider", "scorpion", "bug", "bugs", "chitter", "insc", "mandible"]],
               "insect insectoid spider attack", "cricket ambience meadow bee bees bumblebee flies cicada grasshopper", (.2, 2.6), 10),
    "demon": ([["demon", "demonic", "hell", "evil", "possessed", "beast", "devil", "infernal"],
               ["growl", "roar", "death", "scream", "laugh", "pain", "snarl", "voice", "vocal"]],
              "demon demonic growl roar", "female cat", (.3, 3.2), 12),
    "dragon": ([["dragon", "rex", "dinosaur", "roar", "monster", "beast", "giant", "herbivore"], ["roar", "growl", "bellow", "rex", "roars"]],
               "dragon roar rex huge large", "small cat pig", (1.0, 6.0), 10),
    "slime": ([["slime", "gooey", "goo", "squish", "splat", "mud", "gurgle", "gurgling", "aquatic", "ooze", "blob"]],
              "slime goo gurgling squish", "", (.2, 2.2), 10),
    "rat": ([["rat", "rats", "mouse", "mice", "squeak", "rodent"]], "rat squeak", "toy wings wing wood ice dry", (.2, 1.6), 6),
    "wings": ([["wing", "wings", "flap", "flapping", "flutter", "bat", "bats"]], "wing flap bat", "vocal death feeding buzz", (.2, 1.6), 8),
    "evil_laugh": ([["laugh", "laughing", "laughs", "cackle"]], "evil witch maniacal creepy villain monster demon", "female baby", (.6, 4.5), 6),
    # Pools made only of pinned files (PINNED below): intent the path words cannot express.
    "magic_bolt": None, "portal": None, "acid": None, "arrow_hit": None, "latch": None, "book": None,
    # Layered explosions: each layer its own pool, no file in two layers (docs/audio/SOUND_AUDIT.md checks the bands).
    "xp_crack": None, "xp_body": None, "xp_sub": None, "xp_core": None, "xp_rumble": None,
    "xp_debris_stone": None, "xp_debris_wood": None, "xp_debris_metal": None,
    # Gore and flesh (host GORE/* cues and kills).
    "blood_spray": None, "gib_big": None, "bone_crack": None, "guts": None, "flesh_tear": None, "gore_sub": None,
    "slime_burst": None,
    # Enemy deaths and hurts, one voice per family look.
    "orc_death": None, "orc_hurt": None, "male_death": None, "armour_fall": None, "bone_collapse": None,
    "spectral_wail": None, "rat_squeal": None, "insect_death": None, "wolf_yelp": None, "troll_death": None,
    "troll_hurt": None, "wood_splinter": None, "demon_death": None, "undead_death": None, "reptile_death": None,
    "braam": ([["braam", "bram", "boom", "booms", "trailer", "downer", "drop", "impact"]], "braam dark epic huge trailer boom", "fireworks water gore ice splat spring wire item freeze skill", (1.0, 7.0), 6),
}

# Explicit files (relative to third_party/audio_library/sfx) a pool takes before its search fills the rest; a pool whose
# POOLS spec is None takes only these. For intent the path words cannot express (checked by tools/audio/audit/).
PINNED = {
    "stone_impact": ['sonniss_archive/sfx_design/stone/*'],
    # heavy_thud: chosen by search (the sfx_design/stone_heavy downloads were never picked and were removed)
    "wood_impact": ['sonniss_archive/sfx_design/wood/*'],
    "metal_impact": ['sonniss_archive/sfx_design/blade_metal/*'],
    "body_hit": ['sonniss_archive/sfx_design/flesh_hit/*'],
    "gore_splat": ['sonniss_archive/sfx_design/gore/*'],
    "bone": ['opengameart/bones-rattle/*'],
    "bite": ['sonniss_archive/sfx_design/bite/*'],
    "swing_whoosh": ['sonniss_archive/sfx_design/swing/*'],
    "heavy_whoosh": ['sonniss_archive/sfx_design/heavy_swing/*'],
    "arrow": ['sonniss_archive/sfx_design/arrow/*', 'mixkit/whoosh_sword/arrow-whoosh.wav'],
    "arrow_hit": ['sonniss_archive/sfx_design/arrow_hit/*', 'bigsoundbank/sword_whoosh_clash/an-arrow-on-a-target-s0548.wav'],
    "magic_bolt": ['sonniss_archive/sfx_design/magic_dark/*'],
    "portal": ['sonniss_archive/sfx_design/portal/*', 'sonniss_archive/sfx_design/magic_air/*'],
    "fire_whoosh": ['sonniss_archive/sfx_design/magic_fire/*'],
    "ice": ['sonniss_archive/sfx_design/ice/*'],
    "energy": ['sonniss_archive/sfx_design/magic_lightning/*', 'sonniss_archive/sfx_design/arrow_magic/*'],
    "magic_sparkle": ['sonniss_archive/sfx_design/magic_light/*'],
    "acid": ['sonniss_archive/sfx_design/acid/*', 'sonniss_archive/sfx_design/slime/Borax*'],
    "slime": ['sonniss_archive/sfx_design/slime/Jelly*', 'sonniss_archive/sfx_design/slime/Gore,*'],
    "splash": ['sonniss_archive/sfx_design/splash/LIQUID*', 'sonniss_archive/sfx_design/splash/Magic_Spells_Impact*'],
    "rockfall": ['sonniss_archive/sfx_design/rockfall/*'],
    "stone_grind": ['sonniss_archive/sfx_design/stone_drag/*', 'sonniss_archive/sfx_design/ice_drag/*'],
    "gate": ['sonniss_archive/sfx_design/gate/*', 'bigsoundbank/gate_portcullis/grinding-metal-*'],
    "chain": ['sonniss_archive/sfx_design/chain/*'],
    "metal_mech": ['sonniss_archive/sfx_design/lever/*', 'sonniss_archive/sfx_design/mechanism/*'],
    "latch": ['sonniss_archive/sfx_design/latch/*', 'sonniss_archive/sfx_design/chest/*', 'bigsoundbank/gate_portcullis/barn-lock-unlocking-s1539.flac'],
    "coins": ['sonniss_archive/sfx_design/coins/*'],
    "potion": ['sonniss_archive/sfx_design/potion/*', 'opengameart/202-more-sound-effects/Drink/Drink_0*', 'mixkit/potion_gulp/game-magical-potion-drink.wav'],
    "orc": ['sonniss_archive/sfx_design/orc/*'],
    "beast": ['sonniss_archive/sfx_design/beast/*', 'sonniss_archive/sfx_design/troll/*'],
    "undead": ['sonniss_archive/sfx_design/undead/*'],
    "reptile": ['sonniss_archive/sfx_design/reptile/*'],
    "insect": ['sonniss_archive/sfx_design/insect/*'],
    "demon": ['sonniss_archive/sfx_design/demon/*'],
    "dragon": ['sonniss_archive/sfx_design/dragon/*'],
    "wolf": ['sonniss_archive/sfx_design/wolf/*'],
    "ethereal": ['sonniss_archive/sfx_design/ghost/*'],
    "rat": ['bigsoundbank/rat_bat_swarm/mouse-screams-s0459.wav', 'bigsoundbank/sfx_design/rat/*'],
    "wings": ['bigsoundbank/sfx_design/wings/*'],
    "clock": ['sonniss/2026/344 Audio - Antique Clocks/*', 'mixkit/trap/clockwork-mechanism-sound.wav', 'mixkit/trap/retract-clock-mechanism.wav'],
    "book": ['sonniss/2026/344 Audio - Antique Books/PAPRMisc_Antique Books Flicking*', 'sonniss/2026/344 Audio - Antique Books/PAPRMisc_Pile*'],
    "xp_crack": ['sonniss_archive/sfx_design/xp_crack/*', 'opengameart/boom-pack-1/boom1.wav', 'opengameart/boom-pack-1/boom4.wav', 'opengameart/150-combat-sound-effects/03_explosions_destruction/BlastImpact_02_s01.wav', 'opengameart/150-combat-sound-effects/03_explosions_destruction/explosion_crunch_002_48kHz_16bit_1.26s_e0852ce0_s04.wav'],
    "xp_body": ['sonniss_archive/sfx_design/xp_body/*', 'opengameart/150-combat-sound-effects/03_explosions_destruction/GravityBomb_01_s01.wav', 'opengameart/2-high-quality-explosions/explosions/explode.wav', 'freesoundslibrary/fire_explosion/realistic-bomb-blast-sound-effect.mp3'],
    "xp_sub": ['sonniss_archive/sfx_design/xp_sub/*'],
    "xp_core": ['sonniss_archive/sfx_design/xp_core/*'],
    "xp_rumble": ['sonniss_archive/sfx_design/xp_rumble/*'],
    "xp_debris_stone": ['sonniss_archive/sfx_design/xp_debris_stone/*'],
    "xp_debris_wood": ['sonniss_archive/sfx_design/xp_debris_wood/*'],
    "xp_debris_metal": ['sonniss_archive/sfx_design/xp_debris_metal/*'],
    "blood_spray": ['sonniss_archive/sfx_design/blood_spray/*', 'sonniss_archive/sfx_design/gore/gore - flesh guts gore impact blood squirt wet - hard - 49.flac', 'sonniss_archive/sfx_design/gore/gore - flesh guts gore impact blood squirt wet - medium - 104.flac', 'sonniss_archive/sfx_design/flesh_hit/Punch_Spurt Blood_Fienup_001.flac', 'sonniss_archive/sfx_design/gore/Splatter_Splat_153.flac', 'bigsoundbank/flesh_impact_bone/gore-grapefruit-1-s2587.flac', 'bigsoundbank/flesh_impact_bone/gore-grapefruit-2-s2588.flac'],
    "gib_big": ['sonniss_archive/sfx_design/gore/Heavy Body Crunch 02.flac', 'sonniss_archive/sfx_design/gore/Smash_Gore_Juicy_Smash_07.flac', 'sonniss_archive/sfx_design/gore/gore - flesh and bone crunch wet - hard - 4.flac', 'sonniss_archive/sfx_design/gore/Beheading 02.flac', 'sonniss_archive/sfx_design/flesh_hit/gore - wood beating flesh wet blood splat - medium - 11.flac', 'sonniss_archive/sfx_design/gore/GORE - Head_Explode_6.flac'],
    "bone_crack": ['sonniss_archive/sfx_design/bone/*', 'sonniss_archive/sfx_design/bone_crack/*', 'sonniss_archive/sfx_design/gore/gore - bone break wet juicy - hard - 2.flac', 'sonniss_archive/sfx_design/gore/gore - flesh and bone crunch - hard - 5.flac', 'bigsoundbank/flesh_impact_bone/bones-cracking-2-s1408.flac', 'bigsoundbank/flesh_impact_bone/bones-cracking-3-s1409.flac'],
    "guts": ['sonniss_archive/sfx_design/guts/*', 'sonniss_archive/sfx_design/gore/GORE - WEAP - Disembowel_Gore_5.flac', 'bigsoundbank/flesh_impact_bone/tripes-s0334.wav'],
    "flesh_tear": ['sonniss_archive/sfx_design/flesh_tear/*', 'sonniss_archive/sfx_design/gore/Attack_Gore_Flesh_Rip_01.flac', 'sonniss_archive/sfx_design/gore/Crunch_Rip_024.flac'],
    "gore_sub": ['sonniss_archive/sfx_design/gore_sub/*', 'bigsoundbank/flesh_impact_bone/body-fall-1-s2452.flac'],
    "slime_burst": ['sonniss_archive/sfx_design/slime_burst/*', 'mixkit/spider_insect/juicy-insect-fast-squish.wav', 'sonniss_archive/sfx_design/insect/Bluezone_BC0263_creature_crab_organic_texture_carapace_crack_squishy_003.flac', 'bigsoundbank/flesh_impact_bone/gore-pepper-1-s2589.flac', 'bigsoundbank/flesh_impact_bone/gore-zucchini-1-s2582.flac', 'bigsoundbank/flesh_impact_bone/gore-zucchini-2-s2583.flac', 'opengameart/80-cc0-creture-sfx-2/slime_05.ogg', 'opengameart/80-cc0-creture-sfx-2/slime_06.ogg'],
    "orc_death": ['sonniss_archive/sfx_design/orc_death/*', 'opengameart/15-monster-gruntpaindeath-sounds/monster/deathb.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/deathd.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/deathe.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/deathr.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/deaths.wav', 'sonniss_archive/sfx_design/orc/Monster_Pain_Death_121.flac', 'mixkit/roars/monster-dying-in-pain.wav'],
    "orc_hurt": ['sonniss_archive/sfx_design/orc_hurt/*', 'opengameart/15-monster-gruntpaindeath-sounds/monster/painb.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/paind.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/painp.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/painr.wav', 'opengameart/15-monster-gruntpaindeath-sounds/monster/pains.wav', 'sonniss_archive/sfx_design/orc/Monster Within - Bearer - Vocal_TakeDamage03.flac', 'sonniss_archive/sfx_design/orc/Creature_Monster_Pain_01.flac', 'opengameart/80-cc0-creature-sfx/hurt_01.ogg', 'opengameart/80-cc0-creature-sfx/hurt_05.ogg'],
    "male_death": ['sonniss_archive/sfx_design/male_death/*', 'opengameart/ghost/horror-sound-effects-library/Scream_Male_01.wav', 'opengameart/ghost/horror-sound-effects-library/Scream_Male_03.wav', 'opengameart/ghost/horror-sound-effects-library/Scream_Male_04.wav'],
    "armour_fall": ['sonniss_archive/sfx_design/armour_fall/*', 'bigsoundbank/armour_metal/armour-metal-2577-s2577.flac', 'bigsoundbank/armour_metal/armour-metal-2580-s2580.flac', 'sonniss_archive/sfx_design/blade_metal/Chainmail_Impact_Hard_03.flac', 'sonniss_archive/sfx_design/blade_metal/Plate_Impact_Hard_02.flac'],
    "bone_collapse": ['sonniss_archive/sfx_design/bone_collapse/*', 'bigsoundbank/flesh_impact_bone/bones-cracking-s0596.wav'],
    "spectral_wail": ['sonniss_archive/sfx_design/spectral_wail/*', 'opengameart/ghost/phantom-scream/horrorghostscream.wav', 'freesoundslibrary/ghost/horror-ghost-ahh-voice-sound-effect.mp3', 'freesoundslibrary/ghost/ghost-moan-sound-effect.mp3', 'bigsoundbank/ghost_wail/ghost-2-s2047.flac', 'bigsoundbank/ghost_wail/ghost-6-s2051.flac', 'bigsoundbank/ghost_wail/ghost-7-s2052.flac'],
    "rat_squeal": ['bigsoundbank/sfx_design/rat_squeal/*', 'opengameart/sfx_design/rat/*'],
    "insect_death": ['sonniss_archive/sfx_design/insect_death/*', 'opengameart/spider_insect/insect-or-alien-scream/insectoralien.flac', 'opengameart/80-cc0-creature-sfx/bug_02.ogg', 'opengameart/80-cc0-creature-sfx/bug_04.ogg', 'opengameart/80-cc0-creture-sfx-2/bug_06.ogg', 'opengameart/80-cc0-creture-sfx-2/bug_08.ogg', 'opengameart/80-cc0-creture-sfx-2/bug_10.ogg', 'opengameart/80-cc0-creature-sfx/alien_02.ogg', 'opengameart/80-cc0-creture-sfx-2/alien_09.ogg'],
    "wolf_yelp": ['sonniss_archive/sfx_design/wolf_yelp/*', 'opengameart/sfx_design/wolf_yelp/*'],
    "troll_death": ['sonniss_archive/sfx_design/troll_death/*', 'sonniss_archive/sfx_design/troll/troll_monster_death_01.flac', ],
    "troll_hurt": ['opengameart/sfx_design/troll_death/hit-*', 'sonniss_archive/sfx_design/troll/troll_monster_hurt_pain_01.flac', 'opengameart/80-cc0-creature-sfx/troll_02.ogg', 'opengameart/80-cc0-creature-sfx/troll_03.ogg', 'opengameart/80-cc0-creature-sfx/grunt_01.ogg', 'opengameart/80-cc0-creature-sfx/grunt_03.ogg'],
    "wood_splinter": ['sonniss_archive/sfx_design/wood_splinter/*', 'sonniss_archive/sfx_design/wood_break/*'],
    "demon_death": ['sonniss_archive/sfx_design/demon_death/*', 'sonniss_archive/sfx_design/demon/6Monsters_TwinHead_Death_03.flac', 'sonniss_archive/sfx_design/demon/6Monsters_BlackBoss_Scream_04.flac', 'sonniss_archive/sfx_design/screech/Creature Scream_SI 07.flac', 'sonniss_archive/sfx_design/screech/TheLibrarybyMTC_ScreechMonster_Roar_34_96k.flac', 'opengameart/80-cc0-creture-sfx-2/die_01.ogg', 'opengameart/80-cc0-creture-sfx-2/die_02.ogg', 'opengameart/80-cc0-creture-sfx-2/die_04.ogg'],
    "undead_death": ['sonniss_archive/sfx_design/undead_death/*', 'bigsoundbank/undead_groan/zombie-6-s2111.flac', 'bigsoundbank/undead_groan/zombie-7-s2112.flac', 'soundbible/*/1033-Zombie-In-Pain.wav'],
    "reptile_death": ['sonniss_archive/sfx_design/reptile_death/*', 'sonniss/2026/344 Audio - Dinosaurs Vol. 1/ANMLRept_H*', 'sonniss_archive/sfx_design/reptile/Creature Hiss 4.M.flac', 'sonniss_archive/sfx_design/reptile/Hisses Dry 11.M.flac', 'sonniss_archive/sfx_design/reptile/Hisses Dry 16.M.flac', 'sonniss_archive/sfx_design/reptile/DRY_Raptor_roar_08.flac'],  # boss hiss/eagle files stay the bosses'
}
# Pools that may reuse files another pool already took (every other searched pool gets files no earlier pool took).
SHARED_POOLS = set()

# Creature families: game sound name stem -> (voice pools, extra layer pool or None).
FAMILIES = [
    (r"^(GRUNT|EGRUNT|BGRUNT|KGRUN|HGRUN|JGRUN|HGRN|JGRN|MINER)", ["orc"], None),
    (r"^(TROLL|ETROLL|PLG)", ["beast"], None),
    (r"^(ZOM|FMUMMY|MUMMY)", ["undead"], None),
    (r"^SKE", ["undead"], "bone"),
    (r"^(LIZ|ELIZ|SNAK)", ["reptile"], None),
    (r"^(SCORP|SPID)", ["insect"], "slime"),
    (r"^(DEMON|FDEMON|JDEM|KDEM)", ["demon"], None),
    (r"^(FKNIGHT|KNIGHT)", ["orc"], "metal_impact"),
    (r"^(FTRENT|TRENT)", ["beast"], "wood_impact"),
    (r"^(BLOB|WORM)", ["slime"], None),
    (r"^WOLF", ["wolf"], None),
    (r"^(SORC|ESORC|MAG)", ["ethereal"], "dark_magic"),
    (r"^(LICH|DRG|DRAGON|BLEGW)", ["dragon"], None),
    (r"^SKORN", ["dragon"], "braam"),
    (r"^RAT", ["rat_squeal"], None),
]

# Enemy deaths and hurts by family look (enemy_loco() in runtime/sound_engine.cpp lists kinds 0-40). Each entry:
# (family, name pattern, death layers, hurt layers); layers play over the arcade's own cry. FAR variants drop 5 dB.
DEATH_HURT = [
    # grunts, orcs, miners, imps: guttural orc death
    ("grunts, orcs, miners (kinds 4, 16)", r"^(GRUNT|EGRUNT|BGRUNT|KGRUN|HGRUN|JGRUN|HGRN|JGRN|MINER)",
     [("orc_death", -3, .08, "max=2.2"), ("gore_splat", -8, .10, "chance=0.85 max=0.9"), ("flesh_tear", -11, .10, "chance=0.4 max=0.7"),
      ("bone_crack", -12, .10, "chance=0.4 max=0.6")],
     [("body_hit", -6, .10, "max=0.8"), ("orc_hurt", -8, .10, "chance=0.6 max=1.0"), ("blood_spray", -12, .12, "chance=0.35 max=0.6")]),
    # knights: armour collapse plus a male death cry
    ("knights (kind 5)", r"^(FKNIGHT|KNIGHT)",
     [("male_death", -4, .06, "max=2.0"), ("armour_fall", -5, .06, "delay=0.12 max=1.6"), ("gore_splat", -11, .10, "chance=0.6 max=0.8")],
     [("metal_impact", -6, .10, "max=1.0"), ("body_hit", -10, .10, "max=0.7"), ("male_death", -13, .08, "chance=0.3 max=0.6")]),
    # skeletons: bone collapse rattle, no voice
    ("skeletons (kind 19)", r"^SKE",
     [("bone_collapse", -3, .08, "max=1.8"), ("bone", -6, .12, "max=1.0"), ("bone_crack", -10, .10, "max=0.6")],
     [("bone", -5, .12, "max=0.8"), ("bone_crack", -11, .10, "chance=0.5 max=0.5")]),
    # sorcerers and ghosts: spectral wail
    ("sorcerers, mages (kind 7)", r"^(SORC|ESORC|MAG)",
     [("spectral_wail", -4, .06, "max=2.4"), ("dark_magic", -9, .06, "max=2.0")],
     [("body_hit", -9, .10, "max=0.7"), ("spectral_wail", -11, .08, "chance=0.5 max=1.2")]),
    # rats: squeal
    ("rats (kind 3)", r"^RAT", [("rat_squeal", -4, .10, "max=0.9"), ("gore_splat", -12, .12, "chance=0.6 max=0.6")],
     [("rat_squeal", -7, .12, "max=0.7")]),
    # spiders, scorpions: insect shriek and carapace burst
    ("scorpions, spiders (kinds 0, 9)", r"^(SCORP|SPID)", [("insect_death", -4, .10, "max=1.2"), ("slime_burst", -7, .10, "max=1.0"), ("bone_crack", -12, .12, "chance=0.5 max=0.5")],
     [("body_hit", -8, .10, "max=0.7"), ("insect_death", -9, .12, "chance=0.6 max=0.8")]),
    # wolves, dogs: yelp and whine
    ("wolves (kind 15)", r"^WOLF", [("wolf_yelp", -4, .06, "max=1.5"), ("gore_splat", -10, .10, "chance=0.7 max=0.8")],
     [("wolf_yelp", -7, .08, "chance=0.7 max=0.8"), ("body_hit", -9, .10, "max=0.7")]),
    # trolls: huge groan, body fall, meat
    ("trolls (kind 1)", r"^(TROLL|ETROLL)", [("troll_death", -3, .06, "max=2.4"), ("gore_sub", -6, .06, "delay=0.25 max=1.0"), ("gore_splat", -10, .10, "chance=0.8 max=0.9")],
     [("troll_hurt", -6, .08, "max=1.0"), ("body_hit", -9, .10, "max=0.8")]),
    # treefolk: wood splintering under a deep groan
    ("treefolk (kind 11)", r"^(FTRENT|TRENT)", [("wood_splinter", -3, .06, "max=2.4"), ("troll_death", -8, .06, "max=2.2"), ("wood_creak", -11, .05, "max=1.6")],
     [("wood_impact", -5, .10, "max=1.0"), ("wood_creak", -11, .06, "chance=0.5 max=1.2")]),
    # demons, imps of hell: demonic roar and screech
    ("demons, imps (kinds 2, 17)", r"^(DEMON|FDEMON|JDEM|KDEM)", [("demon_death", -3, .06, "max=2.2"), ("flesh_tear", -9, .10, "chance=0.7 max=0.7"), ("gore_splat", -10, .10, "chance=0.8 max=0.9"),
      ("fire_whoosh", -13, .08, "chance=0.4 max=1.2")],
     [("body_hit", -7, .10, "max=0.8"), ("demon", -9, .08, "chance=0.6 max=1.2")]),
    # mummies, zombies: rotten groan, wet collapse
    ("mummies, zombies (kinds 8, 13)", r"^(ZOM|FMUMMY|MUMMY)", [("undead_death", -3, .06, "max=2.2"), ("guts", -9, .10, "max=1.0"), ("bone_crack", -12, .10, "chance=0.4 max=0.6")],
     [("body_hit", -7, .10, "max=0.8"), ("undead", -10, .08, "chance=0.5 max=1.2"), ("guts", -13, .10, "chance=0.3 max=0.7")]),
    # lizardmen, snakes: reptile hiss-shriek
    ("lizardmen, snakes (kinds 6, 10)", r"^(LIZ|ELIZ|SNAK)", [("reptile_death", -3, .08, "max=1.8"), ("gore_splat", -9, .10, "chance=0.85 max=0.9")],
     [("body_hit", -7, .10, "max=0.8"), ("reptile", -9, .08, "chance=0.55 max=1.0")]),
    # blobs, maggots, worms: wet burst
    ("blobs, worms (SKY/ICE banks)", r"^(BLOB|WORM)", [("slime_burst", -3, .08, "max=1.2"), ("guts", -8, .10, "max=1.0"), ("blood_spray", -12, .12, "chance=0.6 max=0.6")],
     [("slime", -7, .10, "max=1.0"), ("gore_drip", -11, .12, "max=0.5")]),
]

# Explosions by size: (pool, mode, gain, pitch, options); the first layer replaces the arcade blast where it is not a layer.
# Gains: 60 random stacks per size peak at -4..-6 dBFS after master gain (xpmix check in docs/audio/SOUND_AUDIT.md), so the
# engine limiter (-1 dBFS) never has to squash them.
XP_SMALL = [("xp_crack", "layer", -2, .08, "max=0.8"), ("xp_body", "layer", -4, .08, "max=1.0"),
            ("xp_debris_stone", "layer", -11, .08, "delay=0.05 max=1.2")]
XP_BARREL = [("xp_core", "replace", -2, .08, "max=2.2"), ("xp_crack", "layer", -2, .08, "max=0.9"), ("xp_body", "layer", -2, .06, "max=1.4"),
             ("xp_debris_wood", "layer", -7, .08, "delay=0.06 max=1.6"), ("xp_rumble", "layer", -10, .05, "delay=0.1 max=2.5")]
XP_METAL = [("xp_core", "replace", -2, .08, "max=2.4"), ("xp_crack", "layer", -2, .08, "max=0.9"), ("xp_body", "layer", -2, .06, "max=1.4"),
            ("xp_debris_metal", "layer", -6, .08, "delay=0.06 max=2.0"), ("xp_rumble", "layer", -9, .05, "delay=0.1 max=2.8")]
XP_GENERATOR = [("xp_crack", "layer", -3, .06, "max=0.9"), ("xp_sub", "layer", -2, .05, "max=2.2"), ("rockfall", "layer", -6, .06, "delay=0.08 max=2.5"),
                ("xp_rumble", "layer", -8, .05, "delay=0.12 max=3.0"), ("dark_magic", "layer", -10, .05, "chance=0.6 max=2.0")]
XP_HUGE = [("xp_core", "layer", -1, .05, "max=3.0"), ("xp_crack", "layer", -2, .06, "max=1.0"), ("xp_sub", "layer", -1, .04, "max=3.0"),
           ("rockfall", "layer", -7, .06, "delay=0.08 max=2.5"), ("xp_rumble", "layer", -6, .04, "delay=0.12 max=3.5"), ("braam", "layer", -9, 0, "max=3.5")]

# Non-gameplay banks kept original (narrator, menus, world maps, shops).
SKIP_BANKS = {"VOICE", "SELECT", "PROMOTE", "WIZTOWER"} | {f"MAP_{c}" for c in "ABCDEFGHIJK"} | {f"SHOP_{c}" for c in "ABCDEFGHIJK"}

# Hero banks: class -> (throw_pool, turbo_primary_pool, turbo_extra_pool)
HERO_BANKS = {
    "WAR": ("heavy_whoosh", "metal_impact", "braam"),
    "VAL": ("swing_whoosh", "metal_impact", "magic_sparkle"),
    "WIZ": ("fire_whoosh", "energy", "thunder"),
    "ARC": ("arrow", "arrow_hit", "energy"),
    "DWF": ("heavy_whoosh", "stone_impact", "braam"),
    "KNI": ("swing_whoosh", "metal_impact", "braam"),
    "SOR": ("magic_bolt", "dark_magic", "energy"),
    "JES": ("swing_whoosh", "explosion", "dark_magic"),
}


def design(bank, name):
    """Layers for one game sound: list of (pool, mode, gain_db, pitch_var, options)."""
    n = name[2:] if name.startswith("S_") else name
    if bank in SKIP_BANKS or "VOX" in n or n == "ENDVOX":
        return []
    # 1. All 8 Hero classes (layer on voices to preserve personality; punchy gothic SFX on attacks/turbos).
    if bank in HERO_BANKS:
        throw_p, turbo_p, turbo_x = HERO_BANKS[bank]
        if n.endswith("THROW"):
            return [(throw_p, "layer", -8, .10, "max=0.9")]
        if "TURBO" in n or n.endswith("T1HIT"):
            if "HIT" in n or "TURBOC" in n or "TURBOB" in n:
                return [(turbo_p, "layer", -4, .08, "max=2.0"), (turbo_x, "layer", -8, .05, "max=3.0"), ("heavy_whoosh", "layer", -7, .08, "max=1.5")]
            return [("heavy_whoosh", "layer", -6, .08, "max=1.4"), (turbo_p, "layer", -7, .08, "max=1.6"), (turbo_x, "layer", -10, .06, "chance=0.7 max=2.2")]
        if "COMBO" in n:
            return [("metal_impact" if bank in ("WAR", "VAL", "KNI", "DWF") else "energy", "layer", -6, .10, "max=1.2"),
                    ("heavy_whoosh", "layer", -8, .10, "max=1.0")]
        if "DIE" in n:
            return [("gore_splat", "layer", -6, .08, "max=1.6"), ("braam", "layer-2d", -11, 0, "max=3.5")]
        if "PAIN" in n:
            return [("body_hit", "layer", -9, .12, "max=0.7"), ("gore_splat", "layer", -12, .12, "chance=0.45 max=0.8")]
        if "EATSFX" in n:
            return [("bite", "layer", -7, .10, "max=1.0")]
        if "POISON" in n:
            return [("slime", "layer", -8, .08, "max=1.4"), ("dark_magic", "layer", -11, .06, "max=1.6")]
        return []  # Keep STEAL/OBSTRUCT/VICTORY/EAT spoken lines original (treated by voice stem)
    # 2. Death (Grim Reaper).
    if bank == "DEATH":
        if "LAUGH" in n:
            return [("evil_laugh", "layer", -4, .06, "max=4.0"), ("death_whistle", "layer", -9, .06, "max=3.5")]
        if "SUCK" in n:
            return [("dark_magic", "layer", -4, .05, "max=3.5"), ("death_whistle", "layer", -7, .06, "max=3.0")]
        if "SHATTER" in n:
            return [("ice", "layer", -4, .08, "max=2.5"), ("bone", "layer", -6, .08, "max=1.8"), ("braam", "layer", -9, 0, "max=3.5")]
        if "DIE" in n:
            return [("death_whistle", "layer", -3, .05, "max=4.5"), ("braam", "layer-2d", -7, 0, "max=5.0")]
    # 3. Realm Golems (GOL<realm>SWING/HIT/KILL/STOMP/BORN across all 10 realms).
    if re.match(r"^GOL[A-Z]", n):
        far = n.endswith("FAR")
        fg = -5 if far else 0
        if "STOMP" in n:
            return [("step_giant", "replace", -3 + fg, .06, "max=1.6"), ("stone_impact", "layer", -6 + fg, .08, "max=1.2")]
        if "BORN" in n:
            return [("stone_grind", "layer", -4, .05, "max=3.5"), ("rockfall", "layer", -6, .06, "max=3.0"), ("braam", "layer", -8, 0, "max=4.5")]
        if "SWING" in n:
            return [("heavy_whoosh", "replace", -4 + fg, .08, "max=1.6"), ("stone_grind", "layer", -9 + fg, .08, "max=1.4")]
        if "KILL" in n:
            return [("rockfall", "layer", -3 + fg, .08, "max=3.2"), ("xp_body", "layer", -7 + fg, .06, "max=1.4"),
                    ("troll_death", "layer", -10 + fg, .06, "max=2.2"), ("braam", "layer", -10 + fg, 0, "max=3.5")]
        if "HIT" in n:
            return [("stone_impact", "layer", -4 + fg, .10, "max=1.4"), ("heavy_thud", "layer", -7 + fg, .08, "max=1.2")]
    # 4. Boss Legendary Weapons (unmapped in boss banks).
    if re.match(r"^[A-Z]LEGW", n) or n == "JEGWTHROW":
        if "THROW" in n:
            return [("heavy_whoosh", "layer", -5, .08, "max=1.6"), ("energy", "layer", -8, .06, "max=1.8")]
        if "FLY" in n:
            return [("fire_whoosh", "layer", -7, .08, "max=2.0"), ("dark_magic", "layer", -10, .06, "max=2.0")]
        if "HIT" in n:
            return [("xp_core", "layer", -4, .06, "max=2.6"), ("xp_sub", "layer", -5, .05, "max=2.4"), ("metal_impact", "layer", -6, .08, "max=1.8"),
                    ("xp_rumble", "layer", -11, .04, "delay=0.1 max=3.0"), ("braam", "layer", -9, 0, "max=3.5")]
        if "WALL" in n or "WALSTP" in n:
            return [("stone_grind", "layer", -5, .06, "max=3.0"), ("heavy_thud", "layer", -7, .06, "max=1.6")]
        if "PDN" in n:
            return [("dark_magic", "layer", -6, .06, "max=2.5"), ("energy", "layer", -9, .06, "max=2.0")]
    far = n.endswith("FAR") or "FAR" in n[-4:]
    fg = -5 if far else 0
    for _label, pat, death, hurt in DEATH_HURT:
        if re.match(pat, n) and ("DIE" in n or "HIT" in n):
            return [(pool, "layer", g + fg, pv, o) for pool, g, pv, o in (death if "DIE" in n else hurt)]
    for pat, voices, extra in FAMILIES:
        if re.match(pat, n):
            if "DIE" in n:
                L = [(voices[0], "layer", -4 + fg, .08, "max=2.6"), ("gore_splat", "layer", -7 + fg, .1, "chance=0.85 max=1.5")]
            elif "HIT" in n:
                L = [("body_hit", "layer", -6 + fg, .1, "max=0.9"), (voices[0], "layer", -9 + fg, .1, "chance=0.45 max=1.4"),
                     ("gore_splat", "layer", -11 + fg, .12, "chance=0.35 max=0.8")]
            elif "BITE" in n or "EAT" in n or "STRIKE" in n or "ATK" in n:
                L = [("bite" if ("BITE" in n or "EAT" in n) else "heavy_whoosh", "layer", -6 + fg, .08, "max=1.1"),
                     (voices[0], "layer", -9 + fg, .1, "chance=0.55 max=1.4")]
            elif "ROAR" in n or "ENT" in n or "LAUGH" in n or "GEN" in n:
                L = [(voices[0], "layer", -3, .05, "max=5"), ("braam", "layer", -9, 0, "max=5")]
            else:
                L = [(voices[0], "layer", -6 + fg, .08, "max=2.4")]
            if extra and ("DIE" in n or "HIT" in n or "STRIKE" in n):
                L.append((extra, "layer", -8 + fg, .1, "max=1.4"))
            return L
    rules = [
        (r"^WEAPONHITSTON$", [("stone_impact", "replace", -2, .1, "max=1.2")]),
        (r"^WEAPONHITWOOD$", [("wood_impact", "replace", -2, .1, "max=1.2")]),
        (r"^WEAPONHITMETA$", [("metal_impact", "replace", -2, .1, "max=1.5")]),
        (r"^WEAPONHITREVE$", [("heavy_thud", "layer", -6, .1, "max=1"), ("body_hit", "layer", -9, .1, "max=0.8")]),
        (r"^RICOCHET$", [("metal_impact", "replace", -7, .15, "max=1")]),
        (r"^STEP(ROCK|STAIR)\d", [("step_stone", "replace", -9, .07, "max=0.5")]),
        (r"^STEPWOOD\d", [("step_wood", "replace", -9, .07, "max=0.5")]),
        (r"^STEPMET\d", [("step_metal", "replace", -9, .07, "max=0.5")]),
        (r"^STEPWATER\d", [("step_water", "replace", -8, .07, "max=0.7")]),
        (r"^STEPSNOW\d", [("step_snow", "replace", -9, .07, "max=0.6")]),
        (r"^ELV(STONE|MSTON)STP", [("heavy_thud", "replace", -5, .05, "max=1.4"), ("stone_impact", "layer", -9, .05, "max=1")]),
        (r"^ELV(STONE|MSTON)", [("stone_grind", "replace", -6, .05, "max=3")]),
        (r"^ELVCHAINSTP", [("metal_impact", "replace", -7, .05, "max=1.4")]),
        (r"^ELVCHAIN", [("chain", "replace", -5, .05, "max=3")]),
        (r"^ELVMETSTP", [("metal_impact", "replace", -7, .05, "max=1.4")]),
        (r"^ELV(MET|CNN)", [("metal_mech", "replace", -6, .05, "max=3")]),
        (r"^ELVICESTP", [("ice", "replace", -7, .05, "max=1.4")]),
        (r"^ELVICE", [("ice", "replace", -8, .05, "max=2.5")]),
        (r"^ELVROPESTP", [("heavy_thud", "replace", -7, .05, "max=1.2")]),
        (r"^ELVROPE", [("wood_creak", "replace", -6, .05, "max=3")]),
        (r"^GENKILL", XP_GENERATOR),
        (r"^GENDAMWOOD", [("wood_impact", "layer", -5, .1, "max=1.2"), ("dark_magic", "layer", -12, .1, "chance=0.4 max=1.5")]),
        (r"^GENDAM", [("stone_impact", "layer", -6, .1, "max=1"), ("dark_magic", "layer", -12, .1, "chance=0.4 max=1.5")]),
        (r"^BARREL_WOOD", [("wood_impact", "replace", -4, .08, "max=1.5")]),
        (r"^(BARREL_GAS|BARREL_EXPLO)", XP_BARREL),
        (r"^(MINECAREXPLO|PLANEEXPLO)", XP_METAL),
        (r"^SUICIDE_BOMB", XP_HUGE),
        (r"^FIREBALLEXPLO", XP_SMALL[:2] + [("fire_whoosh", "layer", -9, .08, "max=1.6")]),
        (r"^LOBBER_BOMB$", XP_SMALL),
        (r"^(ROCK(FALL|BREAK|ROTATE|STOP)|QUAKE|FALLAWAY)", [("rockfall", "replace", -5, .08, "max=3"), ("stone_impact", "layer", -8, .1, "max=1")]),
        (r"^(ICEBREAK|ICECRACK|ICESPLSH)", [("ice", "replace", -4, .08, "max=2.2")]),
        (r"^(LIMBBREAK|LEAFBREAK|WOODBREAK|LOGSPIKE)", [("wood_impact", "replace", -5, .10, "max=1.5")]),
        (r"^(EXITFLAME|FIREHOLE|FIRELIFT|EMBERS|LFIRE|SFIRE|FIRPMP|METEOR|SMETEOR|FIREBALLTHROW)", [("fire_whoosh", "replace", -5, .1, "max=2.2")]),
        (r"^(LAVA|LAVAWATER|CAULDRON|STEAMBUBBLE|BUBBLE)", [("lava", "replace", -6, .06, "max=2.5")]),
        (r"^(LWATERFAL|SWATERFAL|RIVER)", [("waterfall", "layer", -9, .04, "max=4.0")]),
        (r"^(SPLASH)$", [("splash", "replace", -6, .1, "max=1.5")]),
        (r"^THNDERSTRM$", [("thunder", "replace-2d", -4, .05, "max=7")]),
        (r"^CHBELLS$", [("bells", "replace-2d", -5, 0, "max=9")]),
        (r"^CHEST$", [("latch", "layer", -7, .05, "max=1.4"), ("wood_creak", "layer", -11, .05, "max=1.4")]),
        (r"^(SECRETWALL|STONEGATE|HELLDOOR)", [("stone_grind", "replace", -4, .05, "max=3.5"), ("heavy_thud", "layer", -8, .05, "max=1.5")]),
        (r"^(GATE|BRIDOP|BRIDCL)", [("gate", "replace", -5, .05, "max=3.5")]),
        (r"^(CHAINS|RIGGING)", [("chain", "replace", -6, .06, "max=2.8")]),
        (r"^(BUZZSAW|SWINGBLADE|SPIKE|BIGBLAD|METLROTATE|MACHINE|PWHEEL|WNDMILL|HANDCAR|MINECAR|BARROLL)", [("metal_mech", "layer", -6, .08, "max=2.2"), ("metal_impact", "layer", -10, .1, "chance=0.5 max=1.2")]),
        (r"^TRAP", [("metal_mech", "layer", -6, .08, "max=1.4"), ("heavy_thud", "layer", -8, .08, "max=1.2")]),
        (r"^(FFIELDZAP|BEAMOFF|LIGHTNGSHIELD|BREATHELEC)", [("energy", "replace", -5, .08, "max=2.0"), ("thunder", "layer", -10, .06, "chance=0.5 max=2.5")]),
        (r"^(TRANSPORT|TUNNEL|ENTERWORLD|VORTEX|DREAMS)", [("portal", "layer", -6, .06, "max=2.8"), ("magic_sparkle", "layer", -10, .06, "max=2.4")]),
        (r"^BEDLEV$", [("portal", "layer", -10, .05, "max=2.4")]),
        (r"^BOOKFLP$", [("book", "layer", -8, .05, "max=1.4")]),
        (r"^SECRETCLOCK", [("clock", "layer", -8, .04, "max=1.6")]),
        (r"^(WINDHWL|BELLOWS|PUMP|FANBLADE|PROPELR|BALOONUP)", [("wind", "layer", -8, .06, "max=3.0")]),
        (r"^(FLAP|VULTURE|CROWS|BATS)", [("birds_bats", "layer", -7, .1, "max=1.8")]),
        (r"^(TENTACLES|SERPENT)", [("slime", "layer", -7, .08, "max=1.8"), ("reptile", "layer", -9, .08, "max=1.8")]),
        (r"^LIONROAR$", [("beast", "layer", -4, .05, "max=3.5"), ("braam", "layer", -10, 0, "max=3.5")]),
        (r"^COFFINVOX$", [("wood_creak", "layer", -6, .06, "max=2.2"), ("ethereal", "layer", -8, .06, "max=2.5")]),
        (r"^(FBALL|ENEMYFIREBALL|BREATHFIRE|FIRESHIELD)", [("fire_whoosh", "replace", -5, .1, "max=2")]),
        (r"^BREATHGAS$", [("acid", "layer", -6, .08, "max=2.0"), ("wind", "layer", -9, .06, "max=2.0")]),
        (r"^THUNDERHAMMER$", [("thunder", "layer", -4, .05, "max=4"), ("metal_impact", "layer", -6, .05, "max=1.4")]),
        (r"^(SUPERSHOT|TURBODEFENSE|GAUNTLET|LEGWPUP)", [("energy", "layer", -5, .08, "max=1.8"), ("braam", "layer", -10, 0, "chance=0.6 max=2.6")]),
        (r"^(3WAYAXE|5WAYAXE|ENEMYAXE)$", [("heavy_whoosh", "layer", -7, .1, "max=1")]),
        (r"^ENEMYARROW$", [("arrow", "layer", -8, .1, "max=1")]),
        (r"^FLYERBALL$", [("dark_magic", "layer", -9, .1, "max=1.6")]),
        (r"^AMULETFIRE$", [("fire_whoosh", "layer-2d", -8, .05, "max=2")]),
        (r"^AMULETACID$", [("acid", "layer-2d", -8, .05, "max=2")]),
        (r"^AMULETLIGHTNI", [("energy", "layer-2d", -8, .05, "max=2")]),
        (r"^(AMULET|PICKUPMAGIC|PICKUPSPECIAL|PICKUPRUNE|HALO|XRAY|HOURGLASS|SHRINK|UNSHRINK|GROW|UNGROW|LEVITATE|HORNS|MASK|SHIELD\d)", [("magic_sparkle", "layer-2d", -8, .05, "max=2")]),
        (r"^PICKUPKEY$", [("keys", "layer-2d", -8, .05, "max=1.2")]),
        (r"^POTION\d$", [("potion", "layer-2d", -8, .05, "max=1.6")]),
        (r"^PICKUPSHIELD$", [("metal_impact", "layer-2d", -10, .05, "max=1.2")]),
        (r"^PKUP(BRONZE|SILVER|GOLD)", [("coins", "layer-2d", -8, .05, "max=1.4")]),
        (r"^(PLYRDMG\d?|PLAYERSTUN|MINECARPHIT|PLANEPHIT)$", [("body_hit", "layer", -7, .1, "max=0.8"), ("gore_splat", "layer", -12, .1, "chance=0.4 max=0.7")]),
        (r"^PLAYERDIES$", [("gore_splat", "layer", -5, .05, "max=1.6"), ("braam", "layer-2d", -9, 0, "max=4")]),
        (r"^(SCORPBITE|POJOEATSFX)$", [("bite", "layer", -7, .1, "max=1")]),
        (r"^(CLOWNLAF|SKELBEG2)$", [("evil_laugh", "layer", -11, .05, "chance=0.6 max=3")]),
    ]
    for pat, L in rules:
        if re.match(pat, n):
            return L
    return []


LONG_OK = {"dark_magic", "ethereal", "bells", "thunder", "lava", "braam", "magic_sparkle", "stone_grind", "chain",
           "metal_mech", "gate", "wood_creak", "explosion", "rockfall", "dragon", "demon", "beast", "undead",
           "death_whistle", "waterfall", "wind", "wolf"}


def host_synthetic_rules():
    """Host-side cues that do not exist in the arcade ROM:
       - GORE/*: 3D spatialized Blood & Guts bursts, blood sprays, and per-material gib floor landings.
       - STEP/*: material-aware player gear footsteps and per-enemy-class footsteps across 8 surfaces.
       - IDLE/*: distance-aware, rate-limited enemy random/ambient vocalizations.
    """
    out = []
    # 1. Gore & gib foley (scene_gore.cpp -> SoundEngine::trigger("GORE", ...)): tools/audio/combat/pools.py
    out += combat.gore_rules()
    # 2. Material-aware footsteps, player gear and enemy locomotion: tools/audio/footsteps/pools.py
    out += footstep_pools.step_rules()
    # 3. Enemy Random / Idle Ambient Vocalizations (triggered by enemy_voice_tap in SoundEngine::update)
    out += [
        ("IDLE", "ORC_SNARL", [("orc", "layer", -11, .12, "max=1.4")]),
        ("IDLE", "UNDEAD_GROAN", [("undead", "layer", -11, .10, "max=1.8")]),
        ("IDLE", "SKEL_RATTLE", [("bone", "layer", -12, .14, "max=0.8")]),
        ("IDLE", "BEAST_GROWL", [("beast", "layer", -10, .10, "max=1.8")]),
        ("IDLE", "WOLF_SNARL", [("wolf", "layer", -10, .10, "max=1.6")]),
        ("IDLE", "INSECT_CHITTER", [("insect", "layer", -12, .12, "max=1.2")]),
        ("IDLE", "DEMON_BREATH", [("demon", "layer", -10, .09, "max=1.8")]),
        ("IDLE", "GOLEM_CREAK", [("stone_grind", "layer", -11, .08, "max=1.8")]),
        ("IDLE", "TREANT_CREAK", [("wood_creak", "layer", -11, .08, "max=1.6")]),
        ("IDLE", "SPECTRAL_WHISPER", [("ethereal", "layer", -11, .09, "max=2.0")]),
        ("IDLE", "DEATH_WHISPER", [("death_whistle", "layer", -9, .07, "max=2.4")]),
        ("IDLE", "REPTILE_HISS", [("reptile", "layer", -11, .10, "max=1.3")]),
        ("IDLE", "SLIME_GURGLE", [("slime", "layer", -12, .10, "max=1.3")]),
        ("IDLE", "RAT_SQUEAK", [("rat_squeal", "layer", -13, .12, "max=0.8")]),
    ]
    return out




def words(entry):
    return set(entry["tags"])


# Footstep and gear pools are owned by tools/audio/footsteps/: the acoustic rejects and the one-pool-per-file rule
# below never touch them.
FOOTSTEP_POOLS = {"step_stone", "step_wood", "step_metal", "step_water", "step_snow", "step_sand", "step_grass", "step_ice",
                  "gear_armour", "gear_leather", "step_giant", "step_skitter"}
# Measured misfits (tools/audio/audit/sfx_audit.py, docs/audio/SOUND_AUDIT.md): files a pool must not take, by pool or
# for every pool ("*"). Kept as data so the search picks the next file that fits instead of a hand-written list.
REJECTS_FILE = ROOT / "tools/audio/audit/rejects.json"


def load_rejects(manual_only=False):
    """pool -> rejected files. Measured rejects steer the search; only manual ones (judged by name or by ear) also veto
    a pinned file."""
    if not REJECTS_FILE.exists():
        return {}
    data = json.loads(REJECTS_FILE.read_text(encoding="utf-8"))
    out = {}
    for path, info in data.items():
        if manual_only and not info.get("manual"):
            continue
        for pool in info.get("pools", ["*"]):
            out.setdefault(pool, set()).add(path)
    return out


REJECTS = load_rejects()
MANUAL_REJECTS = load_rejects(manual_only=True)


def rel_sfx(e):
    return e["path"].split("/sfx/", 1)[-1]


def ranked(index, spec, long_ok=False):
    """Every library file that satisfies a pool query, best first: (score, path, entry)."""
    need, want, excl, (lo, hi), n = spec
    want, excl = set(want.split()), set(excl.split()) | BANNED
    scored = []
    for e in index:
        if "/ambience_cuts/" in e["path"]:  # loop cuts owned by tools/audio/ambience; may be regenerated any time
            continue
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
    return scored


def choose(index, spec, long_ok=False, skip=frozenset(), pinned=()):
    """Pinned files first, then the best searched files (spread across packs) up to the pool size."""
    n = spec[4] if spec else len(pinned)
    picked, seen_dirs, seen_stems = list(pinned), {}, set()
    for e in picked:
        seen_stems.add(re.sub(r"[^a-z0-9]", "", rel_sfx(e).rsplit("/", 1)[-1].rsplit(".", 1)[0].lower()))
    for score, path, e in (ranked(index, spec, long_ok) if spec else []):
        if len(picked) >= n:
            break
        if rel_sfx(e) in skip:
            continue
        stem = re.sub(r"[^a-z0-9]", "", path.rsplit("/", 1)[-1].rsplit(".", 1)[0].lower())
        if stem in seen_stems:  # the same recording in another format
            continue
        d = path.rsplit("/", 1)[0]
        if seen_dirs.get(d, 0) >= max(2, n // 3):  # spread picks across packs
            continue
        seen_dirs[d] = seen_dirs.get(d, 0) + 1
        seen_stems.add(stem)
        picked.append(e)
    return picked


def compute_pools(index):
    """All pools in POOLS order (+ boss pools). A searched file serves one pool only (the first that takes it), so the
    same whoosh or gore hit never does duty in unrelated pools; footstep pools are left exactly as searched."""
    by_rel = {rel_sfx(e): e for e in index}
    pools, claimed, missing = {}, set(), []
    all_pins = {k for pats in PINNED.values() for f in pats for k in by_rel if fnmatch.fnmatchcase(k, f)}
    all_pins |= {f for files in boss_design.FIXED_POOLS.values() for f in files}  # hand-picked boss files stay theirs
    # a file pinned by its exact path belongs to that pool, even when another pool's folder glob also matches it
    exact = {f: name for name, pats in PINNED.items() for f in pats if "*" not in f}
    for name, spec in {**POOLS, **boss_design.EXTRA_POOLS}.items():
        long_ok = name in LONG_OK | boss_design.LONG_OK
        if name in FOOTSTEP_POOLS:
            pools[name] = choose(index, spec, long_ok)
            continue
        pins = []
        for f in PINNED.get(name, []):
            hits = sorted(k for k in by_rel if fnmatch.fnmatchcase(k, f) and exact.get(k, name) == name) if "*" in f else [f] if f in by_rel else []
            if not hits:
                missing.append(f"{name}: {f}")
            pins += [by_rel[k] for k in hits if by_rel[k] not in pins and k not in MANUAL_REJECTS.get(name, set()) | MANUAL_REJECTS.get("*", set())]
        skip = claimed | all_pins | REJECTS.get("*", set()) | REJECTS.get(name, set())
        pools[name] = choose(index, spec, long_ok, skip, pins)
        claimed |= {rel_sfx(e) for e in pools[name] if name not in SHARED_POOLS}
    for name, files in boss_design.FIXED_POOLS.items():
        missing += [f"{name}: {f}" for f in files if f not in by_rel]
        pools[name] = [by_rel[f] for f in files if f in by_rel]
    pools.update(footstep_pools.step_pool_entries())
    for name, files in combat.combat_pools().items():
        pools[name] = [{"path": f, "seconds": 0.0, "source": "curated_combat"} for f in files]
    return pools, missing


def all_rules(cat, boss):
    """Every designed key: list of (key, layers, sound) in map order (logged, ROM and boss cues, then host cues)."""
    logged = {(s["bank"], s["name"]) for s in cat["sounds"]}
    static = [{"bank": b, "name": c["name"], "id_hex": f"0x{c['id']:08X}", "count": 0, "category": "boss"}
              for b, v in boss.items() for c in v["cues"] if (b, c["name"]) not in logged]
    static += [{"bank": b, "name": n, "id_hex": "host", "count": 0, "category": "boss"}
               for b, names in boss_design.SYNTHETIC.items() for n in names]
    seen_keys = logged | {(s["bank"], s["name"]) for s in static}
    if (ROOT / "roms/gauntdl.img").exists():
        rom_banks = boss_cues.parse(boss_cues.read_rom(None))
        for b, v in rom_banks.items():
            if b in SKIP_BANKS or b in boss:
                continue
            for c in v["cues"]:
                if (b, c["name"]) not in seen_keys:
                    seen_keys.add((b, c["name"]))
                    static.append({"bank": b, "name": c["name"], "id_hex": f"0x{c['id']:08X}", "count": 0, "category": "rom"})
    rules, untouched = [], []
    for s in sorted(cat["sounds"] + static, key=lambda s: (s["bank"], s["name"])):
        if not s["bank"] or not s["name"]:
            continue
        layers = boss_design.boss_layers(s["bank"], s["name"]) if s["bank"] in boss else None
        if layers is None:
            layers = combat.combat_design(s["bank"], s["name"])
        if layers is None:
            layers = design(s["bank"], s["name"])
        if not layers:
            if s["category"] != "boss":
                untouched.append(s)
            continue
        rules.append((f"{s['bank']}/{s['name']}", layers, s))
    host = [(f"{bank}/{name}", layers, {"bank": bank, "name": name, "count": 0, "category": "host"})
            for bank, name, layers in host_synthetic_rules()]
    return rules, host, untouched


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
    pools, missing_pins = compute_pools(index)
    if missing_pins:
        print("MISSING POOL FILES:", *missing_pins, sep="\n  ")
    rel = lambda p: "../../../" + p
    lines = ["# Gothic sound design map. Generated by tools/audio/build_sound_map.py; edit the generator, not this file.",
             "# KEY MODE GAIN_DB PITCH_VAR [OPTIONS] FILE... (docs/audio/SOUND_ENGINE.md)", "master_gain_db -3", ""]
    designed = []
    # Full ROM sound index: cover EVERY cue of all 59 banks (all 8 heroes, Death, all Golems, all realms, all bosses),
    # not just the subset that happened to play in the 14 soak logs.
    boss = json.loads(BOSS_CUES.read_text(encoding="utf-8"))["banks"]
    rules, host_rules, untouched = all_rules(cat, boss)
    for key, layers, s in rules:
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
    # Host-side synthetic cues: 3D HD Gore/Gib Foley, Material-Aware Player & Enemy Footsteps, Enemy Random Voices.
    lines += ["", "# Host-side synthetic cues: HD Gore/Gib Foley, Material-Aware Footsteps, Enemy Random Voices"]
    host_count = 0
    for key, layers, hs in host_rules:
        bank, name = hs["bank"], hs["name"]
        used = []
        for pool, mode, gain, pv, opts in layers:
            files = pools.get(pool, [])
            if not files:
                continue
            used.append(pool)
            quoted = " ".join(f'"{rel(f["path"])}"' for f in files)
            lines.append(f"{key} {mode} {gain} {pv} {opts} {quoted}")
        if used:
            host_count += 1
            designed.append(({"bank": bank, "name": name, "count": 0}, [f"{u} ({m})" for u, m in zip(used, [l[1] for l in layers if pools.get(l[0])])]))
    # Ambience: a soundscape per level (beds + positioned spots), designed in tools/audio/ambience/levels.py and
    # calibrated to each level's loudness target by tools/audio/ambience/emit.py (docs/audio/AMBIENCE.md).
    sys.path.insert(0, str(ROOT / "tools/audio/ambience"))
    import emit as ambience_emit  # noqa: E402
    amb_lines, missing = ambience_emit.ambience_lines()
    lines += [""] + amb_lines
    if missing:
        print("MISSING AMBIENCE FILES:", *missing, sep="\n  ")
    # World emitters: positioned loops/one-shots on lava, water, torches, ice... found by the scene renderer
    # (tools/audio/world/emitters.py, docs/audio/WORLD_SOUNDS.md).
    sys.path.insert(0, str(ROOT / "tools/audio/world"))
    import emitters as world_emit  # noqa: E402
    world_lines, world_missing = world_emit.world_lines()
    lines += [""] + world_lines
    if world_missing:
        print("MISSING WORLD SOUND FILES:", *world_missing, sep="\n  ")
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
    doc += ["## Ambience", "", "A soundscape per level: see `docs/audio/AMBIENCE.md` (tools/audio/ambience/levels.py).", ""]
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
