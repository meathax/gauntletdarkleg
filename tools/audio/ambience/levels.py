"""Per-level ambience design (docs/audio/AMBIENCE.md), read by tools/audio/build_sound_map.py through emit.py.

Every playable level (id = 0x8021CBE8 = realm << 8 | index) gets its own soundscape: looping beds (a main bed plus detail
layers, each line one of its takes chosen on level entry and looped alone) and spots, one-shots the engine places around
the listener every MIN..MAX seconds (frogs, drips, crows, distant howls), some of them fly-bys. Palettes are reusable
soundscapes; a level picks one and adds its own layers. Gains are relative inside a palette; emit.py calibrate measures
every level with the engine and writes the per-level trim (calibration.json) that brings it to its TARGET loudness.
Paths are relative to third_party/audio_library/sfx. Loop windows and one-shot slices cut from longer recordings
(tools/audio/ambience/cuts.py) live in <source>/ambience_cuts/.

What each level looks like was checked on offline renders of every gameplay snapshot (tools/edge_review/render_all.py);
the soundscape follows what is there: lava pools, waterfalls, braziers, rope bridges, chains, banners, boardwalks.
"""
import pathlib

LIB = pathlib.Path(__file__).resolve().parents[3] / "third_party/audio_library/sfx"

S = "sonniss_archive/"
S26 = "sonniss/2026/"
A = "bigsoundbank/ambience_beds/"
B = "bigsoundbank/"
BS = "bigsoundbank/ambience_spots/"
OGA = "opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_"
MX = "mixkit/ambience/"


def G(pattern):
    """Library files matching a glob (sorted), relative to the library root."""
    return sorted(p.relative_to(LIB).as_posix() for p in LIB.glob(pattern) if p.suffix.lower() in (".wav", ".flac", ".ogg", ".mp3"))


def C(name):
    """The takes of a cut (cuts.py): NAME.flac or NAME_1.flac, NAME_2.flac ... / NAME_01.flac ... in any ambience_cuts folder."""
    return G(f"*/ambience_cuts/{name}.flac") + G(f"*/ambience_cuts/{name}_[0-9].flac") + G(f"*/ambience_cuts/{name}_[0-9][0-9].flac")


def BSB(*stems):
    """BigSoundBank files by stem (older ids exist only as Ogg)."""
    out = []
    for s in stems:
        out += G(s + ".*")[:1]
    return out


# ---- one-shot pools for spots ------------------------------------------------------------------------------------
FROGS = ["soundbible/night_forest_ambience/2033-Frogs.wav"] + C("frog_croaks")
TOADS = C("midwife_toad") + C("midwife_toad_b")
BUBBLES = ["opengameart/40-cc0-water-splash-slime-sfx/bubble_01.ogg", "opengameart/40-cc0-water-splash-slime-sfx/bubble_03.ogg",
           "opengameart/40-cc0-water-splash-slime-sfx/splash_06.ogg"] + C("mud_blurps")
CROWS = [B + "night_forest_ambience/carrion-crow-1-s3461.flac", B + "night_forest_ambience/carrion-crow-3-s3463.flac",
         "opengameart/superpowers-assets-sound-effects/sound effects/western-fps-2d/raven-2.ogg", "soundbible/night_forest_ambience/935-Raven.wav"] \
    + BSB(BS + "crows-2-s0956", BS + "carrion-crow-2-s3462", BS + "carrion-crow-4-s3464", BS + "carrion-crow-5-s3465",
          BS + "crow-1-s2764", BS + "crow-2-s2765", BS + "crow-3-s2766", BS + "crow-4-s2767") + C("crow_caws") + C("raven_calls") + C("murder_of_crows")
OWLS = [B + "night_forest_ambience/tawny-owl-1-s1763.flac", B + "night_forest_ambience/tawny-owl-2-s1764.flac",
        B + "night_forest_ambience/tawny-owl-3-s3459.flac", "soundbible/night_forest_ambience/799-Hoot-Owl.wav"] \
    + BSB(BS + "tawny-owl-4-s3460") + C("tawny_hoots") + C("long_eared_owl") + C("long_eared_owl_b")
OWL_SCREECH = C("barn_owl_screech") + C("owl_screeches") + C("barn_owl_screech_b") + C("barn_owl_b") + C("owl_chirps")
WOLVES = ["soundbible/wolf_howl_snarl/2132-Wolf-Howling-Yipping.wav", "wikimedia/wolf_howls/Mean5th_Wolf_5th.ogg"] \
    + C("wolf_howls") + C("wolves_many") + C("wolves_pack")
WOLF_FIGHT = C("wolves_fight") + [S + "2020/155 Wolves_fight_autumn.flac"]
NIGHTINGALE = BSB(BS + "common-nightingale-1-s3086", BS + "common-nightingale-3-s3088")
BIRDS = [f"opengameart/forest-bird-sounds/Forest Birds/Forest Birds {i}.wav" for i in (1, 2, 3, 4, 5, 7)]
INSECTS = [B + "spider_insect/insect-song-2-s3185.flac", B + "night_forest_ambience/song-of-nocturnal-insect-1-s0424.wav"] \
    + BSB(BS + "song-of-nocturnal-insect-2-s0425", BS + "nocturnal-insect-3-s0426", BS + "singing-insect-1-s3089",
          BS + "insect-song-3-s3186", BS + "insect-song-4-s3187") + C("insect_trills")
BUGS = ["opengameart/80-cc0-creature-sfx/bug_01.ogg", "opengameart/80-cc0-creature-sfx/bug_02.ogg",
        "opengameart/80-cc0-creture-sfx-2/bug_06.ogg", "opengameart/80-cc0-creture-sfx-2/bug_07.ogg",
        "mixkit/spider_insect/flickering-insect-whoosh.wav", "mixkit/spider_insect/fast-insect-pass-by.wav"] \
    + G("opengameart/spider_insect/insect-sounds/*.ogg")
SPIDERS = G("opengameart/spider_insect/spider-chattering/*.wav") + G("opengameart/spider_insect/insect-sounds/insect[0-2].ogg")
RUSTLES = G("opengameart/20-rustles-dry-leaves/rustle/*.flac")
DRIPS = [B + "cave_ambience_drips/drops-of-water-1-s1384.flac", B + "cave_ambience_drips/drops-of-water-2-s1385.flac",
         "mixkit/ambience/water-drop-splashes-in-cave.wav"] + C("water_drops") + C("water_drops_b") + C("cave_drops")
SPLASHES = G("opengameart/6-short-water-splashes/ezwa-water_splash/*.flac")
BATS = [B + "rat_bat_swarm/cries-of-bats-s0458.flac", "soundbible/rat_bat_swarm/238-Bats-Vocalizing.wav",
        "wikimedia/bats/Bat_feeding_buzz.wav"] + C("bat_cries") + C("bat_chirps")
RATS = C("rat_nibbles") + C("rat_squeaks") + C("rodent_chitter")
ROCKS = ["mixkit/stone_rumble/stone-debris-falling.wav", B + "rumble_rockfall/fall-of-stone-s1022.flac",
         S + "2016/rock tumble down debris long 06.flac", S + "2018/rockslide_02.flac", S + "2018/dirt_collapse_05.flac",
         S + "2023/Bluezone_BC0275_building_collapse_debris_falling_rock_008.flac"] + G("opengameart/stone_rumble/falling-rock/*.wav")
STONE_GRIND = [B + "stone_grind_slide/tombstone-opening-s0580.wav"] + G("opengameart/stone_rumble/moving-boulder/*") \
    + G("opengameart/stone_rumble/stone-rock-or-wood-moved-sound/*")
CHAINS = [B + "chains/heavy-chain-s0359.wav", B + "chains/medium-chain-1-s0360.wav", B + "chains/medium-chain-2-s0361.wav"] \
    + BSB(BS + "small-chain-1-s0355", BS + "small-chain-2-s0356", BS + "small-chain-3-s0357", BS + "small-metal-chain-4-s0358") \
    + C("chain_rattles")
DOOR_CREAKS = [B + "gate_portcullis/long-creaking-door-s0306.wav", B + "gate_portcullis/creaking-door-2-s3205.flac"] \
    + BSB(*(BS + f"creaking-door-{i}-s32{i + 3:02d}" for i in (3, 4, 5, 6, 7, 8)))
FLOOR_CREAKS = BSB(*(BS + f"squeaking-parquet-{i}-s30{50 + i}" for i in (1, 2, 3, 5, 6, 8, 10))) \
    + ["opengameart/100-cc0-metal-and-wood-sfx/wood_squeak_01.ogg", "opengameart/100-cc0-metal-and-wood-sfx/wood_squeak_02.ogg"]
ROPE_CREAKS = C("rope_creaks") + BSB(BS + "rope-1-s3420", BS + "rope-2-s3421", BS + "rope-3-s3422", BS + "rope-4-s3423")
WOOD_CREAKS = FLOOR_CREAKS + ["mixkit/gate_chains/ship-hull-creak.wav"] + ROPE_CREAKS[:6]
METAL_CREAKS = BSB(BS + "door-squeaks-and-rubs-1-s1159", BS + "door-squeaks-and-rubs-2-s1160") + C("hull_groans") + C("metal_deform") \
    + [S26 + "The Noisery - Moaning Metal/DSGNTonl_Designed Metal Bowed Screech Tonal Reverb 7_The Noisery_Moaning Metal.wav",
       S26 + "The Noisery - Moaning Metal/DSGNTonl_Metal Scrape Low Tonal LFE 4_The Noisery_Moaning Metal.wav"]
GATES = [B + "gate_portcullis/grinding-metal-gate-1-s0303.wav", B + "gate_portcullis/grinding-metal-gate-2-s0304.wav",
         B + "gate_portcullis/creaking-metallic-door-s0616.wav", B + "gate_portcullis/creaking-barn-door-s0539.wav"]
THUNDER = [B + "thunder_lightning/thunder-3-s3114.flac", B + "thunder_lightning/thunder-6-s3179.flac", B + "thunder_lightning/thunder-7-s3180.flac",
           "mixkit/lightning_electric/cinematic-long-thunder.wav", S + "2015/Thunder_Crack_Fienup_016.flac", S + "2015/Thunder_Boom_Fienup_005.flac"] \
    + BSB(*(BS + s for s in ("thunder-2-s3113", "thunder-4-s3115", "thunder-5-s3116", "thunder-8-s3181", "thunder-9-s3182",
                             "thunder-10-s3183", "thunder-11-s3184", "thunder-s2718")))
