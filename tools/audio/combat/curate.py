r"""Curate the combat sound pools: explosions, gore/flesh and enemy deaths (combat audio pass, 2026-12-07).

    python -I tools/audio/combat/curate.py            # cut, measure, select, write curated_combat/ + pool_files.json
    python -I tools/audio/combat/curate.py --report   # only rewrite build/agent_combat/report.md from the manifest

Every pool in SPECS lists its source files (globs relative to third_party/audio_library/sfx) and how to cut them:
'slice' splits multi-take recordings into single events at silences, 'head' keeps the first event only. Optional
per-source pitch factors and filters derive layers (a 200 Hz low-pass turns a body-fall into a meat sub layer, a
900 Hz high-pass keeps only the crack of a firework blast). Each cut is measured (duration, onsets, peak, RMS,
centroid, band split, tonality, clipping) and scored for its pool's role; the best N cuts are written to
third_party/audio_library/sfx/curated_combat/<pool>/ as 48 kHz mono 16-bit WAV with a MANIFEST.json entry tracing
the source file, cut times, processing and licence. Pools of one exclusivity group never share a source file (the
explosion layers: a crack, body, sub, debris or tail never come from the same recording).
tools/audio/combat/pool_files.json (read by pools.py) lists the chosen files per pool.
"""
import argparse, fnmatch, glob, json, pathlib, re, sys

import numpy as np
from scipy.signal import butter, find_peaks, resample_poly, sosfiltfilt

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "footsteps"))
from common import RATE, ROOT, SFX, decode, licence_for, licence_table, rel, write_wav16  # noqa: E402

OUT = SFX / "curated_combat"
POOL_FILES = HERE / "pool_files.json"
SCRATCH = ROOT / "build/agent_combat"
HOP = int(RATE * 0.005)
BANNED_SRC = ("mixkit/", "soundjay/", "soundbible/", "freesoundslibrary/")  # never used here (licence policy)

C = "sonniss_archive/combat/"
SD = "sonniss_archive/sfx_design/"
OGA = "opengameart/"
S26 = "sonniss/2026/"


def S(pattern, **kw):
    return (pattern, kw)


