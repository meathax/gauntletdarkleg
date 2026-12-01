"""Per-level ambience design (docs/audio/AMBIENCE.md), read by tools/audio/build_sound_map.py.

Every playable level (id = 0x8021CBE8 = realm << 8 | index) gets its own soundscape: looping beds (several layers
crossfaded in on level entry) plus spots, one-shots the engine places at random points around the listener every
MIN..MAX seconds (frogs, drips, crows, distant howls). Palettes are reusable soundscapes; a level picks one and may
add its own layers. Gains are relative inside a palette; tools/audio/ambience/calibrate.py measures every level with
the engine and writes the per-level trim (calibration.json) that brings it to its TARGET loudness.
Paths are relative to third_party/audio_library/sfx.
"""

S = "sonniss_archive/"
S26 = "sonniss/2026/"
A = "bigsoundbank/ambience_beds/"
B = "bigsoundbank/"
OGA = "opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_"
MX = "mixkit/ambience/"

# ---- one-shot pools for spots ------------------------------------------------------------------------------------
FROGS = ["soundbible/night_forest_ambience/2033-Frogs.wav",
         S26 + "Epic Stock Media - Synthesized Nature Loops and Sounds/ANMLAmph_Animal Frog Echo Short Squished Frequency Formant 03_ESM_SNLS.wav"]
BUBBLES = ["opengameart/40-cc0-water-splash-slime-sfx/bubble_01.ogg", "opengameart/40-cc0-water-splash-slime-sfx/bubble_03.ogg",
           "opengameart/40-cc0-water-splash-slime-sfx/loop_bubbles_02.ogg", "opengameart/40-cc0-water-splash-slime-sfx/splash_06.ogg"]
CROWS = [B + "night_forest_ambience/carrion-crow-1-s3461.flac", B + "night_forest_ambience/carrion-crow-3-s3463.flac",
         "opengameart/superpowers-assets-sound-effects/sound effects/western-fps-2d/raven-2.ogg", "soundbible/night_forest_ambience/935-Raven.wav"]
OWLS = [B + "night_forest_ambience/tawny-owl-1-s1763.flac", B + "night_forest_ambience/tawny-owl-2-s1764.flac",
        B + "night_forest_ambience/tawny-owl-3-s3459.flac", B + "night_forest_ambience/long-eared-owl-1-s0936.flac",
        B + "night_forest_ambience/barn-owl-s1400.flac"]
WOLVES = ["soundbible/wolf_howl_snarl/2132-Wolf-Howling-Yipping.wav", "wikimedia/wolf_howls/Wolf_howls.ogg",
          "wikimedia/wolf_howls/Mean5th_Wolf_5th.ogg"]
BIRDS = [f"opengameart/forest-bird-sounds/Forest Birds/Forest Birds {i}.wav" for i in (1, 2, 3, 4, 5, 7)]
INSECTS = [B + "spider_insect/insect-song-2-s3185.flac", B + "night_forest_ambience/song-of-nocturnal-insect-1-s0424.wav",
           "mixkit/spider_insect/flickering-insect-whoosh.wav", "mixkit/spider_insect/fast-insect-pass-by.wav"]
BUGS = ["opengameart/80-cc0-creature-sfx/bug_01.ogg", "opengameart/80-cc0-creature-sfx/bug_02.ogg",
        "opengameart/80-cc0-creture-sfx-2/bug_06.ogg", "opengameart/80-cc0-creture-sfx-2/bug_07.ogg"]
DRIPS = [B + "cave_ambience_drips/drops-of-water-1-s1384.flac", B + "cave_ambience_drips/drops-of-water-2-s1385.flac",
         B + "cave_ambience_drips/drops-of-water-3-s1386.flac", B + "cave_ambience_drips/drops-of-water-4-s1387.flac",
         "mixkit/ambience/water-drop-splashes-in-cave.wav"]
BATS = [B + "rat_bat_swarm/cries-of-bats-s0458.flac", "soundbible/rat_bat_swarm/238-Bats-Vocalizing.wav"]
RATS = [B + "rat_bat_swarm/rat-nibbling-s0185.wav", B + "rat_bat_swarm/mouse-screams-s0459.wav"]
ROCKS = ["mixkit/stone_rumble/stone-debris-falling.wav", B + "rumble_rockfall/fall-of-stone-s1022.flac",
         B + "rumble_rockfall/explosion-far-away-s1023.flac"]
CHAINS = [B + "chains/heavy-chain-s0359.wav", B + "chains/medium-chain-1-s0360.wav", B + "chains/medium-chain-2-s0361.wav"]
GROANS = [B + f"undead_groan/zombie-{i}-s{2105 + i}.flac" for i in (1, 3, 5, 7)]
GHOSTS = [B + f"ghost_wail/ghost-{i}-s20{45 + i}.flac" for i in (1, 2, 4, 6, 8)]
CREAKS = [B + "gate_portcullis/long-creaking-door-s0306.wav", "mixkit/gate_chains/ship-hull-creak.wav",
          B + "gate_portcullis/creaking-door-2-s3205.flac"]
THUNDER = [B + "thunder_lightning/thunder-3-s3114.flac", B + "thunder_lightning/thunder-6-s3179.flac",
           B + "thunder_lightning/thunder-7-s3180.flac", "mixkit/lightning_electric/cinematic-long-thunder.wav"]
LAVA = ["mixkit/fire_explosion/big-volcano-lava-bubble-burst.wav", "mixkit/fire_explosion/volcano-lava-and-ash-burst.wav",
        "mixkit/fire_explosion/volcano-lava-hiss.wav"]