FAR_THUNDER = [S + "2015/Thunder_Rumble_Deep_Fienup_003.flac", S + "2018/thunder_mountainous_distant_03.flac",
               S + "2023/THUN_InsJ_Thunder_Distant_01_EQ.flac", B + "thunder_lightning/thunder-3-s3114.flac"] + C("distant_rumbles")
LAVA = ["mixkit/fire_explosion/big-volcano-lava-bubble-burst.wav", "mixkit/fire_explosion/volcano-lava-and-ash-burst.wav",
        "mixkit/fire_explosion/volcano-lava-hiss.wav", B + "lava_bubbling/big-broth-in-a-pot-s0491.wav",
        B + "lava_bubbling/quenching-cooling-1-s1694.flac", B + "lava_bubbling/quenching-cooling-3-s1696.flac"] + C("mud_blurps")[:4]
STEAM = C("steam_bubbles") + [B + "lava_bubbling/quenching-cooling-1-s1694.flac"]
FIRE_POPS = C("fire_pops")
ZAPS = G("opengameart/lightning_electric/electric-sound-effects-library/Whoosh_Electric_*.wav") \
    + ["mixkit/lightning_electric/lightning-whip.wav", "mixkit/lightning_electric/electric-charge-hum.wav"]
BELLS = [B + "bells_gongs/bronze-bell-1-s2703.flac", B + "bells_gongs/bronze-bell-3-s2705.flac", S + "2017/ANTIQUE_MILL_BELL_RING_01.flac"] \
    + BSB(BS + "bell-3-s2115")
TOLL = [S26 + "Ivo Vicic - Church Bells/04 Church Bells, Near Distance, In Church Tower-3 Different Bell 02.wav",
        B + "bells_gongs/bell-1-o-clock-s3446.flac", B + "bells_gongs/1-church-bell-s0830.wav"]
GONGS = [B + "bells_gongs/gong-sweet-s1482.flac", "99sounds/99-sound-effects/99 Sound Effects/WAV/Metal - King Gong.wav",
         S + "2023/DSGNBoom_Gong, Drone, Low End 25_344 Audio_Cymbals From Hell Vol 2.flac"] + BSB(BS + "gong-strong-1-s1483", BS + "gong-strong-2-s1484")
ICE = [S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, crack, ice block snapping-001.wav",
       S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, surface cracking, fissure, fast, hard-003.wav",
       S + "2017/Ice,Block,Crack,Distant,Medium_03.flac", S + "2017/ICE Thin Cracked Crust on Lake 16.flac",
       S + "2023/Bluezone_BC0278_ice_crack_break_002.flac", S + "2018/ice_freeze_crack_04.flac"] \
    + BSB(*(BS + f"cracking-ice-{i}-s220{4 + i}" for i in (1, 2, 3, 4))) + C("thin_ice_cracks")