# pool: role (scoring), group (exclusive sources), n (cuts kept), dur (min, max s), mode, per_file, sources
SPECS = {
    # ---------------------------------------------------------------- explosions (group xp)
    "cb_xp_crack": dict(role="crack", group="xp", n=12, dur=(.08, .4), mode="slice", per_file=3, gap=.06, hp=900, maxlen=.35,
                        src=[S(C + "Sound Villain – Fireworks Malta/*"), S(C + "Bombay Sonic - Fireworks/*"),
                             S(C + "InspectorJ - Essentials 03 Fireworks/*"), S(SD + "xp_crack/*"),
                             S(OGA + "boom-pack-1/boom1.wav"), S(OGA + "boom-pack-1/boom4.wav"),
                             S(S26 + "Ivo Vicic - Fireworks FX/*"), S(C + "Gladestock Studios - Naval Warfare/*")]),
    "cb_xp_body": dict(role="body", group="xp", n=12, dur=(.35, 1.8), mode="head", per_file=1, maxlen=1.6,
                       src=[S(C + "Gamemaster Audio -  Explosion Sound Pack/explosion_large_no_tail_03.flac"),
                            S(C + "Gamemaster Audio -  Explosion Sound Pack/explosion_med_long_tail_01.flac"),
                            S(C + "Stefano Cremona - Explosions/BigExplosion02.flac"),
                            S(C + "Bluezone Corporation - War Zone (Designed Explosions)/*"),
                            S(C + "Airborne Sound - Battlefield Howitzers/*"), S(C + "Double Trouble Audio - Tanks and Jet/*"),
                            S(SD + "xp_body/*"), S(SD + "xp_core/*"), S(OGA + "boom-pack-2/*"),
                            S(OGA + "2-high-quality-explosions/explode.wav"), S(OGA + "big-explosion-0/*"),
                            S(OGA + "150-combat-sound-effects/03_explosions_destruction/*xplosion*"),
                            S(OGA + "150-combat-sound-effects/03_explosions_destruction/*Bomb*")]),
    "cb_xp_sub": dict(role="sub", group="xp", n=10, dur=(.3, 2.2), mode="head", per_file=1, lp=160, maxlen=2.0,
                      src=[S(C + "344 Audio - Low Frequency Elements/*"), S(C + "BluezoneCorp - Modern Cinematic Impact/*"),
                           S(C + "Jake Fielding - Haunted Metal Vol.1 - Cinematic Hits & Impacts/*"), S(SD + "xp_sub/*"),
                           S(S26 + "Cinematic Sound Design - Colossal Impacts/*"),
                           S(S26 + "Federico Soler - Effective Trailer Booms Vol. 2/*"),
                           S(C + "Rock The Speakerbox - Broken/*")]),
    "cb_xp_tail": dict(role="tail", group="xp", n=10, dur=(1.2, 3.6), mode="head", per_file=1, lp=2500, fade_in=.06, maxlen=3.4,
                       src=[S(C + "Gamemaster Audio -  Explosion Sound Pack/explosion_far_distant_02.flac"),
                            S(C + "Stefano Cremona - Explosions/FarExplosion03.flac"), S(C + "Pole Position - The Warfare Library/*"),
                            S(C + "Bluezone Corporation - KOSMONAUT - CINEMATIC/*"), S(C + "Leslie Reid - STRANGE WORLDS PART 2/*"),
                            S(C + "344 Audio - Trailer Instruments Designed/*"), S(SD + "xp_rumble/*"),
                            S(C + "Justsoundeffects - Stones and Debris/DESTRClpse*")]),
    "cb_xp_debris_stone": dict(role="debris", group="xp", n=10, dur=(.5, 2.6), mode="slice", per_file=2, gap=.35, maxlen=2.4,
                               src=[S(C + "Mattia Cellotto - Rocks Momentum/*"), S(C + "Alexander Kopeikin - Rocks/*"),
                                    S(C + "BluezoneCorp - Building Collapse/*"), S(C + "BluezoneCorp - Demolisher - Robot/*"),
                                    S(C + "Tatak Audio - Rocks and Debris/*"), S(C + "BlueZone - District 10 Mothership Sound Effects/*"),
                                    S(C + "Justsoundeffects - Stones and Debris/CERMCrsh*"), S(SD + "xp_debris_stone/*")]),
    "cb_xp_debris_wood": dict(role="debris", group="xp", n=9, dur=(.3, 2.2), mode="slice", per_file=2, gap=.3, maxlen=2.0,
                              src=[S(C + "InspectorJ - Wooden Fence Destruction/*"), S(SD + "xp_debris_wood/*"),
                                   S(OGA + "35-wooden-crackshitsdestructions/wood_impact/impactwood*")]),
    "cb_xp_debris_metal": dict(role="debris", group="xp", n=9, dur=(.3, 2.4), mode="slice", per_file=2, gap=.3, maxlen=2.2,
                               src=[S(C + "Mechanical Wave - Undoing-Computer/*"), S(C + "Mechanical Wave - Torturing Metal/*"),
                                    S(C + "Alexander Kopeikin - Black Metal/*"), S(SD + "xp_debris_metal/*")]),
    "cb_fire_burst": dict(role="fire", group="xp", n=7, dur=(.4, 2.2), mode="head", per_file=1, maxlen=2.0,
                          src=[S(SD + "magic_fire/*"), S(S26 + "Epic Stock Media - Elemental Mutation Whooshes and Impacts/FIRE*"),
                               S(OGA + "fire-staff-sound-effects/*"), S(OGA + "7-ghast-sounds/*/ghast_fireball*"),
                               S(OGA + "fire_explosion/fireball-1/*"), S("99sounds/99-sound-effects/*/WAV/Whoosh - Trapped Firecracker.wav")]),
    # ---------------------------------------------------------------- gore and flesh (group gore)
    "cb_blood_spray": dict(role="spray", group="gore", n=14, dur=(.15, 1.1), mode="slice", per_file=4, gap=.12, maxlen=1.0,
                           src=[S(C + "Coll Anderson - Deer/*"), S(C + "PMSFX - BLOODBATH/*"),
                                S(C + "Soundopolis - Gore Toolkit HD/Bloody_Squish*"), S(C + "SoundMorph - Gore/*Blood_Splatter*"),
                                S(SD + "blood_spray/*"), S(SD + "flesh_hit/Punch_Spurt*"), S(SD + "gore/*squirt*")]),
    "cb_drip": dict(role="drip", group="gore", n=12, dur=(.04, .45), mode="slice", per_file=5, gap=.05, gate=20.0, maxlen=.4,
                    src=[S(C + "Pole Position - The Gut-Wrenching Gore Library/Drip Watermelon*"),
                         S(OGA + "ghost/horror-sound-effects-library/Blood_Drip_*"), S("**/Blood-Squeeze_Drip_045.flac")]),
    "cb_gib_small": dict(role="slap", group="gore", n=16, dur=(.06, .6), mode="slice", per_file=3, gap=.08, maxlen=.55,
                         src=[S(OGA + "12-wet-towel-hittingfallingpunching-floor-sounds/*"), S(OGA + "8-wet-squish-slurp-impacts/*"),
                              S(C + "PMSFX - Lethal Blow/*"), S(C + "Justsoundeffects - Gore Mini Pack/GOREFlsh*"),
                              S(C + "Ancora Audio - VEGECIDE!/*"), S(C + "Jeffrey Mengyan – Vegetable Carnage/*"),
                              S(OGA + "squish-sounds-effects/*"), S("bigsoundbank/gore_viscera/*"),
                              S("bigsoundbank/flesh_impact_bone/gore-*")]),
    "cb_gib_big": dict(role="meat", group="gore", n=12, dur=(.15, 1.3), mode="slice", per_file=2, gap=.15, maxlen=1.2,
                       src=[S(C + "Red Libraries - Bodyfall/*"), S(SD + "gore/Heavy Body Crunch*"), S(SD + "gore/Smash_Gore*"),
                            S(SD + "gore/gore - flesh and bone crunch wet*"), S(SD + "gore/Beheading*"),
                            S(S26 + "Epic Stock Media - Halloween Game*/GORESplt*"), S(C + "SoundMorph - Gore/*Shovel*"),
                            S(SD + "gore/GORE - Head_Explode*"), S(S26 + "Epic Stock Media - Tower Defense Game/WOODImpt*"),
                            S("**/RL_bodyfall_Dirt*")]),
    "cb_bone_snap": dict(role="snap", group="gore", n=16, dur=(.05, .7), mode="slice", per_file=3, gap=.08, maxlen=.6,
                         src=[S(C + "Justsoundeffects - Gore Mini Pack/GOREBone*"),
                              S(C + "Articulated Sounds - Bones & Blood - Gore Elements/GORE Crack*"),
                              S(C + "Pole Position - The Gut-Wrenching Gore Library/Break Kale*"),
                              S(OGA + "gore_bone/Deep_Break_*"), S(OGA + "gore_bone/Wet_Break_*"), S(SD + "bone_crack/*"),
                              S(SD + "bone/Bone Cracking*"), S("**/PD39,Polystyrene,Snap,Bone*"),
                              S("wikimedia/combat/Bones_breaking*")]),
    "cb_guts": dict(role="guts", group="gore", n=12, dur=(.25, 1.6), mode="slice", per_file=3, gap=.2, maxlen=1.5,
                    src=[S(C + "Coll Anderson - Gore/*"), S(C + "DsoundE - House of Horrors - Complete Pack/Zombie biting*"),
                         S(C + "MatiasMacSD - Mutation/*"), S(C + "Soundopolis - Gore Toolkit HD/Flesh_Cut*"), S(SD + "guts/*"),
                         S("**/Gore,Slime,Creature,Meat,Blood*"), S("bigsoundbank/flesh_impact_bone/tripes*")]),
    "cb_flesh_tear": dict(role="tear", group="gore", n=12, dur=(.15, 1.1), mode="slice", per_file=3, gap=.12, maxlen=1.0,
                          src=[S(C + "344 Audio - Flesh, Bones & Gore/*"), S(C + "Mechanical Wave - Vegetable Massacres/*"),
                               S(SD + "flesh_tear/*"), S("**/EFX SD GORE Fast Rip*"), S("**/Attack_Gore_Flesh_Rip*"),
                               S("**/Crunch_Rip_024*"), S("**/EFX SD Flesh Pry*"), S("**/EFX SD GORE Flesh Pry*"),
                               S(C + "Articulated Sounds - Bones & Blood - Gore Elements/GORE Impact stab*"),
                               S(C + "DsoundE - House of Horrors - Complete Pack/Body flesh*"),
                               S(C + "Game Audio Factory - GAFSFX01 - Dark Materials/*")]),
    "cb_gore_sub": dict(role="meatsub", group="gore", n=8, dur=(.15, 1.0), mode="slice", per_file=2, gap=.15, lp=200, maxlen=.9,
                        src=[S(SD + "gore_sub/*"), S("bigsoundbank/flesh_impact_bone/body-fall*"),
                             S(OGA + "40-wet-towel-clubpoundhitattack-sounds/*"), S(S26 + "344 Audio - Cinematic Fight Vol. 1/FGHTImpt*"),
                             S("**/RL_bodyfall_Concrete*"), S("bigsoundbank/flesh_impact_bone/punch-*"), S(OGA + "37-hitspunches/*")]),
    "cb_slime_burst": dict(role="slime", group="gore", n=12, dur=(.12, 1.2), mode="slice", per_file=3, gap=.12, maxlen=1.1,
                           src=[S(SD + "slime_burst/*"), S(SD + "slime/*"), S("**/Borax,Impact,Slime,Gore*"), S("**/Jelly,Movement,Gore*"),
                                S("bigsoundbank/flesh_impact_bone/gore-pepper*"), S("bigsoundbank/flesh_impact_bone/gore-zucchini*"),
                                S(OGA + "2-wooden-squish-splatter-sequences/*")]),
    # ---------------------------------------------------------------- enemy voices and bodies (group voice)
    "cb_orc_death": dict(role="voice", group="voice", n=12, dur=(.4, 2.3), mode="slice", per_file=3, gap=.25, maxlen=2.2,
                         src=[S(OGA + "15-monster-gruntpaindeath-sounds/monster/death*"), S(OGA + "orc-voice/ORC DIES.wav"),
                              S(SD + "orc_death/*"), S(SD + "orc/Monster_Pain_Death*"),
                              S(C + "Articulated Sounds - Camel Growl Vocalizations/*", pitch=.92),
                              S(C + "Sounds Great - Orc Creature Library/*"), S(C + "Phase 4 Libraries - Monster Roars/*"),
                              S(S26 + "Epic Stock Media - Humanoid Creatures Vol 4*/CREAHmn*")]),
    "cb_orc_hurt": dict(role="voice", group="voice", n=12, dur=(.12, .9), mode="slice", per_file=3, gap=.15, maxlen=.85,
                        src=[S(OGA + "15-monster-gruntpaindeath-sounds/monster/pain*"), S(OGA + "15-monster-gruntpaindeath-sounds/monster/grunt*"),
                             S(SD + "orc_hurt/*"), S(SD + "orc/Creature_Monster_Pain*"), S(OGA + "orc-voice/ORC GRUNT*"),
                             S(OGA + "80-cc0-creature-sfx/hurt_*"), S(OGA + "80-cc0-rpg-sfx/creature_hurt_*")]),
    "cb_male_death": dict(role="voice", group="voice", n=12, dur=(.35, 2.0), mode="head", per_file=1, maxlen=1.9,
                          src=[S(SD + "male_death/*"), S(C + "344 Audio - Medieval Battle/*"), S(C + "Bottle Rocket Fx - Scream/*"),
                               S(C + "UberDuo - Inhale – Owen – Character Playset/*"), S(C + "SoundBits -  Screams & Shouts 2 - Humans/*"),
                               S(OGA + "zombie-skeleton-monster-voice-effects/*/humanDeath*"), S(OGA + "male-dead-voice/*")]),
    "cb_male_hurt": dict(role="voice", group="voice", n=10, dur=(.1, .7), mode="head", per_file=1, maxlen=.7,
                         src=[S(OGA + "15-vocal-male-strainhurtpainjump-sounds/slightscream-*")]),
    "cb_armour_fall": dict(role="clank", group="voice", n=10, dur=(.25, 1.6), mode="slice", per_file=2, gap=.2, maxlen=1.5,
                           src=[S(SD + "armour_fall/*"), S("bigsoundbank/armour_metal/*"), S("**/RL_bodyfall_Metal*"),
                                S(SD + "blade_metal/Chainmail*"), S(SD + "blade_metal/Plate*"),
                                S(OGA + "fantasy-weapons-and-apparel-sfx-library/**/*rmor*"),
                                S(OGA + "fantasy-weapons-and-apparel-sfx-library/**/*plate*"),
                                S(OGA + "fantasy-weapons-and-apparel-sfx-library/**/*chain*")]),
    "cb_bone_collapse": dict(role="rattle", group="voice", n=12, dur=(.3, 2.0), mode="slice", per_file=2, gap=.25, maxlen=1.9,
                             src=[S(SD + "bone_collapse/*"), S(OGA + "gore_bone/bonessoundfx.ogg"), S(OGA + "gore_bone/bones-2.wav"),
                                  S(OGA + "gore_bone/multiple_cracks_1.wav")],
                             # skeleton collapses built from dry bone one-shots (a pile falling: a burst, then settling rattles)
                             compose=dict(n=8, hits=(10, 16), span=(.55, 1.1), seed=19,
                                          src=[S(OGA + "bones-rattle/*"), S(SD + "bone/*"), S(OGA + "100-cc0-metal-and-wood-sfx/wood_cracking_*")])),
    "cb_spectral_wail": dict(role="voice", group="voice", n=12, dur=(.7, 3.0), mode="slice", per_file=2, gap=.35, maxlen=2.8,
                             src=[S(SD + "spectral_wail/*"), S("bigsoundbank/ghost_wail/*"), S(OGA + "ghost/phantom-scream/*"),
                                  S(OGA + "ghost/ghost-pain/*"), S(C + "Justsoundeffects - Horror Jumpscares/DSGNStngr_Horrifying*"),
                                  S(C + "344 Audio - Jump Scares/*"), S(C + "Federico Soler Fernandez - Complex Cinematic Horror Sounds/*"),
                                  S(S26 + "SoundBits - Vox Bestiae*/CREAEthr*"), S(OGA + "7-ghast-sounds/*/ghast_hurt*")]),
    "cb_rat_squeal": dict(role="voice", group="voice", n=12, dur=(.12, .9), mode="slice", per_file=3, gap=.1, maxlen=.85,
                          src=[S("bigsoundbank/sfx_design/rat_squeal/*"), S(OGA + "sfx_design/rat/*"),
                               S(C + "Articulated Sounds - Pig Farm Animal Groan/ANIMAL FARM Pig, Baby*", pitch=1.7),
                               S(C + "Coll Anderson - Pig/EFX SD Pig 08*", pitch=1.8)]),
    "cb_insect_death": dict(role="voice", group="voice", n=12, dur=(.25, 1.5), mode="slice", per_file=3, gap=.15, maxlen=1.4,
                            src=[S(C + "Soundmind - Predatory Birds/*", pitch=1.2), S(C + "Jake Fielding - Red Kite/*", pitch=1.25),
                                 S(SD + "insect_death/*"), S(SD + "insect/Creature Screeches*"), S(OGA + "spider_insect/insect-or-alien-scream/*"),
                                 S(OGA + "80-cc0-creature-sfx/bug_*"), S(S26 + "SoundBits - Vox Bestiae*/CREAInsc*")]),
    "cb_carapace": dict(role="snap", group="voice", n=10, dur=(.06, .7), mode="slice", per_file=3, gap=.08, maxlen=.6,
                        src=[S("**/Bluezone_BC0263_creature_crab_organic_texture_carapace*"), S("**/Celery,Bite,Crunch*"),
                             S("**/Leeks,Break,Bone*"), S(C + "BlueZone - Organic Lifeform Textures/*"),
                             S(OGA + "2-wooden-squish-splatter-sequences/*")]),
    "cb_wolf_yelp": dict(role="voice", group="voice", n=12, dur=(.15, 1.3), mode="slice", per_file=3, gap=.12, maxlen=1.2,
                         src=[S(SD + "wolf_yelp/*"), S(C + "Coll Anderson - Dog/*Wimper*"), S(C + "Coll Anderson - Dog/*Fight*"),
                              S(C + "Soundopolis - Dogs/*"), S(C + "Ivo Vicic - European mountain forest animals and soundscapes/*"),
                              S(OGA + "sfx_design/wolf_yelp/*")]),
    "cb_troll_death": dict(role="voice", group="voice", n=10, dur=(.8, 2.8), mode="slice", per_file=2, gap=.3, maxlen=2.6,
                           src=[S(SD + "troll_death/*"), S(SD + "troll/troll_monster_death*"), S(OGA + "sfx_design/troll_death/die-*"),
                                S(C + "Articulated Sounds - Yeti Monster/*"), S(C + "TheLibrarybyEmptySea - SeaMonsters 2/*Groany*"),
                                S(C + "Gage Freeman - Alien Voices/*Deep*"), S(C + "Leslie Reid - STRANGE WORLDS 3/*", pitch=.85)]),
    "cb_troll_hurt": dict(role="voice", group="voice", n=10, dur=(.2, 1.1), mode="slice", per_file=2, gap=.15, maxlen=1.0,
                          src=[S(C + "Gamemaster Audio - Animal Sounds/*"), S(OGA + "sfx_design/troll_death/hit-*"),
                               S(SD + "troll/troll_monster_hurt*"), S(OGA + "80-cc0-creature-sfx/troll_*"),
                               S(OGA + "80-cc0-creature-sfx/grunt_*"), S(C + "SmartSoundFX - Monsters/BEAST*")]),
    "cb_treant_groan": dict(role="voice", group="voice", n=8, dur=(.8, 2.8), mode="slice", per_file=2, gap=.3, maxlen=2.6,
                            src=[S(SD + "beast/*", pitch=.72), S(S26 + "344 Audio - Dinosaurs Vol. 2/*Herbivore*", pitch=.7),
                                 S(OGA + "bear-growls/*", pitch=.7)]),
    "cb_wood_splinter": dict(role="debris", group="voice", n=10, dur=(.2, 2.0), mode="slice", per_file=2, gap=.25, maxlen=1.9,
                             src=[S(SD + "wood_splinter/*"), S(SD + "wood_break/*"), S(OGA + "35-wooden-crackshitsdestructions/wood_impact/crack*"),
                                  S(OGA + "100-cc0-metal-and-wood-sfx/wood_breaking_*"), S(OGA + "75-cc0-breaking-falling-hit-sfx/bfh1_wood_breaking_*")]),
    "cb_demon_death": dict(role="voice", group="voice", n=12, dur=(.6, 2.5), mode="slice", per_file=2, gap=.3, maxlen=2.4,
                           src=[S(SD + "demon_death/*"), S(SD + "demon/6Monsters*"), S(SD + "screech/*"), S(OGA + "demon-voice/DL DEMON DIES.wav"),
                                S(OGA + "demon-voice/DL DEMON GROWL*"), S(C + "Justsoundeffects - Horror Jumpscares/DSGNStngr_Pig*", pitch=.82),
                                S(C + "David Dumais Audio - Monster Sound FX Pack 1/*"), S(C + "David Dumais Audio - Monster Sound FX Pack 2/*"),
                                S(C + "SmartSoundFX - Monsters/HELLHOUND*"), S("wikimedia/combat/Monster_growls*")]),
    "cb_imp_death": dict(role="voice", group="voice", n=10, dur=(.25, 1.3), mode="slice", per_file=3, gap=.15, maxlen=1.2,
                         src=[S(C + "Coll Anderson - Pig/EFX SD Pig 07*", pitch=1.12), S(C + "Mechanical Wave - Farm Animals/*", pitch=1.1),
                              S(C + "TheLibrarybyEmptySea - SeaMonsters 2/*Tiny*"), S(C + "Gage Freeman - Alien Voices/*Small*"),
                              S(C + "InspectorJ - Hidden Voices- Bodyboard/*"), S(OGA + "80-cc0-creature-sfx/scream_*"),
                              S(OGA + "monster-or-beast-sounds/*/Dieing pixie.wav"), S("wikimedia/combat/Yellow_Baboon*", pitch=1.15)]),
    "cb_undead_death": dict(role="voice", group="voice", n=12, dur=(.6, 2.5), mode="slice", per_file=2, gap=.3, maxlen=2.4,
                            src=[S(SD + "undead_death/*"), S(C + "Coll Anderson - Monster Zombie Vocal/*"),
                                 S(OGA + "zombie-skeleton-monster-voice-effects/*/zombieDeath*"), S(OGA + "6-zombie-sounds/*/Death*"),
                                 S("bigsoundbank/undead_groan/*"), S(OGA + "undead-moans/*"),
                                 S(S26 + "Epic Stock Media - Humanoid Creatures Vol 4*/VOXReac*"),
                                 S(OGA + "monster-or-beast-sounds/*/Dieing Beast.wav")]),
    "cb_reptile_death": dict(role="voice", group="voice", n=10, dur=(.35, 2.0), mode="slice", per_file=3, gap=.2, maxlen=1.9, min_tonal=0,
                             src=[S(SD + "reptile_death/*"), S(S26 + "344 Audio - Dinosaurs Vol. 1/ANMLRept_Raptor*"),
                                  S(S26 + "344 Audio - Dinosaurs Vol. 1/ANMLRept_Hatchling*"), S(SD + "reptile/Hisses Dry*"),
                                  S(SD + "reptile/DRY_Raptor*"), S(SD + "reptile/Creature Hiss*"), S("wikimedia/combat/Rattlesnake*"),
                                  S(C + "Articulated Sounds - Pig Farm Animal Groan/*Groan*", pitch=1.25)]),
    "cb_slime_voice": dict(role="voice", group="voice", n=10, dur=(.25, 1.6), mode="slice", per_file=3, gap=.2, maxlen=1.5, min_tonal=.15,
                           src=[S(OGA + "slimy-monster-or-murder-sounds9/*"), S(S26 + "SoundBits - Vox Bestiae*/CREAAqua*"),
                                S(C + "Coll Anderson - Pig/EFX SD Pig 07 Squeal 20*", pitch=1.45)]),
}