BELLS = [B + "bells_gongs/bronze-bell-1-s2703.flac", B + "bells_gongs/bronze-bell-3-s2705.flac", B + "bells_gongs/bell-1-o-clock-s3446.flac"]
GONGS = [B + "bells_gongs/gong-sweet-s1482.flac", "99sounds/99-sound-effects/99 Sound Effects/WAV/Metal - King Gong.wav"]
ICE = [S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, crack, ice block snapping-001.wav",
       S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, surface cracking, fissure, fast, hard-003.wav",
       S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, block of ice crushed, heavy-015.wav"]
WAR = ["99sounds/cinematic-sounds/99SxFS Cinematic Sounds/SOUNDS/SFX/Accent - War Drum 01.wav", "freesoundslibrary/cinematic/epic-horn-blast.mp3",
       "mixkit/whoosh_sword/sword-slashes-in-battle.wav", "mixkit/fire_explosion/masive-explosion-in-battle.wav",
       S + "2015/EFX EXT GROUP Battle Approach 01 A.wav"]
DEMONS = ["mixkit/demon_voices/dark-demon-monster-voice.wav", "mixkit/demon_voices/demon-monster-ritual-voice.wav",
          "mixkit/roars/monsters-scream.wav", "mixkit/roars/angry-dragon-roar-echo.wav"]
BEAST = ["mixkit/roars/beast-long-roar.wav", "mixkit/roars/big-dragon-in-the-wild-roar.wav", "opengameart/animal-or-beast-sounds/Beast or Animal/Growl 1.wav"]
CHIMES = [B + f"magic_portal_hum/chimes-dream-{i}-s20{78 + i}.flac" for i in (1, 2, 3, 4)]
MUSICBOX = [S26 + "Sonic Bat - Music Boxes/SBmb_Music Box A 013.wav", S26 + "Sonic Bat - Music Boxes/SBmb_Music Box B 028.wav",
            S26 + "Sonic Bat - Music Boxes/SBmb_Music Box C 059.wav", S26 + "Sonic Bat - Music Boxes/SBmb_Music Box C Wind Up 006.wav"]
WHISTLE = [S26 + "InMotionAudio - The Death Whistle/CREAEthr_Aztec Death Whistle Drone_05_IMA_Death Whistle Samples.wav"]
METAL = [S26 + "The Noisery - Moaning Metal/DSGNTonl_Designed Metal Bowed Screech Tonal Reverb 7_The Noisery_Moaning Metal.wav",
         S26 + "The Noisery - Moaning Metal/DSGNTonl_Metal Scrape Low Tonal LFE 4_The Noisery_Moaning Metal.wav"]
GUSTS = ["mixkit/magic/cinematic-whoosh-magic-gust.wav", B + "wind/whistling-of-the-wind-2-s0155.wav", B + "wind/masts-whistling-1-s2443.flac"]
FIRE = [OGA + "_Fire_Elemental_Torch_Flame.mp3", B + "torch_campfire_loop/fireplace-3-s2855.flac"]


def bed(gain, *files, max_s=40):
    return ("bed", gain, max_s, list(files))


def spot(gain, lo, hi, files, near=12, far=45, pitch=.06, max_s=10, move=0):
    return ("spot", gain, lo, hi, near, far, pitch, max_s, list(files), move)


def fly(gain, lo, hi, files, speed=25, near=4, far=40, pitch=.08, max_s=8):
    """A spot that travels past the listener: starts FAR away, passes NEAR beside them at SPEED units/s."""
    return spot(gain, lo, hi, files, near=near, far=far, pitch=pitch, max_s=max_s, move=speed)


def verb(rt60, damp, wet):
    """The level's acoustic space: engine reverb decay (s), brightness (0..1) and level (0..1)."""
    return ("verb", rt60, damp, wet)


# ---- palettes ------------------------------------------------------------------------------------------------------
P = {
    "swamp": [bed(0, S + "2018/swamp_ambience_night_05_120_loop.flac", S + "2017/TROPICAL Wetland swamp evening foaming frog dusk chorus.flac"),
              bed(-5, S + "2018/BG_SouthAfrica_Wetland_Park_Kosi_Forest_Lodge_Night.flac", S + "2017/Rice field frogs and insects close, wide at night 376.flac"),
              bed(-9, A + "froux-peat-bogs-s1349.flac", OGA + "Water_Enviroments_Swamp.mp3"),
              spot(-2, 3, 9, FROGS, near=6, far=30), spot(-6, 4, 11, BUBBLES, near=4, far=18), spot(-6, 14, 30, OWLS + CROWS),
              spot(-9, 8, 18, BUGS, near=3, far=10)],
    "forest_dark": [bed(0, S + "2017/FRST - Amb Forest 2.flac", OGA + "Forest_Enviroments_Spooky_Forest.mp3"),
                    bed(-5, S + "2017/Forest  cicadas insects and birds at night_120113_01.flac", MX + "scary-woods-at-night.wav"),
                    bed(-10, A + "wind-and-tree-squeaks-s1051.flac"),
                    spot(-4, 9, 22, OWLS), spot(-5, 10, 24, CROWS), spot(-9, 25, 55, WOLVES, near=40, far=80), spot(-8, 14, 30, CREAKS, near=10, far=30)],
    "forest_day": [bed(0, S + "2017/Amb, Forest, Birds, Wind, Water, MS_01.flac", A + "forest-sika-deer-rut-s3616.flac"),
                   bed(-6, A + "evening-birds-s1859.flac", OGA + "Forest_Enviroments_Enchanted_Forest.mp3"),
                   bed(-11, A + "wind-and-tree-squeaks-s1051.flac"),
                   spot(-4, 5, 13, BIRDS), spot(-8, 14, 32, CROWS), spot(-10, 16, 34, CREAKS, near=12, far=30)],
    "spider_wood": [bed(0, S + "2020/Eerie Night Ambience.flac", MX + "night-forest-with-insects.wav"),
                    bed(-4, A + "cicadas-s3002.flac", B + "spider_insect/insect-song-2-s3185.flac"),
                    bed(-10, S + "2016/Drone_Horror_Swirling Wind_01.flac"),
                    spot(-3, 3, 8, BUGS + INSECTS, near=3, far=14), spot(-7, 12, 26, CREAKS), spot(-8, 15, 30, OWLS)],
    "cave": [bed(0, S + "2019/ATMO EERIE Cave, Water Drips, Emptyness, Howling Interior Wind, Oppressive, LOOP.flac",
                 S + "2019/Bolivia_Sorata_San_Pedro_Caves_Amb_Int_01_ST.flac"),
             bed(-5, S + "2018/Underground atmosphere - Wind 2 - Loop.wav", A + "cave-2-s2136.flac"),
             bed(-9, S + "2018/cave_drips_05_30_loop.flac", S + "2017/FRST - Cave River 1.flac"),
             spot(-2, 2, 6, DRIPS, near=4, far=22), spot(-7, 14, 32, BATS, near=10, far=35), spot(-6, 18, 40, ROCKS, near=20, far=50)],
    "dungeon": [bed(0, S + "2016/Drone_DungeonRumble_01.flac", "opengameart/ambience/loopable-dungeon-ambience/dungeon_ambient_1_0.ogg"),
                bed(-4, S + "2020/INT Torture Chamber, Roomtone, Lights, Hum, Air.flac", MX + "creepy-tomb-ambience.wav"),
                bed(-9, S + "2018/cave_drips_05_30_loop.flac", MX + "damp-cavern-ambience.wav"),
                spot(-4, 6, 15, CHAINS, near=8, far=30), spot(-5, 3, 8, DRIPS, near=4, far=20), spot(-6, 12, 26, GROANS, near=20, far=50),
                spot(-8, 10, 24, RATS, near=4, far=14), spot(-8, 15, 32, CREAKS, near=12, far=35)],
    "castle_hall": [bed(0, S + "2018/GS amb empty domed hall QUAD.flac", MX + "creepy-tomb-ambience.wav"),
                    bed(-6, B + "wind/wind-from-inside-1-s1714.flac", B + "wind/wind-from-inside-2-s1715.flac"),
                    bed(-8, OGA + "_Fire_Elemental_Torch_Flame.mp3", B + "torch_campfire_loop/fireplace-3-s2855.flac"),
                    spot(-6, 10, 24, CHAINS + CREAKS, near=10, far=35), spot(-9, 18, 40, GHOSTS, near=25, far=60)],
    "castle_yard": [bed(0, S + "2020/Eerie Night Ambience.flac", S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac"),
                    bed(-5, B + "wind/strong-wind-and-trees-1-s1450.flac", S + "2016/Drone_Horror_Swirling Wind_01.flac"),
                    bed(-9, OGA + "_Fire_Elemental_Torch_Flame.mp3"),
                    spot(-4, 9, 20, CROWS), spot(-9, 25, 55, WOLVES, near=45, far=90), spot(-7, 14, 30, CHAINS + CREAKS, near=12, far=30),
                    spot(-10, 30, 70, BELLS, near=50, far=90)],
    "rampart_storm": [bed(0, S + "2020/WEATHER WIND Mountain Slope, Strong, Inside Jacket Hood, Sustained Blustery, Gusty, Binaural, Patagonia, LOOP.flac",
                          S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac"),
                      bed(-4, MX + "evil-storm-atmosphere.wav", S26 + "Sonic Bat - Stormy Night Ambience/SBsna_City Block Square Storm 003.wav"),
                      spot(-2, 12, 28, THUNDER, near=60, far=120, max_s=12), spot(-6, 8, 18, CROWS + GUSTS)],
    "cliffs": [bed(0, S + "2017/Forest cold wind in alitude the morning_120208_00.flac", OGA + "Weather_Mountain_Peak.mp3"),
               bed(-4, S + "2018/wind_harsh_mountain_02_30_loop.flac"),
               bed(-10, S26 + "Just Sound Effects - Highlands of Norway/AMBSwmp_Meadow Pipits calling many Insects humming Wind blowing through Grass_JSE_HoN_Stereo.wav"),
               spot(-5, 10, 24, CROWS), spot(-6, 18, 40, ROCKS, near=25, far=60), spot(-8, 7, 16, GUSTS, near=8, far=25)],
    "high_wind": [bed(0, S + "2018/wind_harsh_mountain_02_30_loop.flac", S + "2020/WEATHER WIND Mountain Slope, Strong, Inside Jacket Hood, Sustained Blustery, Gusty, Binaural, Patagonia, LOOP.flac"),
                  bed(-5, S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac", S + "2015/Drone Rising Skys.flac"),
                  spot(-4, 6, 14, GUSTS, near=8, far=30), spot(-6, 20, 45, THUNDER, near=80, far=140, max_s=12), spot(-9, 14, 32, CROWS)],
    "lava_cave": [bed(0, S + "2018/Lava Lava Windy.flac", MX + "inside-a-volcano.wav"),
                  bed(-4, S + "2019/ETH Volcano medium activity magma erupting continuously degassing and rock falling.flac", MX + "bubbling-volcano-lava.wav"),
                  bed(-8, S + "2018/Underground atmosphere - Wind 2 - Loop.wav", S + "2018/Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac"),
                  spot(-2, 3, 8, LAVA, near=6, far=30), spot(-6, 14, 30, ROCKS, near=20, far=50), spot(-9, 22, 50, BEAST, near=50, far=90)],
    "desert": [bed(0, S + "2018/wind_desert_01_60_loop.flac", S + "2019/Desert Soundscape - Wind - Loop.flac"),
               bed(-5, S + "2019/Bolivia_Uyuni_Desert_Amb_Ext_14_ST.flac", S + "2020/AMBIENCE Desert Soft Day.flac"),
               bed(-9, A + "cicada-1-long-s2397.flac", MX + "sand-in-the-desert.wav"),
               spot(-6, 9, 22, GUSTS, near=8, far=30), spot(-8, 16, 36, CROWS), spot(-9, 25, 60, BEAST, near=60, far=110)],
    "desert_city": [bed(0, S + "2017/Desert canyon quiet, light birds and wind, large reverb_160821_006.flac", S + "2018/wind_desert_01_60_loop.flac"),
                    bed(-5, OGA + "Water_Enviroments_Mountain_Stream.mp3", "99sounds/water-sounds/99Sounds Water Sounds/WATRFlow_Continuous Water Flow 01_SLK_WATERSOUNDS.wav"),
                    bed(-9, A + "cicadas-s3002.flac"),
                    spot(-6, 10, 24, GUSTS), spot(-8, 14, 30, CROWS), spot(-9, 20, 45, BELLS, near=50, far=90)],
    "tomb": [bed(0, S + "2015/Drone Airy Cavern.flac", MX + "creepy-tomb-ambience.wav"),
             bed(-5, S + "2018/Underground atmosphere - Wind 2 - Loop.wav", S + "2020/AMBIENCE_THE_HAUNTING_LOOP_02.flac"),
             bed(-10, MX + "sand-in-the-desert.wav"),
             spot(-5, 8, 20, ROCKS + CREAKS, near=10, far=35), spot(-7, 14, 30, GHOSTS, near=20, far=50), spot(-8, 10, 22, RATS + BUGS, near=3, far=12)],
    "ice_out": [bed(0, S + "2016/snow_ambience_wind_strong_08_gusty.flac", S + "2018/WINTER Forest windy whistling blizzard snow with raven bird croaking, North Laurentian Woods, Canada_LOOP.LR.flac"),
                bed(-4, S + "2019/07 Blizzard_Snow melting_wind_MS stereo.flac", S + "2018/Wind Gusts 2016 Lookout Snow - Biggest Gusts Long.flac"),
                spot(-4, 8, 20, ICE, near=10, far=40), spot(-7, 9, 22, GUSTS), spot(-8, 18, 40, CROWS), spot(-10, 28, 60, WOLVES, near=50, far=90)],
    "ice_docks": [bed(0, S + "2016/snow_ambience_wind_strong_08_gusty.flac", OGA + "Weather_Winter_Wind.mp3"),
                  bed(-3, S26 + "Just Sound Effects - Highlands of Norway/WATRLap_Small Waves sloshing onto Rock Slabs at huge Glacial Lake _JSE_HoN_Quad.wav",
                      S26 + "Just Sound Effects - Rocky Coast of Norway/WATRWave_Soft Waves Cliffs_JSE_RCoN_Stereo.wav"),
                  spot(-4, 7, 16, CREAKS, near=8, far=30), spot(-5, 9, 22, ICE), spot(-9, 25, 55, BELLS, near=50, far=90)],
    "ice_mine": [bed(0, S + "2018/Coal Mine, Mine Shaft, Bottom Level, Room Tone, Tone, Hum.flac", S + "2017/Ambience, Zinc Mine, Running Water Distant Cave Underground.flac"),
                 bed(-5, S + "2018/cave_drips_05_30_loop.flac", S + "2018/Underground atmosphere - Wind 2 - Loop.wav"),
                 spot(-3, 6, 15, ICE, near=8, far=35), spot(-5, 3, 8, DRIPS), spot(-6, 12, 28, CHAINS + METAL, near=10, far=35), spot(-7, 18, 40, ROCKS)],
    "ice_cave": [bed(0, S + "2019/ATMO EERIE Cave, Water Drips, Emptyness, Howling Interior Wind, Oppressive, LOOP.flac", A + "cave-1-s2135.flac"),
                 bed(-4, S26 + "Alexander Kopeikin - 100 kHz Designed Ice/ice, movement, ice drift, ice field cracking up, initial, wide-001.wav",
                     S + "2016/snow_ambience_wind_strong_08_gusty.flac"),
                 spot(-3, 5, 13, ICE, near=8, far=35), spot(-5, 3, 9, DRIPS), spot(-8, 20, 45, BEAST, near=45, far=90)],
    "waterfall_cave": [bed(0, OGA + "Water_Enviroments_Waterfall.mp3", S + "2017/FRST - Cave River 1.flac"),
                       bed(-4, S + "2019/ATMO EERIE Cave, Water Drips, Emptyness, Howling Interior Wind, Oppressive, LOOP.flac"),
                       spot(-4, 3, 8, DRIPS), spot(-5, 8, 18, ICE), spot(-8, 14, 30, BATS)],
    "cathedral": [bed(0, S + "2018/GS amb empty domed hall QUAD.flac", S + "2016/churches, service at Peter and Paul cathedral.flac"),
                  bed(-5, "wikimedia/chant_choir/KevinMacLeod_-_Gregorian_Chant.ogg", A + "mass-organ-singing-and-exit-s2793.flac"),
                  bed(-8, B + "wind/wind-from-inside-2-s1715.flac", S + "2016/Angels behind the wall.wav"),
                  spot(-5, 14, 32, BELLS + GONGS, near=30, far=70, max_s=12), spot(-8, 12, 28, GHOSTS, near=20, far=50), spot(-9, 16, 34, CREAKS)],
    "hell": [bed(0, S + "2017/hell ambiance 01.flac", "opengameart/ghost/horror-sound-effects-library/Ambience_Hell_00.wav"),
             bed(-3, S + "2020/DRONE Hell Swarm.flac", S + "2023/Dark Ambience Pad High Screaming Swarm.flac"),
             bed(-6, S + "2018/Lava Lava Windy.flac", S26 + "344 Audio - Haunting Ambiences Vol. 5/FIRECrkl_Fire Crackling, Popping, Witch's Cauldron_344 Audio_Haunting Ambiences Vol 5.wav"),
             spot(-3, 5, 12, LAVA, near=8, far=30), spot(-4, 8, 18, DEMONS, near=30, far=70), spot(-6, 9, 20, CHAINS + WHISTLE, near=15, far=45),
             spot(-8, 12, 26, GHOSTS)],
    "town": [bed(0, S + "2017/Village quiet chicken hen symphony early the morning_140306_01.flac", B + "wind/strong-wind-and-trees-1-s1450.flac"),
             bed(-5, S + "2017/MEDIEVAL, Smithy - 24 - Bellows - Fire, oven accent.flac"),
             bed(-10, S + "2017/Village medium in a canyon voices activity and horses, wide reverb_160822_001.flac"),
             bed(-9, S26 + "Ivo Vicic - Church Bells/25 Church Bells, Far Distance, Rural Soundscape Distant, Hills Ridge, Spring 02.wav"),
             spot(-5, 12, 26, CROWS), spot(-6, 9, 22, CREAKS + CHAINS), spot(-9, 25, 55, BELLS, near=50, far=90)],
    "graveyard": [bed(0, S + "2020/Eerie Night Ambience.flac", MX + "terror-night-ambiance.wav"),
                  bed(-5, S + "2017/GHOSTS Atmosphere Pishacha Turmoil.LR.flac", B + "night_forest_ambience/night-after-rain-s0621.wav"),
                  spot(-4, 9, 20, OWLS + CROWS), spot(-6, 10, 24, GHOSTS, near=15, far=45), spot(-7, 12, 28, GROANS, near=20, far=50),
                  spot(-9, 25, 60, WOLVES, near=50, far=90), spot(-10, 30, 70, BELLS, near=60, far=100)],
    "sewer": [bed(0, MX + "damp-cavern-ambience.wav", MX + "creepy-cavern-ambience-loop.wav"),
              bed(-4, "99sounds/water-sounds/99Sounds Water Sounds/WATRFlow_Continuous Water Flow 01_SLK_WATERSOUNDS.wav", S + "2018/cave_drips_05_30_loop.flac"),
              spot(-3, 3, 8, DRIPS), spot(-6, 8, 20, RATS, near=4, far=14), spot(-7, 12, 28, METAL + CHAINS)],
    "battle": [bed(0, S + "2015/EFX EXT GROUP Battle Steady Fighting 03 A.flac", S + "2015/EFX EXT GROUP Battle Approach 01 A.wav"),
               bed(-4, S + "2015/EFX EXT GROUP Unrest Murmur 01 A .flac", S + "2015/EFX EXT GROUP Battle End Agony Moans 02 A.flac"),
               bed(-6, MX + "evil-storm-atmosphere.wav", S + "2018/Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac"),
               spot(-3, 6, 15, WAR, near=40, far=110, max_s=10), spot(-6, 14, 30, THUNDER, near=80, far=140, max_s=12), spot(-6, 9, 20, CROWS)],
    "war_tent": [bed(0, S + "2020/INT Torture Chamber, Roomtone, Lights, Hum, Air.flac", S + "2016/Drone_DungeonRumble_01.flac"),
                 bed(-4, S + "2015/EFX EXT GROUP Battle Steady Fighting 03 A.flac"),
                 bed(-7, OGA + "_Fire_Elemental_Torch_Flame.mp3", B + "torch_campfire_loop/fireplace-3-s2855.flac"),
                 spot(-4, 8, 20, WAR, near=50, far=120), spot(-6, 10, 24, CHAINS + CREAKS, near=8, far=25)],
    "carnival": [bed(0, S + "2019/DD Watery Dreams.flac", S + "2023/Dream_Drone_09.flac"),
                 bed(-5, S + "2020/Granular Abstract Ambient Atmosphere (2).flac", S26 + "Alexander Kopeikin - Emotion and Magic/magic, drone, tension, spellbound, evanescence-002.wav"),
                 spot(-3, 8, 20, MUSICBOX, near=15, far=45, pitch=.12), spot(-5, 5, 12, CHIMES, near=8, far=30, pitch=.15),
                 spot(-8, 14, 30, GHOSTS, near=20, far=50, pitch=.2)],
    "dream_void": [bed(0, S + "2020/Bluezone_BC0270_heaven_synth_atmosphere_004.flac", S + "2019/Ethereal Breaths - Abstract w_Reverb.wav"),
                   bed(-4, S + "2016/Angels behind the wall.wav", S + "2023/Dream_Drone_09.flac"),
                   spot(-4, 6, 14, CHIMES, near=10, far=40, pitch=.2), spot(-6, 12, 26, MUSICBOX, near=25, far=60, pitch=.15),
                   spot(-8, 10, 24, GUSTS)],
    "sky": [bed(0, S + "2018/wind_harsh_mountain_02_30_loop.flac", S + "2015/Drone Rising Skys.flac"),
            bed(-4, S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac", B + "wind/whistling-of-the-wind-1-s0147.wav"),
            bed(-9, S + "2020/WEATHER WIND Synth, Static Pitch, Evolutive, Low Medium, Howling, Whistling, Eerie.flac"),
            spot(-3, 7, 16, GUSTS, near=8, far=30), spot(-5, 14, 32, THUNDER, near=70, far=140, max_s=12), spot(-9, 16, 36, CHIMES, pitch=.2)],
    "office": [bed(0, S + "2024/MOD011.flac", S + "2017/RT_office, heater tone 2.flac"),
               bed(-5, S + "2017/Hvac,Cooling unit,Refrigerator,Int,Drone,Rattle,Roomtone,Loop.flac"),
               bed(-12, S + "2020/AMBIENCE_THE_HAUNTING_LOOP_02.flac"),
               spot(-8, 14, 32, GHOSTS, near=15, far=40), spot(-9, 12, 26, CREAKS, near=8, far=25)],
    "space": [bed(0, S + "2018/Space_Ambiences_03.flac", S26 + "Cinematic Sound Design - Sci-Fi Drones/Roomtone Space Ship Interior Muted.wav"),
              bed(-5, S + "2017/SPDR - Jupiter - Massive, Heavy Wind, Big.flac"),
              spot(-5, 6, 14, CHIMES, near=10, far=40, pitch=.25), spot(-7, 12, 28, GUSTS, pitch=.15)],
    "airship": [bed(0, S + "2019/PM_COSTAL_SPAIN_11 Marina, Docks, Floating Pier, Deck, Waves, Wind, Sail Flap, Flags, Creaks, Gr.flac",
                    S + "2018/wind_harsh_mountain_02_30_loop.flac"),
                bed(-4, S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac"),
                bed(-9, B + "wind/masts-whistling-1-s2443.flac"),
                spot(-3, 5, 12, CREAKS, near=6, far=25), spot(-6, 7, 16, GUSTS), spot(-7, 18, 40, THUNDER, near=80, far=140, max_s=12),
                spot(-9, 20, 45, BELLS, near=30, far=70)],
    "trench": [bed(0, S + "2017/Desert canyon quiet, light birds and wind, large reverb_160821_006.flac", S + "2017/Forest cold wind in alitude the morning_120208_00.flac"),
               bed(-5, S + "2015/EFX EXT GROUP Unrest Murmur 01 A .flac"),
               spot(-5, 10, 22, CROWS), spot(-6, 14, 30, ROCKS, near=15, far=40), spot(-8, 20, 45, WAR, near=70, far=130)],
    "harbour": [bed(0, S26 + "Just Sound Effects - Rocky Coast of Norway/WATRWave_Soft Waves Cliffs_JSE_RCoN_Stereo.wav",
                    S26 + "Just Sound Effects - Highlands of Norway/WATRLap_Small Waves sloshing onto Rock Slabs at huge Glacial Lake _JSE_HoN_Quad.wav"),
                bed(-4, S + "2019/PM_COSTAL_SPAIN_11 Marina, Docks, Floating Pier, Deck, Waves, Wind, Sail Flap, Flags, Creaks, Gr.flac"),
                spot(-4, 6, 14, CREAKS, near=6, far=25), spot(-8, 20, 45, BELLS, near=40, far=80)],
    "secret": [bed(0, S + "2023/Dark Ambience Drone Sanctuary Of Death.flac", MX + "cinematic-suspense-ambience.wav"),
               bed(-5, S + "2020/AMBIENCE_THE_HAUNTING_LOOP_02.flac", S + "2016/Drone_Horror_Swirling Wind_01.flac"),
               spot(-5, 9, 20, CHIMES + GONGS, near=15, far=50, pitch=.15), spot(-7, 12, 28, GHOSTS)],
}

# ---- gothic pass: dread undertones, fly-bys, rare distant events, and a room per palette ----------------------------
WHISPERS = [S + "2019/CREATURE GHOST Male, Whisper, Breathe, Language, Short, DRY 01.flac",
            S + "2020/Male Ghostly Voice, Hide, Creepy, Air, Spirit, Ethereal, Wet.flac",
            S + "2020/Female Ghostly Breath, Reverse, Exhale, Air, Spirit, Ethereal, Wet 4.flac"]
GHOST_PASS = [S + "2020/SFX_Ghost_Whoosh_Female_05.flac", S + "2020/SFX_Ghost_Whoosh_Female_13.flac",
              S + "2020/SFX_Ghost_Whoosh_Male_03.flac", S + "2020/SFX_Ghost_Whoosh_Male_10.flac",
              S + "2017/GHOSTS Pass-By Witchery Shiver.LR.flac"]
FAR_THUNDER = [S + "2015/Thunder_Rumble_Deep_Fienup_003.flac", S + "2018/thunder_mountainous_distant_03.flac",
               S + "2023/THUN_InsJ_Thunder_Distant_01_EQ.flac"] + THUNDER[:2]
QUAKE = [S + "2018/Earthquake 3 - Big.flac", S + "2024/Bluezone_BC0292_alien_tripod_debris_rock_collapse_earthquake_rumble_large_005.flac",
         S + "2017/GHOSTS Tremor Disturbed Aura.LR.flac"]
WINGS = ["soundbible/rat_bat_swarm/626-Wings-Flapping.wav", "soundbible/rat_bat_swarm/627-Flapping-Wings.wav",
         "soundbible/rat_bat_swarm/628-Flapping-Wings-3.wav"]
TOLL = [S26 + "Ivo Vicic - Church Bells/04 Church Bells, Near Distance, In Church Tower-3 Different Bell 02.wav",
        B + "bells_gongs/bell-1-o-clock-s3446.flac", B + "bells_gongs/1-church-bell-s0830.wav"]
WOLF_FIGHT = [S + "2020/155 Wolves_fight_autumn.flac"] + WOLVES
D_WOLF_NIGHT = S + "2018/WINTER Forest night dark moon with distant wolves howls, North Laurentian Woods, Canada_LOOP.LR.flac"
D_WEREWOLF = S + "2020/Werewolf Background Atmosphere_Loop.flac"
D_DOOM = S + "2015/amb_doomdrones_statiq_01.flac"
D_DOOM2 = S + "2015/amb_doomdrones_stream_09.flac"
D_DOOM3 = S + "2015/amb_doomdrones_mood_repeater_04.flac"
D_BOOMS = S + "2023/AMBDsgn_Underwater Echoes & Booms, Ominous, Ringing_344 Audio_Geophonic Design.flac"
D_FLUTTER = S + "2015/Drone Fluttering Madness.flac"
D_SANCTUARY = S + "2023/Dark Ambience Drone Sanctuary Of Death.flac"
D_STORM = S + "2015/Thunderstorm_Distant_Fienup_001.flac"
D_MONKS = S + "2019/monks on mars.flac"

GOTHIC = {  # palette -> (room (rt60, damp, wet), extra layers)
    "swamp": ((1.4, .35, .14), [bed(-11, D_DOOM3), fly(-6, 14, 30, WINGS + CROWS, speed=18), spot(-11, 30, 70, WHISPERS, near=25, far=50)]),
    "forest_dark": ((1.6, .35, .16), [bed(-6, D_WOLF_NIGHT), bed(-11, D_WEREWOLF), fly(-6, 12, 26, WINGS, speed=16),
                                       spot(-9, 40, 90, WOLF_FIGHT, near=50, far=90, max_s=12), spot(-11, 30, 70, WHISPERS, near=20, far=45)]),
    "forest_day": ((1.1, .45, .12), [fly(-7, 10, 22, WINGS, speed=14)]),
    "spider_wood": ((1.8, .30, .18), [bed(-9, D_FLUTTER), fly(-5, 5, 12, BUGS + INSECTS, speed=12, near=2, far=14),
                                       spot(-11, 25, 60, WHISPERS, near=10, far=30)]),
    "cave": ((4.5, .30, .34), [bed(-13, D_DOOM2), fly(-5, 16, 36, BATS, speed=24, near=3, far=30), spot(-8, 45, 100, QUAKE, near=40, far=90, max_s=12)]),
    "dungeon": ((3.2, .32, .30), [bed(-13, D_BOOMS), spot(-7, 20, 45, WHISPERS, near=3, far=12), fly(-8, 25, 55, GHOST_PASS, speed=20, near=3, far=25),
                                   spot(-9, 50, 110, QUAKE, near=40, far=90, max_s=12)]),
    "castle_hall": ((3.8, .38, .30), [bed(-12, D_DOOM), spot(-9, 25, 55, WHISPERS, near=4, far=16), fly(-8, 30, 60, GHOST_PASS, speed=22, near=3, far=30)]),
    "castle_yard": ((2.2, .40, .20), [bed(-7, D_WOLF_NIGHT), spot(-6, 35, 80, TOLL, near=60, far=110, max_s=14), fly(-6, 12, 26, WINGS, speed=16),
                                       fly(-9, 35, 75, GHOST_PASS, speed=22, near=4, far=30)]),
    "rampart_storm": ((1.2, .50, .12), [bed(-6, D_STORM), spot(-4, 15, 35, FAR_THUNDER, near=90, far=150, max_s=12), fly(-6, 6, 14, GUSTS, speed=40, near=3, far=30)]),
    "cliffs": ((1.5, .55, .12), [fly(-7, 8, 18, GUSTS, speed=35, near=3, far=30), fly(-8, 14, 30, WINGS, speed=18), spot(-9, 40, 90, FAR_THUNDER, near=100, far=160, max_s=12)]),
    "high_wind": ((0.8, .60, .08), [fly(-5, 5, 12, GUSTS, speed=45, near=3, far=35), spot(-7, 25, 60, FAR_THUNDER, near=100, far=160, max_s=12)]),
    "lava_cave": ((3.5, .25, .28), [bed(-12, D_DOOM), spot(-6, 30, 70, QUAKE, near=40, far=90, max_s=12), fly(-9, 30, 60, GHOST_PASS, speed=24, near=4, far=30)]),
    "desert": ((0.8, .60, .08), [fly(-6, 7, 16, GUSTS, speed=35, near=3, far=30), spot(-11, 40, 90, WHISPERS, near=25, far=50)]),
    "desert_city": ((1.8, .50, .16), [bed(-11, D_DOOM3), fly(-7, 8, 18, GUSTS, speed=30), fly(-10, 35, 75, GHOST_PASS, speed=20, near=4, far=30)]),
    "tomb": ((4.0, .30, .32), [bed(-13, D_BOOMS), spot(-7, 18, 40, WHISPERS, near=3, far=12), fly(-8, 25, 55, GHOST_PASS, speed=20, near=3, far=25)]),
    "ice_out": ((1.4, .60, .14), [fly(-5, 6, 14, GUSTS, speed=40, near=3, far=30), spot(-9, 40, 90, WOLF_FIGHT, near=50, far=90, max_s=12)]),
    "ice_docks": ((1.2, .55, .12), [fly(-6, 8, 18, GUSTS, speed=35), spot(-9, 45, 100, TOLL, near=60, far=110, max_s=14)]),
    "ice_mine": ((3.6, .45, .30), [bed(-13, D_DOOM2), spot(-7, 40, 90, QUAKE, near=40, far=90, max_s=12)]),
    "ice_cave": ((4.8, .55, .34), [bed(-14, D_BOOMS), spot(-7, 40, 90, QUAKE, near=40, far=90, max_s=12), fly(-9, 30, 60, GUSTS, speed=30, near=3, far=25)]),
    "waterfall_cave": ((4.0, .40, .30), [fly(-6, 16, 36, BATS, speed=24, near=3, far=30)]),
    "cathedral": ((6.0, .36, .38), [bed(-10, D_SANCTUARY), bed(-12, D_MONKS), spot(-4, 30, 70, TOLL, near=40, far=80, max_s=14),
                                     spot(-8, 20, 45, WHISPERS, near=4, far=18), fly(-8, 30, 60, GHOST_PASS, speed=18, near=4, far=35)]),
    "hell": ((3.0, .28, .30), [bed(-9, D_DOOM), spot(-5, 25, 55, QUAKE, near=40, far=90, max_s=12), fly(-6, 14, 30, GHOST_PASS, speed=30, near=3, far=30),
                               spot(-8, 15, 35, WHISPERS, near=4, far=15)]),
    "town": ((1.6, .45, .15), [spot(-6, 50, 110, TOLL, near=60, far=110, max_s=14), fly(-7, 12, 26, WINGS, speed=16)]),
    "graveyard": ((1.8, .40, .18), [bed(-5, D_WOLF_NIGHT), spot(-5, 35, 75, TOLL, near=50, far=100, max_s=14), spot(-7, 18, 40, WHISPERS, near=3, far=14),
                                     fly(-6, 20, 45, GHOST_PASS, speed=18, near=3, far=30), fly(-7, 14, 30, WINGS, speed=16)]),
    "sewer": ((3.4, .35, .32), [bed(-14, D_BOOMS), spot(-8, 25, 55, WHISPERS, near=3, far=12)]),
    "battle": ((1.6, .45, .14), [bed(-7, D_STORM), spot(-5, 18, 40, FAR_THUNDER, near=90, far=150, max_s=12), fly(-6, 10, 24, WINGS + CROWS, speed=18)]),
    "war_tent": ((1.4, .40, .16), [bed(-10, D_DOOM3), spot(-7, 25, 55, FAR_THUNDER, near=90, far=150, max_s=12)]),
    "carnival": ((2.6, .40, .24), [bed(-11, D_FLUTTER), fly(-7, 20, 45, GHOST_PASS, speed=20, pitch=.2), spot(-9, 25, 55, WHISPERS, near=5, far=20, pitch=.15)]),
    "dream_void": ((5.5, .40, .36), [bed(-10, D_MONKS), fly(-7, 18, 40, GHOST_PASS, speed=18, pitch=.2), spot(-9, 25, 55, WHISPERS, near=5, far=25, pitch=.2)]),
    "sky": ((1.0, .60, .10), [fly(-5, 6, 14, GUSTS, speed=45, near=3, far=35), spot(-6, 25, 55, FAR_THUNDER, near=100, far=160, max_s=12)]),
    "office": ((0.9, .50, .10), [spot(-11, 45, 100, WHISPERS, near=4, far=14)]),
    "space": ((6.0, .45, .35), [bed(-12, D_DOOM2), fly(-7, 14, 30, GHOST_PASS, speed=26, pitch=.25)]),
    "airship": ((1.0, .55, .10), [fly(-5, 6, 14, GUSTS, speed=40, near=3, far=30), spot(-5, 25, 55, FAR_THUNDER, near=100, far=160, max_s=12),
                                   bed(-8, D_STORM)]),
    "harbour": ((1.4, .50, .12), [fly(-7, 10, 22, WINGS, speed=16), spot(-9, 50, 110, TOLL, near=60, far=110, max_s=14)]),
    "trench": ((1.3, .50, .12), [bed(-8, D_STORM), fly(-6, 8, 18, GUSTS, speed=35), fly(-7, 14, 30, WINGS + CROWS, speed=18)]),
    "secret": ((3.5, .35, .30), [bed(-12, D_DOOM), spot(-8, 20, 45, WHISPERS, near=4, far=16), fly(-8, 25, 50, GHOST_PASS, speed=22)]),
}
for _name, (_room, _extra) in GOTHIC.items():
    P[_name] = P[_name] + _extra + [verb(*_room)]

# ---- levels: id -> (name, palette, target RMS dBFS, extra layers) ---------------------------------------------------
# Targets: the louder realms (hell, battle, storms, lava) sit hotter; halls and tombs quieter so their spots carry.
LEVELS = {
    0x100: ("Castle A1 - courtyard", "castle_yard", -24, []),
    0x101: ("Castle A6 - keep at night", "castle_yard", -24, []),
    0x102: ("Castle A2 - tiled halls", "castle_hall", -25, []),
    0x103: ("Castle A3 - dungeon", "dungeon", -24, []),
    0x104: ("Castle A4 - damp vaults", "dungeon", -24, [bed(-6, S + "2017/FRST - Cave River 1.flac")]),
    0x105: ("Castle A5 - storm ramparts", "rampart_storm", -22, []),
    0x200: ("Mountain B1 - green cliffs", "cliffs", -24, []),
    0x201: ("Mountain B2 - canyon cliffs", "cliffs", -24, []),
    0x202: ("Mountain B3 - above the clouds", "high_wind", -23, []),
    0x203: ("Mountain B4 - lost cave", "cave", -24, []),
    0x204: ("Mountain B5 - lava cavern", "lava_cave", -22, []),
    0x205: ("Mountain B6 - dragon lair", "lava_cave", -22, [spot(-4, 16, 34, BEAST, near=40, far=80)]),
    0x300: ("Desert C1 - canal city", "desert_city", -24, [spot(-7, 10, 24, GHOSTS + CREAKS, near=20, far=50)]),
    0x301: ("Desert C2 - pyramid steps", "desert", -23, [spot(-8, 14, 30, GHOSTS, near=25, far=60)]),
    0x302: ("Desert C3 - pyramid", "desert", -23, []),
    0x303: ("Desert C4 - canyon", "desert", -23, [bed(-8, S + "2017/Desert canyon quiet, light birds and wind, large reverb_160821_006.flac")]),
    0x304: ("Desert C5 - statue arena", "desert", -23, [bed(-5, S + "2015/Drone Airy Cavern.flac")]),
    0x400: ("Forest D1 - swamp village", "swamp", -22, []),
    0x401: ("Forest D2 - root wood", "forest_dark", -23, []),
    0x402: ("Forest D3 - great tree", "forest_day", -23, [spot(-6, 9, 22, OWLS)]),
    0x403: ("Forest D4 - misty swamp", "swamp", -22, [bed(-7, S + "2016/0457 - amazon jungle night.flac")]),
    0x404: ("Forest D5 - spider canopy", "spider_wood", -23, []),
    0x500: ("Temple E1 - cathedral", "cathedral", -25, []),
    0x501: ("Temple E2 - sanctum", "cathedral", -24, [bed(-6, S + "2023/Dark Ambience Drone Sanctuary Of Death.flac")]),
    0x600: ("Hell F1 - underworld", "hell", -21, []),
    0x601: ("Hell F2 - Skorne's lair", "hell", -21, []),
    0x700: ("Town G1 - town", "town", -24, []),
    0x701: ("Town G2 - riverside", "town", -24, [bed(-4, OGA + "Water_Enviroments_Mountain_Stream.mp3")]),
    0x702: ("Town G3 - walled yard", "town", -24, [spot(-7, 12, 26, OWLS)]),
    0x703: ("Town G4 - sewers", "sewer", -24, []),
    0x704: ("Town G5 - graveyard", "graveyard", -23, []),
    0x800: ("Battlefield H1 - siege", "battle", -21, []),
    0x801: ("Battlefield H2 - ridge", "battle", -21, []),
    0x802: ("Battlefield H3 - war hall", "war_tent", -23, []),
    0x803: ("Battlefield H4 - siege platform", "battle", -21, [bed(-5, S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac")]),
    0x900: ("Ice I1 - frozen docks", "ice_docks", -23, []),
    0x901: ("Ice I2 - frozen camp", "ice_out", -22, []),
    0x902: ("Ice I3 - crystal mine", "ice_mine", -24, []),
    0x903: ("Ice I4 - frozen falls", "waterfall_cave", -23, []),
    0x904: ("Ice I5 - yeti cavern", "ice_cave", -23, []),
    0xA00: ("Dream J1 - carnival", "carnival", -24, []),
    0xA01: ("Dream J2 - carnival", "carnival", -24, []),
    0xA02: ("Dream J3 - toy rooms", "carnival", -25, []),
    0xA03: ("Dream J4 - floating castle", "dream_void", -24, []),
    0xA04: ("Dream J6 - carnival", "carnival", -24, []),
    0xA05: ("Dream J5 - starfield", "dream_void", -24, []),
    0xB00: ("Sky K1 - beacon isle", "sky", -23, []),
    0xB01: ("Sky K2", "sky", -23, []),
    0xB02: ("Sky K3", "sky", -23, []),
    0xB03: ("Sky K4 - airship fleet", "airship", -23, []),
    0xB04: ("Sky K5 - slime arena", "sky", -23, [spot(-3, 3, 8, BUBBLES, near=6, far=25), bed(-6, "opengameart/40-cc0-water-splash-slime-sfx/loop_bubbles_02.ogg")]),
}
LEVELS[0xC00] = ("Secret S1 - Midway office", "office", -26, [])
LEVELS[0xC01] = ("Secret S2 - mushroom garden", "dream_void", -24, [spot(-5, 4, 10, BIRDS, pitch=.25), spot(-7, 6, 14, BUGS, near=3, far=12, pitch=.2)])
LEVELS[0xC02] = ("Secret S3 - space platforms", "space", -24, [])
LEVELS[0xC05] = ("Secret S6 - boardwalk", "harbour", -24, [spot(-6, 10, 24, CROWS)])
LEVELS[0xC04] = ("Secret S5 - trench maze", "trench", -24, [])
for _i in range(9):
    LEVELS.setdefault(0xC00 + _i, (f"Secret S{_i + 1}", "secret", -24, []))

# Under the music a steady bed matters more than per-realm drama: the designed targets above keep their order but
# their spread is halved around -23.5 (hell -21 -> -22.25, the office -26 -> -24.75).
LEVELS = {k: (n, p, round(-23.5 + (t + 23.5) * .5, 2), e) for k, (n, p, t, e) in LEVELS.items()}

# Realm fallbacks (a level id the table above does not name): realm -> palette.
REALMS = {1: "castle_yard", 2: "cliffs", 3: "desert", 4: "forest_dark", 5: "cathedral", 6: "hell", 7: "town",
          8: "battle", 9: "ice_out", 10: "carnival", 11: "sky", 12: "secret"}
DEFAULT = "secret"