ICE_GROAN = [S + "2018/glacier_huge_shift_01.flac", S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, block of ice crushed, heavy-015.wav"] \
    + C("thin_ice_creaks") + BSB(BS + "defrost-1-s2219", BS + "defrost-3-s2221", BS + "defrost-6-s2224")
CRYSTAL = [S + "2018/Designed Ice - EVO23 - Melodic cracking texture 2.flac"] \
    + [B + f"magic_portal_hum/chimes-dream-{i}-s20{78 + i}.flac" for i in (1, 2)]
GHOSTS = [B + f"ghost_wail/ghost-{i}-s20{45 + i}.flac" for i in (1, 2, 3, 4, 5, 6, 7, 8)] + C("pishacha_moans") \
    + [S + "2020/Ghostly Presence, Angelic, Vocal, Layer, Creepy, Horror 4.flac"]
GROANS = [B + f"undead_groan/zombie-{i}-s{2105 + i}.flac" for i in (1, 2, 3, 4, 5, 6, 7)]
BONES = G("opengameart/bones-rattle/*.ogg")
WHISPERS = [S + "2019/CREATURE GHOST Male, Whisper, Breathe, Language, Short, DRY 01.flac",
            S + "2020/Male Ghostly Voice, Hide, Creepy, Air, Spirit, Ethereal, Wet.flac",
            S + "2020/Female Ghostly Breath, Reverse, Exhale, Air, Spirit, Ethereal, Wet 4.flac"] + C("whispers_a") + C("whispers_b")
DEMONS = ["mixkit/demon_voices/dark-demon-monster-voice.wav", "mixkit/demon_voices/demon-monster-ritual-voice.wav",
          "mixkit/demon_voices/monster-demon-dark-ritual-voice.wav", "mixkit/demon_voices/purgatory-dark-moaning-and-pain.wav",
          "mixkit/demon_voices/creepy-demon-heavy-breathing.wav", "mixkit/roars/monsters-scream.wav", "mixkit/roars/angry-dragon-roar-echo.wav"]
BEAST = ["mixkit/roars/beast-long-roar.wav", "mixkit/roars/big-dragon-in-the-wild-roar.wav", "mixkit/roars/wild-beast-roar-echo.wav",
         "mixkit/roars/big-wild-beast-roar.wav", "opengameart/animal-or-beast-sounds/Beast or Animal/Growl 1.wav"]
DRAGON = ["mixkit/roars/fire-breathing-dragon.wav", "mixkit/roars/monster-breath.wav", "mixkit/roars/terrifying-creature-breath.wav",
          "mixkit/roars/angry-dragon-roar-echo.wav", "mixkit/roars/big-dragon-in-the-wild-roar.wav"]
COINS = G("opengameart/treasure_coins/coin-splash/*.ogg") + G("opengameart/treasure_coins/sack-of-gold/*")[:3]
SCREAMS = C("agony_screams") + [S + "2015/EFX EXT GROUP Agony Scream 02 A.flac"]
WAR = ["99sounds/cinematic-sounds/99SxFS Cinematic Sounds/SOUNDS/SFX/Accent - War Drum 01.wav", "freesoundslibrary/cinematic/epic-horn-blast.mp3",
       "mixkit/whoosh_sword/sword-slashes-in-battle.wav", "mixkit/fire_explosion/masive-explosion-in-battle.wav"]
BATTLE_CRIES = C("battle_cries") + C("war_shouts") + [S + "2015/EFX EXT GROUP Battle Cry 03 A.flac"]
MARCH = C("marching")
HORSES = BSB(BS + "horse-neighing-3-s0863", BS + "neighing-horse-2-s0859", BS + "horse-neighing-4-s1541", BS + "horse-neighing-5-s1542") \
    + [S + "2017/G4F SFX06 - HORSES - Whinny distant 01.flac", S + "2017/G4F SFX06 - HORSES - Snort 03.flac"]
DOGS = C("dog_barks") + BSB(BS + "barking-dog-2-s2954", BS + "barking-dog-3-s2955", BS + "old-dog-barking-1-s2352", BS + "old-dog-barking-3-s2354")
ANVIL = C("anvil_strikes") + BSB(BS + "anvil-2-s3590")
CART = C("cart_squeaks")
ROOSTER = BSB(BS + "cock-song-2-s0441")
GULLS = C("gull_calls")
FLAGS = BSB(BS + "flag-1-s1787", BS + "flag-3-s1789", BS + "flag-4-s1790", BS + "flag-7-s1793")
CHIMES = [B + f"magic_portal_hum/chimes-dream-{i}-s20{78 + i}.flac" for i in (1, 2, 3, 4)] \
    + BSB(*(BS + f"chimes-dream-{i}-s20{78 + i}" for i in (5, 6, 7, 8))) + BSB(*(BS + f"chimes-butterfly-{i}-s20{86 + i}" for i in (1, 2, 3, 4, 5)))
WINDBELL = [S + "2019/Helinä,windbell,Japanese,porcelain,clapper,paperwindcatcher,cottonrope,gust,strong,shorttail,MidSide.flac"]
MUSICBOX = [S26 + "Sonic Bat - Music Boxes/SBmb_Music Box A 013.wav", S26 + "Sonic Bat - Music Boxes/SBmb_Music Box B 028.wav",
            S26 + "Sonic Bat - Music Boxes/SBmb_Music Box C 059.wav", S26 + "Sonic Bat - Music Boxes/SBmb_Music Box C Wind Up 006.wav"] \
    + BSB(BS + "music-box-c-1-s1867", BS + "music-box-g-1-s1871", BS + "music-box-dd-1-s1869", BS + "music-box-f-1-s1870", BS + "music-box-ad-1-s1866")
LAUGHS = BSB(*(BS + f"delirious-laughter-{i}-s{2090 + i}" for i in (2, 5, 7, 9, 10, 13))) + C("laugh_bits")
CLOCKS = BSB(BS + "grandfather-clock-hour-1-s1569", BS + "grandfather-clock-hour-2-s1570")
WHISTLE = [S26 + "InMotionAudio - The Death Whistle/CREAEthr_Aztec Death Whistle Drone_05_IMA_Death Whistle Samples.wav"]
GUSTS = ["mixkit/magic/cinematic-whoosh-magic-gust.wav", B + "wind/whistling-of-the-wind-2-s0155.wav", B + "wind/masts-whistling-1-s2443.flac",
         "freesoundslibrary/ambience/howling-wind.mp3"]
SAND = [MX + "sand-in-the-desert.wav", B + "stone_grind_slide/wheelbarrow-of-limestone-reversed-s1634.flac"]
WINGS = ["soundbible/rat_bat_swarm/626-Wings-Flapping.wav", "soundbible/rat_bat_swarm/627-Flapping-Wings.wav",
         "soundbible/rat_bat_swarm/628-Flapping-Wings-3.wav"] + BSB(*(BS + f"flight-bird-{i}-s289{i}" for i in (1, 2, 3, 4)))
GHOST_PASS = [S + "2020/SFX_Ghost_Whoosh_Female_05.flac", S + "2020/SFX_Ghost_Whoosh_Female_13.flac",
              S + "2020/SFX_Ghost_Whoosh_Male_03.flac", S + "2020/SFX_Ghost_Whoosh_Male_10.flac", S + "2017/GHOSTS Pass-By Witchery Shiver.LR.flac"]
QUAKE = [S + "2018/Earthquake 3 - Big.flac", S + "2024/Bluezone_BC0292_alien_tripod_debris_rock_collapse_earthquake_rumble_large_005.flac",
         S + "2017/GHOSTS Tremor Disturbed Aura.LR.flac"] + G("opengameart/stone_rumble/cave-in/*.ogg")


# ---- level matching: spots play their files as recorded (no per-file normalisation in the engine), so a take that sits
# far above or below the rest of its pool would dominate or vanish. tools/audio/ambience/pool_levels.py measures every pool;
# takes more than ~9 dB louder move to their own quieter family, takes more than ~15 dB quieter are dropped.
# Beds are normalised to -20 dBFS RMS and soft-limited at -1 dBFS, so a loop window whose crest factor (peak - RMS) is
# above ~32 dB (crackling fire, sparse creaks, a flag flapping in silence) is not used as a bed: its pops would be
# squashed by 15-30 dB and its quiet floor raised. Those sounds play as spots (FIRE_POPS, ROPE_CREAKS, FLAGS) instead
# (tools/audio/ambience/bed_crest.py lists every window's crest).
def _drop(pool, *subs):
    return [f for f in pool if not any(s in f for s in subs)]


ICE_SNAP = [f for f in ICE if any(s in f for s in ("block snapping-001", "fissure, fast, hard-003", "Block,Crack,Distant", "cracking-ice-3-"))]
ICE = _drop(ICE, "block snapping-001", "fissure, fast, hard-003", "Block,Crack,Distant", "cracking-ice-3-")
QUAKE_BIG = [S + "2018/Earthquake 3 - Big.flac", S + "2024/Bluezone_BC0292_alien_tripod_debris_rock_collapse_earthquake_rumble_large_005.flac"]
QUAKE = _drop(QUAKE, "Earthquake 3 - Big", "BC0292", "GHOSTS Tremor")
BATS = _drop(BATS, "bat_chirps")
WOOD_CREAKS = _drop(WOOD_CREAKS, "ship-hull-creak")
FLAGS = _drop(FLAGS, "flag-1-s1787", "flag-7-s1793")
ZAPS = _drop(ZAPS, "lightning-whip")
WOLF_FIGHT = _drop(WOLF_FIGHT, "wolves_fight_02")
CROWS = _drop(CROWS, "raven-2.ogg")
RATS = _drop(RATS, "rat_nibbles_02", "rat_nibbles_04")
SPIDERS = _drop(SPIDERS, "Spider_Chattering")
SPLASHES = _drop(SPLASHES, "water_splash-06")
GHOSTS = _drop(GHOSTS, "Ghostly Presence, Angelic")
GHOST_PASS = _drop(GHOST_PASS, "Witchery Shiver")
HORSES = _drop(HORSES, "Whinny distant 01")


def bed(gain, *files, max_s=None):
    """A looping bed line: one of FILES is chosen on level entry and loops (cuts are decoded whole; others up to max_s).
    Main beds (gain 0) keep every take of a cut for variety between visits; detail beds keep the first take of each cut,
    which halves the bed audio in the pack without making any level sound thinner."""
    fl = [f for x in files for f in ([x] if not isinstance(x, list) else x if gain >= 0 else x[:1])]
    return ("bed", gain, max_s, fl)


def spot(gain, lo, hi, files, near=12, far=45, pitch=.06, max_s=10, move=0):
    return ("spot", gain, lo, hi, near, far, pitch, max_s, list(files), move)


def fly(gain, lo, hi, files, speed=25, near=4, far=40, pitch=.08, max_s=8):
    """A spot that travels past the listener: starts FAR away, passes NEAR beside them at SPEED units/s."""
    return spot(gain, lo, hi, files, near=near, far=far, pitch=pitch, max_s=max_s, move=speed)


def verb(rt60, damp, wet):
    """The level's acoustic space: engine reverb decay (s), brightness (0 dark .. 1 bright) and level (0..1)."""
    return ("verb", rt60, damp, wet)


# ---- palettes ------------------------------------------------------------------------------------------------------
# Each: a main bed (gain 0), detail beds (wind, water, fire, cave tone), a low dread undertone where the place calls for
# it, five or more spot families (several takes each), fly-bys where creatures or wind justify them, and the room.
P = {
    # Castle -----------------------------------------------------------------------------------------------------------
    "castle_yard": [  # A1: open courtyard inside the walls at night, hay, barrels, a stable corner
        bed(0, C("eerie_night")), bed(-6, C("bsb_wind_trees3"), C("wind_heavy")),
        bed(-9, C("winter_night_wolves")),
        spot(-5, 8, 20, CROWS), spot(-9, 25, 60, OWL_SCREECH, near=25, far=60), spot(-10, 30, 70, WOLVES, near=50, far=90),
        spot(-8, 14, 32, CHAINS + DOOR_CREAKS, near=12, far=30), spot(-7, 40, 90, TOLL, near=60, far=110, max_s=14),
        spot(-10, 25, 55, HORSES, near=12, far=35), spot(-11, 14, 32, RATS, near=3, far=10), spot(-10, 10, 22, FLAGS, near=10, far=25),
        fly(-7, 12, 28, WINGS + CROWS[:6], speed=16), fly(-10, 40, 80, GHOST_PASS, speed=22, near=4, far=30),
        verb(1.8, .42, .18)],
    "castle_keep": [  # A6: dark stone keep, hanging chains, a floor grate, one wall torch
        bed(0, C("torture_roomtone")), bed(-6, C("bsb_wind_inside1"), C("bsb_wind_inside3")), bed(-10, C("sewer_drain")),
        bed(-12, C("fire_stove")), bed(-12, C("dungeon_rumble")),
        spot(-5, 6, 16, CHAINS, near=6, far=25), spot(-7, 3, 9, DRIPS, near=4, far=18), spot(-8, 10, 24, RATS, near=3, far=12),
        spot(-9, 18, 40, DOOR_CREAKS, near=12, far=35), spot(-10, 30, 60, WHISPERS, near=3, far=12),
        spot(-9, 20, 45, GROANS, near=20, far=50), spot(-12, 6, 14, FIRE_POPS, near=4, far=10),
        fly(-9, 30, 60, GHOST_PASS, speed=20, near=3, far=25), verb(2.6, .35, .28)],
    "castle_hall": [  # A2: tiled halls, stairs, torches
        bed(0, C("domed_hall")), bed(-6, C("bsb_wind_inside2"), C("wind_rooftop_int")), bed(-9, C("fire_stove")),
        bed(-12, C("doom_statiq")),
        spot(-7, 14, 30, DOOR_CREAKS, near=10, far=35), spot(-9, 10, 24, FLOOR_CREAKS, near=6, far=20), spot(-10, 20, 40, CHAINS, near=12, far=35),
        spot(-10, 25, 50, GHOSTS, near=25, far=60), spot(-10, 30, 60, WHISPERS, near=4, far=16), spot(-12, 6, 14, FIRE_POPS, near=4, far=10),
        spot(-10, 50, 100, TOLL, near=60, far=110, max_s=14),
        fly(-8, 30, 60, GHOST_PASS, speed=22, near=3, far=30), verb(3.4, .38, .28)],
    "dungeon": [  # A3: stone storerooms and wooden scaffolds below the castle
        bed(0, C("basement_roomtone"), C("torture_roomtone")), bed(-5, C("bunker_drips"), S + "2018/cave_drips_05_30_loop.flac"),
        bed(-8, C("bsb_wind_inside3")), bed(-13, C("ominous_booms")),
        spot(-5, 6, 15, CHAINS, near=8, far=30), spot(-6, 3, 8, DRIPS, near=4, far=20), spot(-7, 12, 26, GROANS, near=20, far=50),
        spot(-8, 10, 24, RATS, near=3, far=12), spot(-9, 15, 32, DOOR_CREAKS, near=12, far=35), spot(-9, 12, 28, FLOOR_CREAKS, near=5, far=16),
        spot(-8, 20, 45, WHISPERS, near=3, far=12), spot(-9, 50, 110, QUAKE, near=40, far=90, max_s=12),
        fly(-8, 25, 55, GHOST_PASS, speed=20, near=3, far=25), verb(3.0, .32, .28)],
    "lightning_hall": [  # A4: stone hall with wall torches and a crackling lightning trap
        bed(0, C("torture_roomtone"), C("bunker_inside")), bed(-7, C("fire_stove")), bed(-9, C("bsb_wind_inside2")),
        bed(-12, C("doom_stream")),
        spot(-7, 6, 16, ZAPS, near=8, far=30, pitch=.12), spot(-6, 6, 15, CHAINS, near=8, far=30), spot(-8, 4, 10, DRIPS, near=4, far=18),
        spot(-8, 10, 24, RATS, near=3, far=12), spot(-9, 15, 32, DOOR_CREAKS, near=12, far=35), spot(-11, 6, 14, FIRE_POPS, near=4, far=10),
        spot(-9, 25, 50, WHISPERS, near=3, far=12), spot(-8, 25, 60, FAR_THUNDER, near=60, far=110, max_s=12),
        fly(-9, 30, 60, GHOST_PASS, speed=20, near=3, far=25), verb(3.0, .34, .28)],
    "rampart_storm": [  # A5: brazier-lit stair and banners high on the castle, storm around
        bed(0, C("wind_heavy"), C("wind_whistle_howl")), bed(-6, C("fire_stove")),
        bed(-8, C("distant_thunderstorm")),
        spot(-4, 14, 32, THUNDER, near=60, far=120, max_s=12), spot(-5, 15, 35, FAR_THUNDER, near=90, far=150, max_s=12),
        spot(-8, 6, 14, FLAGS, near=6, far=20), spot(-8, 14, 30, CROWS, near=15, far=45), spot(-9, 4, 10, FIRE_POPS, near=4, far=12),
        spot(-10, 40, 90, TOLL, near=60, far=110, max_s=14),
        fly(-6, 6, 14, GUSTS, speed=40, near=3, far=30), fly(-9, 16, 34, WINGS, speed=18), verb(1.4, .50, .14)],
    # Mountain ---------------------------------------------------------------------------------------------------------
    "cliffs": [  # B1: green cliffs, a waterfall and a rope bridge
        bed(0, C("wind_behind_rock"), C("cold_altitude_wind")), bed(-4, C("oga_waterfall"), C("bsb_small_waterfall")),
        bed(-10, C("oga_mountain_peak")),
        spot(-6, 10, 24, CROWS, near=15, far=45), spot(-8, 18, 40, ROCKS, near=25, far=60), spot(-7, 7, 16, ROPE_CREAKS, near=6, far=20),
        spot(-10, 12, 28, SPLASHES, near=10, far=30), spot(-9, 40, 90, FAR_THUNDER, near=100, far=160, max_s=12),
        spot(-11, 30, 70, WOLVES, near=60, far=110),
        fly(-7, 8, 18, GUSTS, speed=35, near=3, far=30), fly(-8, 14, 30, WINGS, speed=18), verb(1.3, .55, .12)],
    "lava_cliffs": [  # B2: canyon ledges round a lava pool, grass, the glowing exit pad
        bed(0, C("lava_windy")), bed(-6, C("wind_behind_rock"), C("wind_heavy")), bed(-9, C("volcano_magma")),
        spot(-7, 4, 10, LAVA, near=8, far=30), spot(-7, 8, 20, STEAM, near=8, far=25), spot(-7, 14, 30, ROCKS, near=20, far=50),
        spot(-9, 15, 35, CROWS, near=20, far=50), spot(-10, 30, 70, BEAST, near=60, far=110), spot(-7, 45, 100, QUAKE, near=40, far=90, max_s=12),
        fly(-7, 8, 18, GUSTS, speed=35, near=3, far=30), verb(1.6, .45, .14)],
    "mountain_pass": [  # B3: rocky ledge high in the mountain, camp barrels, wind through the rock
        bed(0, C("cold_altitude_wind"), C("patagonia_slope")), bed(-6, C("airy_cavern")), bed(-9, C("wind_whistle_howl")),
        spot(-7, 12, 28, ROCKS, near=15, far=45), spot(-8, 12, 26, CROWS, near=20, far=50), spot(-10, 16, 34, METAL_CREAKS + ROPE_CREAKS, near=8, far=25),
        spot(-8, 25, 60, FAR_THUNDER, near=100, far=160, max_s=12), spot(-11, 6, 14, DRIPS, near=6, far=20),
        fly(-5, 5, 12, GUSTS, speed=45, near=3, far=35), fly(-8, 14, 30, WINGS, speed=18), verb(1.2, .55, .12)],
    "magma_cave": [  # B4: cave with a glowing lava river
        bed(0, C("cavern")), bed(-5, C("lava_close")), bed(-9, C("bunker_drips")), bed(-11, C("forbidden_cave")),
        spot(-8, 4, 10, LAVA, near=8, far=30), spot(-7, 3, 8, DRIPS, near=4, far=22), spot(-8, 14, 32, BATS, near=10, far=35),
        spot(-6, 18, 40, ROCKS, near=20, far=50), spot(-8, 10, 22, STEAM, near=8, far=25), spot(-8, 45, 100, QUAKE, near=40, far=90, max_s=12),
        fly(-6, 16, 36, BATS, speed=24, near=3, far=30), verb(4.0, .30, .30)],
    "lava_cave": [  # B5: purple cavern floor, lava pools
        bed(0, C("volcano_magma"), C("lava_close")), bed(-5, C("lava_windy")), bed(-8, C("geyser_bubbles")), bed(-10, C("fire_stove")),
        bed(-12, C("doom_stream")),
        spot(-6, 3, 8, LAVA, near=6, far=30), spot(-7, 8, 18, STEAM, near=6, far=25), spot(-6, 14, 30, ROCKS, near=20, far=50),
        spot(-9, 22, 50, BEAST, near=50, far=90), spot(-6, 30, 70, QUAKE, near=40, far=90, max_s=12), spot(-10, 12, 26, BATS, near=15, far=40),
        fly(-9, 30, 60, GHOST_PASS, speed=24, near=4, far=30), verb(3.5, .25, .28)],
    "dragon_lair": [  # B6: the dragon's cavern
        bed(0, C("volcano_magma"), C("lava_windy")), bed(-6, C("cavern")), bed(-8, C("geyser_bubbles")), bed(-10, C("ominous_booms")),
        spot(-4, 14, 30, DRAGON, near=25, far=60), spot(-7, 3, 8, LAVA, near=6, far=30), spot(-7, 8, 18, STEAM, near=6, far=25),
        spot(-6, 14, 30, ROCKS, near=20, far=50), spot(-11, 15, 35, COINS, near=8, far=25), spot(-6, 30, 70, QUAKE, near=40, far=90, max_s=12),
        spot(-16, 60, 140, QUAKE_BIG, near=40, far=90, max_s=12),
        fly(-10, 25, 55, BATS, speed=24, near=3, far=30), verb(4.5, .25, .32)],
    # Desert -----------------------------------------------------------------------------------------------------------
    "desert_maze": [  # C1: sandstone labyrinth with hieroglyph walls
        bed(0, C("desert_soundscape"), C("desert_wind")), bed(-7, C("airy_cavern")), bed(-11, C("pishacha_turmoil")),
        spot(-8, 6, 14, SAND, near=4, far=14), spot(-9, 8, 20, BUGS, near=2, far=8), spot(-9, 25, 60, STONE_GRIND, near=20, far=50),
        spot(-10, 25, 55, GHOSTS, near=25, far=60), spot(-10, 40, 90, GONGS, near=50, far=100, max_s=12), spot(-11, 30, 70, WHISPERS, near=4, far=14),
        fly(-7, 8, 18, GUSTS, speed=30), fly(-10, 35, 75, GHOST_PASS, speed=20, near=4, far=30), verb(1.6, .50, .16)],
    "desert": [  # C2: pyramid steps in the open
        bed(0, C("desert_wind"), C("desert_soundscape")), bed(-6, C("desert_soft_day")), bed(-12, C("bsb_cicadas")),
        spot(-8, 8, 18, SAND, near=4, far=16), spot(-9, 16, 36, CROWS, near=25, far=60), spot(-10, 25, 60, BEAST, near=60, far=110),
        spot(-11, 30, 70, STONE_GRIND, near=25, far=60), spot(-12, 40, 90, WHISPERS, near=25, far=50), spot(-10, 30, 70, GHOSTS, near=30, far=70),
        fly(-6, 7, 16, GUSTS, speed=35, near=3, far=30), fly(-10, 20, 45, WINGS, speed=16), verb(0.8, .60, .08)],
    "desert_scaffold": [  # C3: wooden scaffold and lift high above the dunes
        bed(0, C("desert_wind"), C("patagonia_slope")), bed(-8, C("dock_berth_creak")), bed(-9, C("desert_soft_day")),
        spot(-6, 5, 12, WOOD_CREAKS, near=3, far=12), spot(-7, 6, 14, ROPE_CREAKS, near=4, far=14), spot(-9, 10, 22, SAND, near=8, far=30),
        spot(-10, 18, 40, CROWS, near=25, far=60), spot(-11, 30, 70, BEAST, near=70, far=120),
        fly(-5, 5, 12, GUSTS, speed=40, near=3, far=30), fly(-9, 15, 35, WINGS, speed=16), verb(0.7, .60, .06)],
    "oasis_temple": [  # C4: temple court with a glowing column of falling water and mist
        bed(0, C("desert_canyon")), bed(-4, C("oga_waterfall")), bed(-9, C("airy_cavern")), bed(-12, C("enchanting_bells")),
        spot(-9, 8, 18, SPLASHES, near=6, far=20), spot(-8, 4, 10, DRIPS, near=4, far=16), spot(-10, 14, 30, CHIMES, near=10, far=30, pitch=.15),
        spot(-10, 25, 55, GHOSTS, near=25, far=60), spot(-10, 12, 28, BUGS, near=2, far=8),
        fly(-7, 8, 18, GUSTS, speed=30), fly(-9, 18, 40, WINGS, speed=16), verb(2.0, .50, .20)],
    "desert_arena": [  # C5: statue arena, braziers, dusk sky
        bed(0, C("desert_soundscape"), C("desert_wind")), bed(-6, C("fire_stove")), bed(-10, C("airy_cavern")),
        bed(-12, C("pishacha_turmoil")),
        spot(-9, 4, 10, FIRE_POPS, near=4, far=14), spot(-8, 8, 18, SAND, near=4, far=16), spot(-9, 40, 90, GONGS, near=40, far=90, max_s=12),
        spot(-9, 16, 36, CROWS, near=25, far=60), spot(-10, 25, 60, BEAST, near=60, far=110), spot(-10, 30, 70, GHOSTS, near=30, far=70),
        fly(-6, 7, 16, GUSTS, speed=35, near=3, far=30), verb(1.4, .55, .14)],
    # Forest -----------------------------------------------------------------------------------------------------------
    "swamp": [  # D1: boardwalk village over green water
        bed(0, C("swamp_night"), C("swamp_frog_chorus")), bed(-5, C("rainforest_night"), C("bsb_peat_bogs")), bed(-8, C("wind_reeds")),
        bed(-11, S + "2015/amb_doomdrones_mood_repeater_04.flac"),
        spot(-4, 3, 9, FROGS, near=6, far=30), spot(-8, 5, 12, TOADS, near=8, far=30), spot(-6, 4, 11, BUBBLES, near=4, far=18),
        spot(-7, 14, 30, OWLS, near=20, far=50), spot(-9, 16, 36, CROWS, near=20, far=50), spot(-9, 8, 18, INSECTS + BUGS, near=3, far=10),
        spot(-8, 8, 18, WOOD_CREAKS, near=3, far=12), spot(-11, 30, 70, WHISPERS, near=25, far=50),
        fly(-6, 14, 30, WINGS + CROWS[:6], speed=18), verb(1.3, .35, .14)],
    "forest_dark": [  # D2: root wood
        bed(0, C("forest_amb2"), C("oga_spooky_forest")), bed(-6, C("winter_night_wolves")), bed(-8, C("bsb_tree_squeaks")),
        bed(-11, C("werewolf_atmos")),
        spot(-5, 9, 22, OWLS, near=15, far=45), spot(-6, 10, 24, CROWS, near=15, far=45), spot(-9, 25, 55, WOLVES, near=40, far=80),
        spot(-8, 14, 30, WOOD_CREAKS, near=10, far=30), spot(-9, 8, 20, RUSTLES, near=4, far=14), spot(-9, 40, 90, WOLF_FIGHT, near=50, far=90, max_s=12),
        spot(-11, 30, 70, WHISPERS, near=20, far=45), spot(-10, 25, 55, OWL_SCREECH, near=25, far=60),
        fly(-6, 12, 26, WINGS, speed=16), verb(1.3, .35, .14)],
    "great_tree": [  # D3: walkways round a great tree at dusk, torches
        bed(0, C("bsb_forest2")), bed(-7, C("bsb_evening_birds")), bed(-9, C("fire_stove")), bed(-10, C("bsb_tree_squeaks")),
        spot(-8, 14, 30, NIGHTINGALE, near=15, far=40), spot(-7, 12, 26, OWLS, near=15, far=45), spot(-8, 8, 18, WOOD_CREAKS, near=4, far=14),
        spot(-11, 6, 14, FIRE_POPS, near=4, far=12), spot(-9, 12, 30, BIRDS, near=15, far=40), spot(-10, 18, 40, CROWS, near=20, far=50),
        spot(-10, 8, 20, RUSTLES, near=4, far=14),
        fly(-7, 10, 22, WINGS, speed=14), verb(1.2, .45, .12)],
    "misty_swamp": [  # D4: hollow stump arena, lily pads, torches, mist
        bed(0, C("swamp_frog_chorus"), C("swamp_night")), bed(-6, C("rice_field_frogs"), C("bsb_frogs1")), bed(-8, C("wind_reeds")),
        bed(-11, C("fire_stove")), bed(-12, C("horror_swirl")),
        spot(-4, 3, 9, FROGS, near=6, far=30), spot(-7, 5, 12, TOADS, near=8, far=30), spot(-5, 4, 11, BUBBLES, near=4, far=18),
        spot(-7, 14, 30, OWLS, near=20, far=50), spot(-8, 8, 18, WOOD_CREAKS, near=4, far=14), spot(-11, 6, 14, FIRE_POPS, near=4, far=12),
        spot(-10, 25, 60, WHISPERS, near=20, far=45), spot(-9, 8, 18, INSECTS, near=3, far=10),
        fly(-6, 14, 30, WINGS, speed=18), verb(1.6, .35, .16)],
    "spider_wood": [  # D5: the giant web and its canopy platforms
        bed(0, C("eerie_night"), C("mixkit_night_forest")), bed(-4, C("bsb_nocturnal_insects")), bed(-9, C("bsb_cicadas")),
        bed(-10, C("fluttering_madness")),
        spot(-4, 3, 8, BUGS + INSECTS, near=3, far=14), spot(-6, 6, 14, SPIDERS, near=3, far=12), spot(-7, 8, 18, ROPE_CREAKS, near=4, far=16),
        spot(-8, 12, 26, WOOD_CREAKS, near=6, far=20), spot(-8, 15, 30, OWLS, near=15, far=45), spot(-11, 25, 60, WHISPERS, near=10, far=30),
        fly(-5, 5, 12, BUGS + INSECTS, speed=12, near=2, far=14), verb(1.2, .30, .14)],
    # Temple -----------------------------------------------------------------------------------------------------------
    "cathedral": [  # E1: the great doors and lantern-lit nave
        bed(0, C("domed_hall")), bed(-7, C("cathedral_service")), bed(-9, C("bsb_wind_inside2")), bed(-10, C("gyuto_monks")),
        bed(-10, C("sanctuary_of_death")),
        spot(-4, 30, 70, TOLL, near=40, far=80, max_s=14), spot(-6, 20, 45, BELLS + GONGS, near=30, far=70, max_s=12),
        spot(-8, 12, 28, GHOSTS, near=20, far=50), spot(-8, 20, 45, WHISPERS, near=4, far=18), spot(-9, 16, 34, DOOR_CREAKS, near=10, far=35),
        spot(-12, 8, 18, FIRE_POPS, near=4, far=12),
        fly(-9, 14, 30, WINGS, speed=12, near=6, far=30), fly(-8, 30, 60, GHOST_PASS, speed=18, near=4, far=35), verb(5.0, .36, .32)],
    "sanctum": [  # E2: the ruined sanctum: stained glass, broken pillars, rubble and fire
        bed(0, C("domed_hall"), C("cathedral_service")), bed(-6, C("sanctuary_of_death")), bed(-7, C("fire_stove")),
        bed(-9, C("bsb_wind_inside1")), bed(-11, C("gyuto_monks")),
        spot(-5, 30, 70, TOLL, near=40, far=80, max_s=14), spot(-7, 14, 32, ROCKS, near=15, far=40), spot(-8, 12, 28, GHOSTS, near=20, far=50),
        spot(-8, 20, 45, WHISPERS, near=4, far=18), spot(-9, 6, 14, FIRE_POPS, near=4, far=12), spot(-9, 16, 36, CROWS, near=20, far=45),
        spot(-10, 30, 60, GONGS, near=30, far=70, max_s=12),
        fly(-9, 16, 34, WINGS, speed=12, near=6, far=30), fly(-8, 25, 55, GHOST_PASS, speed=18, near=4, far=35), verb(4.5, .34, .32)],
    # Hell -------------------------------------------------------------------------------------------------------------
    "hell": [  # F1: the underworld
        bed(0, C("hell_ambiance"), C("hell_swarm")), bed(-4, C("lava_windy"), C("volcano_magma")), bed(-7, C("screaming_swarm")),
        bed(-8, C("fire_stove")), bed(-10, C("doom_statiq")),
        spot(-6, 5, 12, LAVA, near=8, far=30), spot(-6, 8, 18, STEAM, near=6, far=25), spot(-5, 8, 18, DEMONS, near=30, far=70),
        spot(-6, 9, 20, CHAINS + WHISTLE, near=15, far=45), spot(-8, 12, 26, GHOSTS + GROANS, near=20, far=50),
        spot(-6, 25, 55, QUAKE, near=40, far=90, max_s=12), spot(-16, 60, 140, QUAKE_BIG, near=40, far=90, max_s=12), spot(-10, 20, 45, SCREAMS, near=50, far=100), spot(-9, 15, 35, WHISPERS, near=4, far=15),
        fly(-6, 14, 30, GHOST_PASS, speed=30, near=3, far=30), verb(3.4, .28, .30)],
    "hell_lair": [  # F2: Skorne's throne over a lava pit
        bed(0, C("hell_swarm"), C("hell_ambiance")), bed(-4, C("lava_close"), C("lava_windy")), bed(-7, C("fire_high")),
        bed(-8, C("venus_winds")), bed(-9, C("screaming_swarm")),
        spot(-6, 3, 8, LAVA, near=6, far=25), spot(-6, 8, 18, STEAM, near=6, far=25), spot(-5, 10, 22, DEMONS, near=25, far=60),
        spot(-6, 12, 26, CHAINS + WHISTLE, near=12, far=40), spot(-6, 30, 60, GONGS[2:3] + QUAKE, near=40, far=90, max_s=12),
        spot(-10, 20, 45, SCREAMS, near=50, far=100), spot(-8, 15, 35, WHISPERS, near=4, far=15), spot(-9, 4, 10, FIRE_POPS, near=4, far=14),
        fly(-6, 14, 30, GHOST_PASS, speed=30, near=3, far=30), verb(3.0, .26, .30)],
    # Town -------------------------------------------------------------------------------------------------------------
    "town": [  # G1: the town at nightfall
        bed(0, C("bsb_country_night"), C("country_night")), bed(-7, C("bsb_wind_trees1")), bed(-11, C("smithy_bellows")),
        bed(-12, C("eerie_night")),
        spot(-8, 18, 40, DOGS, near=30, far=70), spot(-7, 12, 28, OWLS, near=20, far=50), spot(-8, 12, 26, CROWS, near=15, far=45),
        spot(-10, 25, 60, CART, near=15, far=40), spot(-11, 20, 45, ANVIL, near=30, far=60), spot(-10, 30, 60, HORSES, near=20, far=50),
        spot(-9, 14, 32, DOOR_CREAKS + CHAINS[:3], near=10, far=30), spot(-6, 50, 110, TOLL, near=60, far=110, max_s=14),
        fly(-7, 12, 26, WINGS, speed=16), verb(1.2, .45, .12)],
    "town_river": [  # G2: below the cliffs by the river, torches on stakes
        bed(0, C("owl_river_night"), C("bsb_country_night")), bed(-5, C("bsb_mountain_stream"), C("oga_mountain_stream")),
        bed(-9, C("bsb_wind_trees1")), bed(-12, C("fire_stove")),
        spot(-10, 10, 24, SPLASHES, near=8, far=25), spot(-9, 8, 18, FROGS, near=8, far=30), spot(-7, 12, 28, OWLS, near=20, far=50),
        spot(-9, 20, 45, DOGS, near=40, far=80), spot(-8, 12, 26, CROWS, near=15, far=45), spot(-11, 6, 14, FIRE_POPS, near=4, far=12),
        spot(-7, 50, 110, TOLL, near=70, far=120, max_s=14),
        fly(-7, 12, 26, WINGS, speed=16), verb(1.1, .45, .12)],
    "town_yard": [  # G3: walled yard and its iron gate
        bed(0, C("crickets_owls_night"), C("bsb_country_night")), bed(-7, C("bsb_wind_trees3")), bed(-12, C("eerie_night")),
        spot(-7, 14, 30, GATES + CHAINS[:3], near=10, far=30), spot(-7, 12, 28, OWLS, near=20, far=50), spot(-8, 18, 40, DOGS, near=25, far=60),
        spot(-8, 12, 26, CROWS, near=15, far=45), spot(-10, 14, 32, RATS, near=3, far=10), spot(-10, 25, 55, OWL_SCREECH, near=25, far=60),
        spot(-6, 50, 110, TOLL, near=60, far=110, max_s=14),
        fly(-7, 12, 26, WINGS, speed=16), verb(1.4, .45, .14)],
    "sewer": [  # G4: crypt-sewer, roots through the tiles, skull shelves
        bed(0, C("tunnel")), bed(-4, C("sewer_drain")), bed(-8, C("bunker_drips")), bed(-13, C("ominous_booms")),
        spot(-4, 3, 8, DRIPS, near=4, far=18), spot(-6, 8, 20, RATS, near=3, far=12), spot(-7, 12, 28, METAL_CREAKS + CHAINS[:3], near=10, far=30),
        spot(-9, 14, 32, BONES, near=6, far=18), spot(-10, 25, 55, GROANS, near=20, far=50), spot(-8, 25, 55, WHISPERS, near=3, far=12),
        spot(-10, 10, 24, SPLASHES, near=6, far=20),
        fly(-10, 30, 60, BATS, speed=22, near=3, far=25), verb(3.0, .35, .30)],
    "graveyard": [  # G5: graves round a ritual circle under green-lit arches
        bed(0, C("bsb_country_night"), C("mixkit_terror_night")), bed(-5, C("pishacha_turmoil"), C("haunting_loop")),
        bed(-6, C("winter_night_wolves")),
        spot(-5, 9, 20, OWLS + OWL_SCREECH, near=15, far=45), spot(-6, 10, 24, GHOSTS, near=15, far=45), spot(-7, 12, 28, GROANS, near=20, far=50),
        spot(-9, 25, 60, WOLVES, near=50, far=90), spot(-5, 35, 75, TOLL, near=50, far=100, max_s=14), spot(-7, 18, 40, WHISPERS, near=3, far=14),
        spot(-9, 14, 32, BONES, near=6, far=18), spot(-9, 14, 30, CROWS, near=15, far=45),
        fly(-6, 20, 45, GHOST_PASS, speed=18, near=3, far=30), fly(-7, 14, 30, WINGS + BATS[:3], speed=16), verb(1.4, .40, .16)],
    # Battlefield ------------------------------------------------------------------------------------------------------
    "battle": [  # H1: smoke-filled siege field
        bed(0, C("battle_steady"), C("battle_movement_forest")), bed(-4, C("unrest_murmur"), S + "2015/EFX EXT GROUP Battle End Agony Moans 02 A.flac"),
        bed(-6, C("fire_high"), C("fire_stove")), bed(-8, C("distant_thunderstorm")),
        spot(-6, 6, 15, WAR, near=40, far=110, max_s=10), spot(-6, 10, 24, BATTLE_CRIES, near=50, far=110), spot(-8, 20, 45, HORSES, near=40, far=90),
        spot(-9, 15, 35, SCREAMS, near=50, far=110), spot(-6, 9, 20, CROWS, near=20, far=50), spot(-6, 15, 35, FAR_THUNDER, near=90, far=150, max_s=12),
        spot(-9, 6, 14, FIRE_POPS, near=6, far=20), spot(-9, 30, 60, MARCH, near=40, far=90),
        fly(-6, 10, 24, WINGS + CROWS[:6], speed=18), verb(1.1, .45, .12)],
    "battle_gorge": [  # H2: dark gorge with wooden works and a warp pad
        bed(0, C("battle_movement_forest"), C("unrest_murmur")), bed(-5, C("wind_behind_rock")), bed(-8, C("fire_stove")),
        bed(-10, C("distant_thunderstorm")),
        spot(-6, 8, 18, WAR, near=60, far=130, max_s=10), spot(-7, 12, 28, BATTLE_CRIES, near=60, far=120), spot(-7, 14, 30, ROCKS, near=15, far=45),
        spot(-8, 12, 28, WOOD_CREAKS, near=6, far=20), spot(-7, 10, 24, CROWS, near=20, far=50), spot(-10, 25, 55, HORSES, near=50, far=100),
        spot(-7, 20, 45, FAR_THUNDER, near=90, far=150, max_s=12),
        fly(-7, 10, 22, GUSTS, speed=30), verb(1.6, .45, .16)],
    "burning_fort": [  # H3: palisade bridges over a red, burning field
        bed(0, C("fire_high")), bed(-4, C("battle_steady"), C("unrest_murmur")), bed(-7, C("lava_windy")), bed(-9, C("geyser_bubbles")),
        bed(-11, C("doom_stream")),
        spot(-5, 4, 10, FIRE_POPS, near=4, far=16), spot(-6, 6, 15, WAR, near=50, far=120, max_s=10), spot(-8, 6, 14, LAVA, near=8, far=30),
        spot(-7, 10, 22, WOOD_CREAKS, near=4, far=14), spot(-7, 12, 28, BATTLE_CRIES, near=50, far=110), spot(-9, 15, 35, SCREAMS, near=50, far=110),
        spot(-7, 25, 55, FAR_THUNDER, near=90, far=150, max_s=12),
        fly(-7, 12, 26, CROWS[:8] + WINGS, speed=18), verb(1.3, .40, .14)],
    "siege_platform": [  # H4: top of a siege tower above the haze, fires on the deck
        bed(0, C("wind_heavy"), C("wind_whistle_howl")), bed(-4, C("battle_steady"), C("battle_movement_forest")), bed(-7, C("fire_stove")),
        spot(-5, 6, 15, WAR, near=60, far=130, max_s=10), spot(-6, 5, 12, WOOD_CREAKS, near=3, far=12), spot(-7, 6, 14, ROPE_CREAKS, near=4, far=14),
        spot(-8, 4, 10, FIRE_POPS, near=4, far=14), spot(-8, 10, 22, FLAGS, near=6, far=20), spot(-7, 12, 28, BATTLE_CRIES, near=70, far=130),
        spot(-6, 18, 40, FAR_THUNDER, near=90, far=150, max_s=12),
        fly(-5, 6, 14, GUSTS, speed=40, near=3, far=30), fly(-7, 10, 24, WINGS + CROWS[:6], speed=18), verb(0.9, .50, .08)],
    # Ice --------------------------------------------------------------------------------------------------------------
    "ice_docks": [  # I1: wooden docks and rope rails over icy water, a floor grate
        bed(0, C("snow_gusty"), C("oga_winter_wind")), bed(-4, C("glacial_lake_lap"), C("norway_soft_waves")), bed(-7, C("dock_berth_creak")),
        bed(-10, C("bsb_masts1"), C("bsb_masts2")),
        spot(-6, 6, 14, ROPE_CREAKS, near=4, far=16), spot(-6, 7, 16, WOOD_CREAKS, near=4, far=16), spot(-5, 9, 22, ICE, near=10, far=40),
        spot(-9, 12, 28, SPLASHES, near=8, far=25), spot(-9, 18, 40, CROWS, near=20, far=50), spot(-9, 45, 100, TOLL, near=60, far=110, max_s=14),
        spot(-11, 30, 70, WOLVES, near=60, far=110),
        fly(-6, 8, 18, GUSTS, speed=35), verb(1.0, .40, .10)],
    "ice_out": [  # I2: icy cliffs over open water, the frozen camp
        bed(0, C("snow_big_gusts"), C("wind_winter_open")), bed(-4, C("blizzard_melting")),
        bed(-8, C("glacial_lake_lap")), bed(-12, C("eerie_synth_wind")),
        spot(-6, 8, 20, ICE, near=10, far=40), spot(-14, 14, 32, ICE_SNAP, near=15, far=50), spot(-6, 20, 45, ICE_GROAN, near=30, far=80, max_s=12), spot(-8, 18, 40, CROWS, near=20, far=50),
        spot(-9, 28, 60, WOLVES, near=50, far=90), spot(-9, 40, 90, WOLF_FIGHT, near=50, far=90, max_s=12), spot(-8, 16, 36, ROCKS, near=25, far=60),
        fly(-5, 6, 14, GUSTS, speed=40, near=3, far=30), verb(0.9, .40, .08)],
    "ice_mine": [  # I3: mine mouth, rails and carts in the snow, timber props
        bed(0, C("mine_shaft")), bed(-5, C("snow_gusty")), bed(-8, C("bunker_drips")), bed(-13, C("dungeon_rumble")),
        spot(-4, 6, 15, ICE, near=8, far=35), spot(-6, 3, 8, DRIPS, near=4, far=20), spot(-6, 12, 28, CHAINS + METAL_CREAKS, near=10, far=35),
        spot(-7, 18, 40, ROCKS, near=15, far=45), spot(-8, 14, 30, CART + WOOD_CREAKS[:6], near=8, far=25), spot(-8, 40, 90, QUAKE, near=40, far=90, max_s=12),
        spot(-10, 20, 45, BEAST, near=40, far=80),
        fly(-8, 14, 30, GUSTS, speed=30, near=3, far=25), verb(2.4, .40, .22)],
    "frozen_falls": [  # I4: violet ice cavern behind the falls, a campfire and a chest
        bed(0, C("oga_waterfall"), C("bsb_small_waterfall")), bed(-5, C("eerie_cave"), C("sorata_cave")), bed(-8, C("fire_stove")),
        bed(-11, C("ice_drift")),
        spot(-5, 3, 8, DRIPS, near=4, far=20), spot(-5, 8, 18, ICE, near=8, far=35), spot(-7, 14, 30, BATS, near=10, far=35),
        spot(-9, 6, 14, FIRE_POPS, near=3, far=10), spot(-7, 18, 40, ICE_GROAN, near=20, far=60, max_s=12), spot(-11, 20, 45, CRYSTAL, near=10, far=30, pitch=.12),
        fly(-6, 16, 36, BATS, speed=24, near=3, far=30), verb(3.5, .40, .28)],
    "ice_cave": [  # I5: the yeti's ice cavern and its frozen pools
        bed(0, C("eerie_cave"), C("airy_cavern")), bed(-4, C("ice_drift")), bed(-7, C("snow_gusty")), bed(-12, C("ominous_booms")),
        spot(-3, 5, 13, ICE, near=8, far=35), spot(-13, 12, 28, ICE_SNAP, near=10, far=40), spot(-5, 3, 9, DRIPS, near=4, far=20), spot(-6, 16, 36, ICE_GROAN, near=20, far=60, max_s=12),
        spot(-7, 20, 45, BEAST, near=45, far=90), spot(-7, 40, 90, QUAKE, near=40, far=90, max_s=12), spot(-10, 20, 45, CRYSTAL, near=10, far=30, pitch=.12),
        fly(-9, 30, 60, GUSTS, speed=30, near=3, far=25), verb(4.0, .40, .32)],
    # Dream ------------------------------------------------------------------------------------------------------------
    "carnival": [  # J1/J2/J6: night carnival courtyards, striped tents, lantern strings, fences and barrels
        bed(0, C("watery_dreams"), C("dream_drone")), bed(-5, C("granular_abstract"), C("spellbound_drone")), bed(-8, C("bsb_wind_trees1")),
        bed(-11, C("forest_night_insects")),
        spot(-3, 8, 20, MUSICBOX, near=15, far=45, pitch=.12), spot(-5, 5, 12, CHIMES + WINDBELL, near=8, far=30, pitch=.15),
        spot(-8, 14, 30, GHOSTS, near=20, far=50, pitch=.2), spot(-8, 18, 40, LAUGHS, near=15, far=40, pitch=.15), spot(-9, 10, 22, FLAGS, near=8, far=25),
        spot(-9, 16, 34, WOOD_CREAKS + CART, near=6, far=20), spot(-9, 25, 55, WHISPERS, near=5, far=20, pitch=.15),
        fly(-7, 20, 45, GHOST_PASS, speed=20, pitch=.2), verb(1.6, .40, .18)],
    "toy_rooms": [  # J3: the toy rooms
        bed(0, C("dream_drone"), C("watery_dreams")), bed(-5, C("bsb_wind_inside2")), bed(-9, C("enchanting_bells")), bed(-12, C("fluttering_madness")),
        spot(-3, 7, 16, MUSICBOX, near=6, far=25, pitch=.12), spot(-6, 25, 60, CLOCKS, near=10, far=30, max_s=12), spot(-7, 10, 22, FLOOR_CREAKS, near=4, far=16),
        spot(-7, 16, 34, LAUGHS, near=8, far=30, pitch=.2), spot(-6, 6, 14, CHIMES, near=8, far=25, pitch=.15), spot(-9, 25, 55, WHISPERS, near=4, far=16, pitch=.15),
        spot(-10, 20, 45, DOOR_CREAKS, near=8, far=25),
        fly(-8, 25, 50, GHOST_PASS, speed=18, pitch=.2), verb(2.0, .40, .22)],
    "dream_void": [  # J4 floating castle, J5 dark starfield with lanterns
        bed(0, C("heaven_synth"), C("ethereal_breaths")), bed(-4, C("dream_whirlwind"), C("dream_drone")), bed(-9, C("monks_on_mars")),
        bed(-12, C("galactic_wind")),
        spot(-4, 6, 14, CHIMES, near=10, far=40, pitch=.2), spot(-6, 12, 26, MUSICBOX, near=25, far=60, pitch=.15), spot(-7, 10, 24, GUSTS, near=10, far=35),
        spot(-8, 25, 55, WHISPERS, near=5, far=25, pitch=.2), spot(-8, 20, 45, BELLS + WINDBELL, near=30, far=70, pitch=.12, max_s=12),
        spot(-10, 30, 60, GHOSTS, near=25, far=60, pitch=.2), spot(-11, 35, 75, CLOCKS, near=30, far=60, max_s=12),
        fly(-7, 18, 40, GHOST_PASS, speed=18, pitch=.2), verb(4.5, .40, .30)],
    # Sky --------------------------------------------------------------------------------------------------------------
    "sky": [  # K1-K3: floating isles, beacons, open sky
        bed(0, C("cold_altitude_wind"), C("jupiter_wind")), bed(-4, C("rising_skys"), C("wind_whistle_howl")), bed(-9, C("eerie_synth_wind")),
        spot(-3, 7, 16, GUSTS, near=8, far=30), spot(-5, 14, 32, THUNDER, near=70, far=140, max_s=12), spot(-7, 25, 55, FAR_THUNDER, near=100, far=160, max_s=12),
        spot(-9, 16, 36, CHIMES + WINDBELL, near=12, far=40, pitch=.2), spot(-9, 12, 28, FLAGS, near=8, far=25), spot(-9, 16, 36, CROWS, near=25, far=60),
        spot(-10, 18, 40, ZAPS, near=40, far=90, pitch=.12),
        fly(-5, 6, 14, GUSTS, speed=45, near=3, far=35), fly(-8, 14, 30, WINGS, speed=18), verb(1.0, .60, .10)],
    "airship": [  # K4: the airship fleet: decks, rigging, sails
        bed(0, C("marina_deck"), C("cold_altitude_wind")), bed(-4, C("wind_whistle_howl")), bed(-7, C("bsb_masts1"), C("bsb_masts2")),
        bed(-9, C("dock_berth_creak")),
        spot(-3, 5, 12, WOOD_CREAKS, near=6, far=25), spot(-5, 6, 14, ROPE_CREAKS, near=4, far=18), spot(-6, 7, 16, FLAGS, near=6, far=22),
        spot(-6, 18, 40, THUNDER, near=80, far=140, max_s=12), spot(-8, 20, 45, BELLS, near=30, far=70), spot(-8, 14, 30, METAL_CREAKS, near=10, far=30),
        spot(-10, 16, 36, CHAINS, near=8, far=25),
        fly(-5, 6, 14, GUSTS, speed=40, near=3, far=30), fly(-8, 14, 30, WINGS, speed=18), verb(1.0, .55, .10)],
    "slime_arena": [  # K5: slime pools on a sky platform
        bed(0, C("cold_altitude_wind"), C("jupiter_wind")), bed(-5, C("mudpot"), C("bsb_airlock_bubbles")), bed(-8, C("geyser_bubbles")),
        bed(-11, C("eerie_synth_wind")),
        spot(-3, 3, 8, BUBBLES, near=6, far=25), spot(-6, 8, 18, SPLASHES, near=6, far=20), spot(-6, 8, 18, STEAM, near=6, far=25),
        spot(-6, 14, 32, THUNDER, near=70, far=140, max_s=12), spot(-9, 16, 36, CHIMES + WINDBELL, near=12, far=40, pitch=.2),
        spot(-9, 14, 30, BUGS, near=3, far=12, pitch=.15),
        fly(-5, 6, 14, GUSTS, speed=45, near=3, far=35), verb(1.0, .55, .10)],
    # Secret -----------------------------------------------------------------------------------------------------------
    "office": [  # S1: the developer office after hours
        bed(0, S + "2024/MOD011.flac", S + "2017/RT_office, heater tone 2.flac"),
        bed(-5, S + "2017/Hvac,Cooling unit,Refrigerator,Int,Drone,Rattle,Roomtone,Loop.flac"), bed(-12, C("haunting_loop")),
        spot(-8, 14, 32, GHOSTS, near=15, far=40), spot(-9, 12, 26, FLOOR_CREAKS, near=6, far=20), spot(-9, 25, 60, CLOCKS, near=8, far=25, max_s=12),
        spot(-9, 20, 45, DOOR_CREAKS, near=8, far=25), spot(-11, 45, 100, WHISPERS, near=4, far=14), spot(-11, 30, 70, LAUGHS, near=10, far=30),
        verb(0.5, .50, .08)],
    "mushroom_garden": [  # S2: the mushroom garden
        bed(0, C("forest_night_insects"), C("jungle_night")), bed(-4, C("watery_dreams"), C("dream_drone")), bed(-8, C("bsb_forest_stream")),
        spot(-5, 4, 10, BIRDS, near=12, far=40, pitch=.25), spot(-7, 6, 14, BUGS, near=3, far=12, pitch=.2), spot(-7, 5, 12, FROGS, near=8, far=30, pitch=.2),
        spot(-6, 6, 14, CHIMES, near=8, far=30, pitch=.2), spot(-8, 6, 14, BUBBLES, near=4, far=16, pitch=.2), spot(-9, 14, 30, NIGHTINGALE, near=15, far=40),
        spot(-10, 8, 20, RUSTLES, near=4, far=14),
        fly(-7, 10, 22, BUGS + INSECTS, speed=12, near=2, far=14), verb(1.4, .45, .16)],
    "space": [  # S3: platforms floating in space
        bed(0, C("space_amb3"), C("ship_interior_muted")), bed(-5, C("jupiter_wind"), C("mercury_solar_wind")), bed(-10, C("monks_on_mars")),
        bed(-12, C("doom_stream")),
        spot(-5, 6, 14, CHIMES, near=10, far=40, pitch=.25), spot(-7, 12, 28, GUSTS, near=10, far=35, pitch=.15), spot(-7, 14, 32, ZAPS, near=15, far=50, pitch=.15),
        spot(-8, 20, 45, METAL_CREAKS, near=15, far=50, pitch=.15), spot(-9, 25, 55, GONGS + CRYSTAL, near=30, far=70, pitch=.15, max_s=12),
        spot(-10, 25, 55, WHISPERS, near=5, far=20, pitch=.2),
        fly(-7, 14, 30, GHOST_PASS, speed=26, pitch=.25), verb(4.0, .45, .28)],
    "trench": [  # S5: the trench maze
        bed(0, C("desert_canyon"), C("cold_altitude_wind")), bed(-5, C("unrest_murmur")), bed(-8, C("distant_thunderstorm")),
        spot(-5, 10, 22, CROWS, near=15, far=45), spot(-6, 14, 30, ROCKS, near=15, far=40), spot(-8, 20, 45, WAR, near=70, far=130),
        spot(-8, 25, 55, MARCH, near=40, far=90), spot(-9, 16, 36, BATTLE_CRIES, near=60, far=120), spot(-8, 20, 45, FAR_THUNDER, near=90, far=150, max_s=12),
        spot(-11, 14, 32, RATS, near=3, far=10),
        fly(-6, 8, 18, GUSTS, speed=35), fly(-7, 14, 30, WINGS + CROWS[:6], speed=18), verb(1.2, .50, .12)],
    "harbour": [  # S6: the boardwalk on the sea
        bed(0, C("norway_soft_waves"), C("bsb_sea_cliff")), bed(-4, C("marina_deck"), C("bsb_fishing_port")), bed(-8, C("harbor_gulls")),
        bed(-10, C("dock_berth_creak")),
        spot(-4, 6, 14, WOOD_CREAKS, near=6, far=25), spot(-6, 8, 18, ROPE_CREAKS, near=4, far=16), spot(-7, 10, 24, GULLS, near=15, far=50),
        spot(-8, 20, 45, BELLS, near=40, far=80), spot(-8, 10, 24, CROWS, near=15, far=45), spot(-9, 12, 28, SPLASHES, near=8, far=25),
        spot(-10, 25, 60, DOGS, near=40, far=80),
        fly(-7, 10, 22, WINGS, speed=16), verb(1.0, .50, .10)],
    "secret": [  # S4, S7-S9: hidden chambers
        bed(0, C("sanctuary_of_death"), C("horror_swirl")), bed(-5, C("haunting_loop"), C("dark_eerie")), bed(-9, C("bunker_drips")),
        bed(-12, C("doom_statiq")),
        spot(-5, 9, 20, CHIMES + GONGS, near=15, far=50, pitch=.15), spot(-7, 12, 28, GHOSTS, near=20, far=50), spot(-8, 20, 45, WHISPERS, near=4, far=16),
        spot(-8, 14, 32, CHAINS, near=8, far=30), spot(-8, 4, 10, DRIPS, near=4, far=18), spot(-10, 14, 32, BONES, near=6, far=18),
        spot(-10, 30, 70, COINS, near=8, far=25),
        fly(-8, 25, 50, GHOST_PASS, speed=22), verb(3.0, .35, .28)],
}

# ---- levels: id -> (name, palette, target RMS dBFS, extra layers) ---------------------------------------------------
# Targets: the louder realms (hell, battle, storms, lava) sit hotter; halls and tombs quieter so their spots carry.
LEVELS = {
    0x100: ("Castle A1 - courtyard", "castle_yard", -24, []),
    0x101: ("Castle A6 - keep", "castle_keep", -24, []),
    0x102: ("Castle A2 - tiled halls", "castle_hall", -25, []),
    0x103: ("Castle A3 - storerooms", "dungeon", -24, []),
    0x104: ("Castle A4 - lightning hall", "lightning_hall", -24, []),
    0x105: ("Castle A5 - brazier stair", "rampart_storm", -22, []),
    0x200: ("Mountain B1 - waterfall cliffs", "cliffs", -24, []),
    0x201: ("Mountain B2 - lava canyon", "lava_cliffs", -23, []),
    0x202: ("Mountain B3 - high pass", "mountain_pass", -23, []),
    0x203: ("Mountain B4 - magma cave", "magma_cave", -23, []),
    0x204: ("Mountain B5 - lava cavern", "lava_cave", -22, []),
    0x205: ("Mountain B6 - dragon lair", "dragon_lair", -22, []),
    0x300: ("Desert C1 - hieroglyph maze", "desert_maze", -24, []),
    0x301: ("Desert C2 - pyramid steps", "desert", -23, []),
    0x302: ("Desert C3 - dune scaffold", "desert_scaffold", -23, []),
    0x303: ("Desert C4 - oasis temple", "oasis_temple", -24, []),
    0x304: ("Desert C5 - statue arena", "desert_arena", -23, []),
    0x400: ("Forest D1 - swamp village", "swamp", -22, []),
    0x401: ("Forest D2 - root wood", "forest_dark", -23, []),
    0x402: ("Forest D3 - great tree", "great_tree", -23, []),
    0x403: ("Forest D4 - misty swamp", "misty_swamp", -22, []),
    0x404: ("Forest D5 - spider canopy", "spider_wood", -23, []),
    0x500: ("Temple E1 - cathedral", "cathedral", -25, []),
    0x501: ("Temple E2 - ruined sanctum", "sanctum", -24, []),
    0x600: ("Hell F1 - underworld", "hell", -21, []),
    0x601: ("Hell F2 - Skorne's lair", "hell_lair", -21, []),
    0x700: ("Town G1 - town", "town", -24, []),
    0x701: ("Town G2 - riverside", "town_river", -24, []),
    0x702: ("Town G3 - walled yard", "town_yard", -24, []),
    0x703: ("Town G4 - crypt sewers", "sewer", -24, []),
    0x704: ("Town G5 - graveyard", "graveyard", -23, []),
    0x800: ("Battlefield H1 - siege", "battle", -21, []),
    0x801: ("Battlefield H2 - gorge", "battle_gorge", -22, []),
    0x802: ("Battlefield H3 - burning fort", "burning_fort", -22, []),
    0x803: ("Battlefield H4 - siege platform", "siege_platform", -21, []),
    0x900: ("Ice I1 - frozen docks", "ice_docks", -23, []),
    0x901: ("Ice I2 - frozen camp", "ice_out", -22, []),
    0x902: ("Ice I3 - crystal mine", "ice_mine", -24, []),
    0x903: ("Ice I4 - frozen falls", "frozen_falls", -23, []),
    0x904: ("Ice I5 - yeti cavern", "ice_cave", -23, []),
    0xA00: ("Dream J1 - carnival", "carnival", -24, []),
    0xA01: ("Dream J2 - carnival", "carnival", -24, []),
    0xA02: ("Dream J3 - toy rooms", "toy_rooms", -25, []),
    0xA03: ("Dream J4 - floating castle", "dream_void", -24, []),
    0xA04: ("Dream J6 - carnival", "carnival", -24, []),
    0xA05: ("Dream J5 - starfield", "dream_void", -24, [spot(-8, 14, 30, WINGS, near=10, far=40, pitch=.2)]),
    0xB00: ("Sky K1 - beacon isle", "sky", -23, [bed(-6, C("glacial_lake_lap")), spot(-9, 10, 24, SPLASHES, near=8, far=25)]),
    0xB01: ("Sky K2 - raft on the lake", "sky", -23, [bed(-4, C("norway_soft_waves")), spot(-5, 5, 12, WOOD_CREAKS, near=3, far=12),
                                                      spot(-7, 6, 14, ROPE_CREAKS, near=3, far=12), spot(-9, 10, 24, SPLASHES, near=4, far=16)]),
    0xB02: ("Sky K3 - cloud scaffolds", "sky", -23, [spot(-5, 5, 12, WOOD_CREAKS, near=3, far=12), spot(-7, 6, 14, ROPE_CREAKS, near=3, far=14)]),
    0xB03: ("Sky K4 - airship fleet", "airship", -23, []),
    0xB04: ("Sky K5 - slime arena", "slime_arena", -23, []),
    0xC00: ("Secret S1 - Midway office", "office", -26, []),
    0xC01: ("Secret S2 - mushroom garden", "mushroom_garden", -24, []),
    0xC02: ("Secret S3 - space platforms", "space", -24, []),
    0xC04: ("Secret S5 - trench maze", "trench", -24, []),
    0xC05: ("Secret S6 - boardwalk", "harbour", -24, []),
    0xC08: ("Secret S9 - burning sky", "sky", -23, [bed(-4, C("lava_windy")), bed(-8, C("fire_stove")), spot(-8, 4, 10, LAVA, near=8, far=30),
                                                      spot(-9, 4, 10, FIRE_POPS, near=4, far=14), spot(-8, 30, 70, QUAKE, near=40, far=90, max_s=12)]),
}
for _i in range(9):
    LEVELS.setdefault(0xC00 + _i, (f"Secret S{_i + 1}", "secret", -24, []))

# Under the music a steady bed matters more than per-realm drama: the designed targets above keep their order but
# their spread is halved around -23.5 (hell -21 -> -22.25, the office -26 -> -24.75).
LEVELS = {k: (n, p, round(-23.5 + (t + 23.5) * .5, 2), e) for k, (n, p, t, e) in LEVELS.items()}

# Realm fallbacks (a level id the table above does not name): realm -> palette.
REALMS = {1: "castle_yard", 2: "cliffs", 3: "desert", 4: "forest_dark", 5: "cathedral", 6: "hell", 7: "town",
          8: "battle", 9: "ice_out", 10: "carnival", 11: "sky", 12: "secret"}
DEFAULT = "secret"

# ---- dynamic realm weather beds (scene_weather.h Kind 1..4) & lightning-synced distant thunder --------------------
# Kept deliberately quiet (-14.5..-21 dB relative to -20 dBFS bed norm) so weather adds authentic dark-fantasy
# atmosphere outdoors without ever overpowering music, combat, or ambience spots.
D_STORM = S + "2015/Thunderstorm_Distant_Fienup_001.flac"
WEATHER_BEDS = {
    1: [  # kRain: gothic rainstorm (no urban traffic; pure rain + distant storm undertone)
        bed(-14.5,
            S26 + "InMotionAudio - Back Garden Storm/STORM_StormAmbience11_InMotionAudio_BackGardenStorm.wav",
            S26 + "InMotionAudio - Back Garden Storm/STORM_StormAmbience13_InMotionAudio_BackGardenStorm.wav",
            B + "thunder_lightning/storm-and-rain-3-s2717.flac"),
        bed(-19.0, D_STORM),
    ],
    2: [  # kBlizzard: biting gothic alpine snowstorm & howling mountain gusts
        bed(-16.0,
            S + "2016/snow_ambience_wind_strong_08_gusty.flac",
            S + "2019/07 Blizzard_Snow melting_wind_MS stereo.flac",
            S + "2018/Wind Gusts 2016 Lookout Snow - Biggest Gusts Long.flac"),
        bed(-20.5, S26 + "344 Audio - Extreme Winds Vol. 1/WINDDsgn_EXT, Eye Of The Storm_344 Audio_Extreme Winds Vol 1.wav"),
    ],
    3: [  # kEmbers: crackling volcanic cinders, drifting embers & hot hellfire updraft
        bed(-16.5,
            S26 + "344 Audio - Haunting Ambiences Vol. 5/FIRECrkl_Fire Crackling, Popping, Witch's Cauldron_344 Audio_Haunting Ambiences Vol 5.wav",
            S + "2018/Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac"),
        bed(-21.0, S + "2018/Lava Lava Windy.flac"),
    ],
    4: [  # kSandstorm: dry arid desert wind & blowing golden sand grit
        bed(-16.0,
            S + "2018/wind_desert_01_60_loop.flac",
            S + "2019/Desert Soundscape - Wind - Loop.flac"),
        bed(-19.5,
            MX + "sand-in-the-desert.wav",
            S26 + "Epic Stock Media - Synthesized Nature Loops and Sounds/WINDInt_Loop Weather Wind Whipping Constricted Flow Turbulent 01_ESM_SNLS.wav"),
    ],
}
WEATHER_THUNDER = (-15.0, 0.08, 10, [
    S + "2015/Thunder_Rumble_Deep_Fienup_003.flac",
    S + "2018/thunder_mountainous_distant_03.flac",
    S + "2023/THUN_InsJ_Thunder_Distant_01_EQ.flac",
])