ROLES_NOISE = {"crack", "body", "sub", "tail", "debris", "fire", "spray", "drip", "slap", "meat", "snap", "guts", "tear",
               "meatsub", "slime", "clank", "rattle"}


# ------------------------------------------------------------------------------------------------ signal helpers
def envelope_db(x):
    n = len(x) // HOP
    if n < 2:
        return np.full(1, -120.0)
    fr = x[: n * HOP].reshape(n, HOP)
    rms = np.sqrt(np.mean(fr * fr, axis=1) + 1e-14)
    return 20 * np.log10(np.convolve(rms, [.5, .5], mode="same") + 1e-12)


def count_onsets(x, rel_db=10.0, sep=.1):
    env = envelope_db(x)
    if len(env) < 3:
        return 1
    pk, _ = find_peaks(env, height=env.max() - rel_db, prominence=9.0, distance=max(1, int(sep / .005)))
    return max(1, len(pk))


def tonality(x):
    """Peak normalised autocorrelation at 70-1000 Hz lags over the loudest 100 ms (voice/music ~0.6-0.95, noise < 0.35)."""
    w = int(RATE * .1)
    if len(x) <= w:
        seg = x
    else:
        c = np.cumsum(np.concatenate([[0.], x * x]))
        i = int(np.argmax(c[w:] - c[:-w]))
        seg = x[i:i + w]
    seg = seg - seg.mean()
    if len(seg) < 400 or not np.any(seg):
        return 0.0
    f = np.fft.rfft(seg, n=2 * len(seg))
    ac = np.fft.irfft(f * np.conj(f))[: len(seg)]
    ac /= ac[0] + 1e-18
    lo, hi = int(RATE / 1000), int(RATE / 70)
    return float(np.clip(ac[lo:hi].max(), 0, 1))


def bands(x):
    n = 1 << int(np.ceil(np.log2(max(len(x), 2048))))
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x)), n=n)) ** 2
    f = np.fft.rfftfreq(n, 1 / RATE)
    tot = spec.sum() + 1e-18
    b = lambda a, c: float(spec[(f >= a) & (f < c)].sum() / tot)
    return {"centroid": float((spec * f).sum() / tot), "sub": b(0, 150), "low": b(150, 600), "mid": b(600, 2000),
            "hi": b(2000, 6000), "air": b(6000, 24000)}


def loud50(x):
    w = int(RATE * .05)
    if len(x) <= w:
        return float(np.sqrt(np.mean(x * x)) + 1e-12)
    c = np.cumsum(np.concatenate([[0.], x * x]))
    return float(np.sqrt((c[w:] - c[:-w]).max() / w) + 1e-12)


def clipped(raw, a, b):
    seg = np.abs(raw[max(0, a):max(a + 1, b)]) >= .999
    if not seg.any():
        return False
    return bool((np.convolve(seg.astype(np.int8), np.ones(3, np.int8), mode="valid") >= 3).any())


def features(x, clip):
    b = bands(x)
    return {"dur": round(len(x) / RATE, 3), "onsets": count_onsets(x), "peak_db": round(20 * np.log10(np.max(np.abs(x)) + 1e-12), 1),
            "rms_db": round(20 * np.log10(np.sqrt(np.mean(x * x)) + 1e-12), 1), "loud50_db": round(20 * np.log10(loud50(x)), 1),
            "centroid": round(b["centroid"]), **{k: round(v, 3) for k, v in b.items() if k != "centroid"},
            "tonality": round(tonality(x), 3), "clip": bool(clip)}


def fade(x, fin=.003, fout=.03):
    x = x.copy()
    a = max(1, min(len(x) // 4, int(RATE * fin)))
    x[:a] *= .5 - .5 * np.cos(np.linspace(0, np.pi, a))
    b = max(1, min(len(x) // 3, int(RATE * fout)))
    x[-b:] *= .5 + .5 * np.cos(np.linspace(0, np.pi, b))
    return x


def condition(x):
    """Loudest 50 ms to -20 dBFS RMS, sample peak at most -1 dBFS (the engine renormalises to -18 at load)."""
    g = min(10 ** (-20 / 20) / loud50(x), 10 ** (-1 / 20) / (np.max(np.abs(x)) + 1e-12))
    return x * g


# ------------------------------------------------------------------------------------------------ cutting
def events(x, gap, gate_db=34.0):
    """(start, end) sample ranges of events: envelope above (max - gate_db) and -66 dBFS, gaps < `gap` s merged."""
    env = envelope_db(x)
    thr = max(env.max() - gate_db, -66.0)
    on = env > thr
    if not on.any():
        return []
    idx = np.flatnonzero(on)
    segs, s, p = [], idx[0], idx[0]
    g = max(1, int(gap / .005))
    for i in idx[1:]:
        if i - p > g:
            segs.append((s, p)); s = i
        p = i
    segs.append((s, p))
    out = []
    for a, b in segs:
        # tail: extend while the envelope stays above the -50 dB of the event's peak (natural decay kept)
        pk = env[a:b + 1].max()
        e = b
        while e + 1 < len(env) and env[e + 1] > pk - 48 and env[e + 1] > -80 and (e + 1 - b) < int(1.5 / .005):
            if on[e + 1] and e + 1 > b + g:
                break
            e += 1
        out.append((max(0, a * HOP - int(RATE * .006)), min(len(x), (e + 1) * HOP)))
    return out


def process(path, spec, opts):
    raw = decode(path)
    if raw.size < RATE * .03:
        return []
    x = raw
    pitch = opts.get("pitch", 1.0)
    if pitch != 1.0:  # played back faster/slower: pitch and time together (tape-style)
        up, down = 100, int(round(100 * pitch))
        x = resample_poly(x, up, down)
    if spec.get("hp"):
        x = sosfiltfilt(butter(4, spec["hp"], "highpass", fs=RATE, output="sos"), x)
    if spec.get("lp"):
        x = sosfiltfilt(butter(4, spec["lp"], "lowpass", fs=RATE, output="sos"), x)
    x = sosfiltfilt(butter(2, 28, "highpass", fs=RATE, output="sos"), x)
    evs = events(x, spec.get("gap", .25), spec.get("gate", 34.0))
    if spec["mode"] == "head":
        evs = evs[:1] if evs else []
        if evs and spec["role"] in ("tail", "body", "sub", "fire", "voice"):
            # keep the whole first event plus its decay up to maxlen even across short dips
            evs = [(evs[0][0], min(len(x), evs[0][0] + int(spec["maxlen"] * RATE)))]
    cuts = []
    for a, b in evs:
        b = min(b, a + int(spec["maxlen"] * RATE))
        seg = x[a:b]
        if len(seg) < RATE * spec["dur"][0]:
            continue
        # trim trailing quiet (-54 dB below the cut's peak, like the engine) before the fade
        env = envelope_db(seg)
        keep = np.flatnonzero(env > env.max() - 54)
        if keep.size:
            seg = seg[: min(len(seg), (keep[-1] + 1) * HOP)]
        if len(seg) < RATE * spec["dur"][0]:
            continue
        seg = fade(seg, fin=spec.get("fade_in", .003), fout=min(.12, .2 * len(seg) / RATE))
        clip = clipped(raw, int(a * pitch), int((a + len(seg)) * pitch))
        cuts.append((seg, a / RATE, (a + len(seg)) / RATE, features(seg, clip)))
    return cuts


# ------------------------------------------------------------------------------------------------ scoring
def score(role, f, spec):
    lo, hi = spec["dur"]
    d = f["dur"]
    fit = 1.0 - min(1.0, max(0.0, (lo - d) / lo if d < lo else (d - hi) / hi))
    t = f["tonality"]
    if f["clip"]:
        fit -= .3
    if role == "voice":
        # a voice: voiced (periodic), one or two main gestures
        mt = spec.get("min_tonal", .3)
        return 1.6 * min(t, .9) * (1 if mt >= .3 else .3) + .6 * fit - .12 * max(0, f["onsets"] - 2) - (2.0 if t < mt else 0)
    tmax = .93 if role in ("debris", "snap", "clank", "rattle") else .8
    if t > tmax and role not in ("sub", "meatsub"):  # music/tonal check for noise roles
        return -5
    one = -.25 * max(0, f["onsets"] - 1)
    if role == "crack":
        return 2.0 * (f["hi"] + .5 * f["air"]) - 1.0 * f["sub"] + .5 * fit + one
    if role == "body":
        return 1.2 * (f["low"] + f["sub"]) + .6 * f["mid"] - .6 * f["air"] + .5 * fit + .5 * one
    if role in ("sub", "meatsub"):
        return 2.5 * f["sub"] + .5 * fit + .5 * one
    if role == "tail":
        return 1.0 * (f["sub"] + f["low"]) + .8 * fit + (.4 if d > 1.8 else 0)
    if role == "debris":
        return .8 * (f["mid"] + f["hi"]) + .8 * fit + .05 * min(f["onsets"], 6)
    if role == "fire":
        return .8 * (f["low"] + f["mid"]) + fit
    if role == "spray":
        return 1.5 * (f["hi"] + f["air"]) + .8 * fit + .5 * one - .8 * t
    if role == "drip":
        return .6 * (f["mid"] + f["hi"]) + fit + one
    if role == "slap":
        return 1.0 * (f["low"] + f["mid"]) + .8 * fit + 1.0 * one - .6 * t
    if role == "meat":
        return 1.2 * (f["sub"] + f["low"]) + .4 * f["mid"] + .8 * fit + .6 * one
    if role == "snap":
        return 1.2 * (f["mid"] + f["hi"]) + .8 * fit + .8 * one
    if role in ("guts", "slime"):
        return .9 * (f["low"] + f["mid"]) + .8 * fit + .3 * one - .4 * t
    if role == "tear":
        return .9 * (f["mid"] + f["hi"]) + .8 * fit + .3 * one
    if role in ("clank", "rattle"):
        return .9 * (f["mid"] + f["hi"]) + .8 * fit + .03 * min(f["onsets"], 8)
    return fit


def compose(spec, lic_tab):
    """Composite skeleton collapses: real dry bone one-shots placed like a pile falling (burst, then settling)."""
    c = spec["compose"]
    rng = np.random.default_rng(c["seed"])
    hits, srcs = [], []
    for pattern, opts in c["src"]:
        for p in expand(pattern):
            lic = licence_for(p, lic_tab)
            if lic is None:
                continue
            raw = decode(p)
            for a, b in events(raw, .04, 30.0):
                seg = raw[a:min(b, a + int(.35 * RATE))]
                if len(seg) > RATE * .02:
                    hits.append((fade(seg, fout=.01), rel(p), lic))
    out = []
    for k in range(c["n"]):
        n = int(rng.integers(c["hits"][0], c["hits"][1] + 1))
        span = rng.uniform(*c["span"])
        # first third of the hits inside 60 ms (the collapse), the rest spread with growing gaps (pieces settling)
        burst = max(2, n // 3)
        times = list(np.sort(rng.uniform(0, .06, burst)))
        gaps = rng.uniform(.4, 1.6, n - burst) * np.linspace(.6, 1.8, n - burst)
        times += list(.06 + np.cumsum(gaps / gaps.sum() * (span - .06)))
        buf = np.zeros(int((span + .4) * RATE))
        used = []
        for i, t in enumerate(times):
            seg, r, lic = hits[int(rng.integers(len(hits)))]
            pf = rng.uniform(.88, 1.14)
            seg = resample_poly(seg, 100, int(round(100 * pf)))
            g = 10 ** ((-3 * (i >= burst) - 11 * (i - burst) / max(1, n - burst) * (i >= burst) + rng.uniform(-2.5, 2.5)) / 20)
            seg = seg / (np.max(np.abs(seg)) + 1e-9) * g
            s0 = int(t * RATE)
            buf[s0:s0 + len(seg)] += seg[: len(buf) - s0]
            used.append(r)
        env = envelope_db(buf)
        keep = np.flatnonzero(env > env.max() - 54)
        buf = fade(buf[: (keep[-1] + 1) * HOP], fout=.08)
        out.append((buf, sorted(set(used)), [hits[0][2]]))
    return out, {h[1]: h[2] for h in hits}


def slug(s):
    return re.sub(r"[^A-Za-z0-9]+", "_", s).strip("_")[:60]


def expand(pattern):
    if pattern.startswith("**/"):
        hits = glob.glob(str(SFX / "**" / pattern[3:]), recursive=True)
    else:
        hits = glob.glob(str(SFX / pattern), recursive=True)
    out = []
    for h in sorted(hits):
        p = pathlib.Path(h)
        r = rel(p)
        if not p.is_file() or "curated_combat" in r or any(b in r for b in BANNED_SRC):
            continue
        if p.suffix.lower() not in (".wav", ".flac", ".ogg", ".mp3"):
            continue
        out.append(p)
    # prefer one format per stem (opengameart ships some packs as both .mp3 and .wav)
    seen, uniq = set(), []
    for p in sorted(out, key=lambda p: (p.parent, p.stem, p.suffix.lower() != ".wav")):
        if (p.parent, p.stem) in seen:
            continue
        seen.add((p.parent, p.stem)); uniq.append(p)
    return uniq


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pools", help="comma list (default all)")
    ap.add_argument("--report", action="store_true")
    a = ap.parse_args()
    if a.report:
        write_report(json.loads((OUT / "MANIFEST.json").read_text(encoding="utf-8")))
        return
    want = a.pools.split(",") if a.pools else list(SPECS)
    lic_tab = licence_table()
    for m in SFX.glob("*/*/MANIFEST*.json"):  # nested manifests (sonniss_archive/combat/) the footstep table skips
        if "curated_combat" in m.as_posix():
            continue
        try:
            data = json.loads(m.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        for e in data if isinstance(data, list) else []:
            if isinstance(e, dict) and e.get("file") and e.get("licence"):
                lic_tab[0].setdefault(e["file"].replace(chr(92), "/"), {
                    "licence": e["licence"], "licence_url": e.get("licence_url", ""),
                    "attribution_text": e.get("attribution_text", ""), "url": e.get("url", ""),
                    "title": e.get("path_in_bundle") or e.get("title", "")})
    used = {}  # group -> {source rel: pool}
    manifest, pool_files = [], {}
    old = {}
    if (OUT / "MANIFEST.json").exists() and a.pools:
        old = {e["file"]: e for e in json.loads((OUT / "MANIFEST.json").read_text(encoding="utf-8"))}
        for e in old.values():
            if e["pool"] not in want:
                used.setdefault(SPECS[e["pool"]]["group"], {})[e["source"]] = e["pool"]
    for pool in want:
        spec = SPECS[pool]
        grp = used.setdefault(spec["group"], {})
        cands = []
        for pattern, opts in spec["src"]:
            for p in expand(pattern):
                r = rel(p)
                if grp.get(r, pool) != pool:
                    continue  # another pool of this exclusivity group owns this recording
                lic = licence_for(p, lic_tab)
                if lic is None or re.search(r"BY-SA|GPL|SoundJay|Mixkit|personal", lic.get("licence", ""), re.I):
                    print("  skip (licence)", r); continue
                try:
                    cuts = process(p, spec, opts)
                except Exception as e:  # noqa: BLE001
                    print("  decode failed", r, e); continue
                cuts = [(score(spec["role"], c[3], spec), c, r, opts, lic) for c in cuts]
                cuts.sort(key=lambda t: -t[0])
                cands += cuts[: spec["per_file"]]
        cands.sort(key=lambda t: -t[0])
        chosen, per_src = [], {}
        for sc, c, r, opts, lic in cands:
            if len(chosen) >= spec["n"]:
                break
            if sc < -1:
                continue
            # spread: at most per_file from one recording, and prefer new recordings while others remain
            if per_src.get(r, 0) >= spec["per_file"]:
                continue
            chosen.append((sc, c, r, opts, lic)); per_src[r] = per_src.get(r, 0) + 1
        (OUT / pool).mkdir(parents=True, exist_ok=True)
        for f in (OUT / pool).glob("*.wav"):
            f.unlink()
        files = []
        if spec.get("compose"):
            comps, src_lic = compose(spec, lic_tab)
            for i, (buf, used_src, _) in enumerate(comps[: max(0, spec["n"] - len(chosen))]):
                dst = OUT / pool / f"composite_{i + 1:02d}.wav"
                write_wav16(dst, condition(buf))
                lics = sorted({src_lic[u]["licence"] for u in used_src})
                manifest.append({"file": rel(dst), "pool": pool, "role": spec["role"], "source": "composite", "sources": used_src,
                                 "start_s": 0, "end_s": round(len(buf) / RATE, 3), "pitch": 1.0, "filters": {},
                                 "processing": "composite of dry bone one-shots (pitch +-12 %, decaying settle), compose() in curate.py",
                                 "licence": "; ".join(lics), "licence_url": "",
                                 "attribution_text": "; ".join(sorted({src_lic[u].get("attribution_text", "") for u in used_src} - {""})),
                                 "source_url": "", "score": 0, "features": features(buf, False)})
                files.append(rel(dst))
        if len(chosen) + len(files) < spec["n"]:
            print(f"  {pool}: only {len(chosen) + len(files)} of {spec['n']} cuts")
        for sc, (seg, t0, t1, feat), r, opts, lic in chosen:
            grp[r] = pool
            name = f"{slug(pathlib.Path(r).stem)}_{int(t0 * 1000):06d}" + (f"_p{int(opts['pitch'] * 100)}" if opts.get("pitch") else "") + ".wav"
            dst = OUT / pool / name
            write_wav16(dst, condition(seg))
            proc = [k for k in ("hp", "lp") if spec.get(k)]
            manifest.append({"file": rel(dst), "pool": pool, "role": spec["role"], "source": r, "start_s": round(t0, 3),
                             "end_s": round(t1, 3), "pitch": opts.get("pitch", 1.0),
                             "filters": {k: spec[k] for k in proc}, "fade_in_s": spec.get("fade_in", .003),
                             "licence": lic.get("licence", ""), "licence_url": lic.get("licence_url", ""),
                             "attribution_text": lic.get("attribution_text", ""), "source_url": lic.get("url", ""),
                             "score": round(sc, 3), "features": feat})
            files.append(rel(dst))
        pool_files[pool] = files
        print(f"{pool:20s} {len(files):2d} cuts from {len(per_src)} recordings")
    if old:
        keep = [e for e in old.values() if e["pool"] not in want]
        manifest = keep + manifest
        prev = json.loads(POOL_FILES.read_text(encoding="utf-8")) if POOL_FILES.exists() else {}
        prev.update(pool_files); pool_files = prev
    manifest.sort(key=lambda e: e["file"])
    (OUT / "MANIFEST.json").write_text(json.dumps(manifest, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    POOL_FILES.write_text(json.dumps({k: pool_files[k] for k in SPECS if k in pool_files}, indent=1) + "\n", encoding="utf-8")
    write_report(manifest)


def write_report(manifest):
    SCRATCH.mkdir(parents=True, exist_ok=True)
    by = {}
    for e in manifest:
        by.setdefault(e["pool"], []).append(e)
    L = ["# Combat audio curation report", "",
         "Generated by `tools/audio/combat/curate.py`. Per clip: duration, onsets (envelope peaks within 10 dB of the loudest),",
         "peak/RMS/loudest-50 ms level of the written cut, spectral centroid, band split (sub <150 Hz, low 150-600, mid",
         "600-2k, hi 2-6k, air >6k), tonality (autocorrelation peak at 70-1000 Hz: voices 0.5-0.95, noise <0.35) and source",
         "clipping (peak >= 0.999). Pool summary first: medians and spread.", "",
         "| pool | n | recordings | dur med (min-max) | onsets med | centroid med | sub | low | mid | hi | air | tonal med | clipped src |",
         "| --- | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for pool in SPECS:
        es = by.get(pool, [])
        if not es:
            continue
        F = lambda k: np.array([e["features"][k] for e in es], dtype=float)
        d = F("dur")
        L.append(f"| {pool} | {len(es)} | {len({e['source'] for e in es})} | {np.median(d):.2f} ({d.min():.2f}-{d.max():.2f}) | "
                 f"{np.median(F('onsets')):.0f} | {np.median(F('centroid')):.0f} | " +
                 " | ".join(f"{np.median(F(k)):.2f}" for k in ("sub", "low", "mid", "hi", "air")) +
                 f" | {np.median(F('tonality')):.2f} | {int(sum(e['features']['clip'] for e in es))} |")
    L += [""]
    for pool in SPECS:
        es = by.get(pool, [])
        if not es:
            continue
        L += [f"## {pool} ({SPECS[pool]['role']})", "", "| file | dur | ons | peak | rms | centroid | sub/low/mid/hi/air | tonal | clip | source |",
              "| --- | ---: | ---: | ---: | ---: | ---: | --- | ---: | :-: | --- |"]
        for e in es:
            f = e["features"]
            L.append(f"| {pathlib.Path(e['file']).name} | {f['dur']:.2f} | {f['onsets']} | {f['peak_db']} | {f['rms_db']} | {f['centroid']} | "
                     f"{f['sub']:.2f}/{f['low']:.2f}/{f['mid']:.2f}/{f['hi']:.2f}/{f['air']:.2f} | {f['tonality']:.2f} | {'Y' if f['clip'] else ''} | "
                     f"{e['source'].split('/', 1)[-1][-70:]} @{e['start_s']}s{' x' + str(e['pitch']) if e['pitch'] != 1.0 else ''} |")
        L.append("")
    mix = SCRATCH / "mixcheck.md"
    if mix.exists():
        L += [mix.read_text(encoding="utf-8")]
    (SCRATCH / "report.md").write_text("\n".join(L) + "\n", encoding="utf-8")
    print("report ->", rel(SCRATCH / "report.md"))


if __name__ == "__main__":
    main()
