"""Derived ambience clips (docs/audio/AMBIENCE.md): loop windows for beds and one-shot slices for spots.

    python -I tools/audio/ambience/cuts.py [--force]

The engine loops a bed clip from its first decoded second (a random file of the line is chosen on level entry and
loops alone; the last 2 s are crossfaded into the start). A recording that fades in, or carries a crow call, a voice or
a gust that repeats every loop, gives itself away. A WINDOW cut picks the steadiest stretch of a long recording whose
end matches its start (level and six-band spectrum) and writes LENGTH + 2 s (the crossfade), so the loop really is
LENGTH long. A SLICES cut finds the separate events (caws, hoots, cracks, creaks) in a long recording and writes each
as its own one-shot with a short fade, so a spot family has many takes instead of two.

Outputs go to third_party/audio_library/sfx/<source>/ambience_cuts/ (the source folder of the recording) with
MANIFEST.json there (derived_from, offsets, sha256, the source's licence). Deterministic: the same source gives the same
cuts. Files already present are kept unless --force.
"""
import hashlib
import json
import re
import pathlib
import subprocess
import sys

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
LIB = ROOT / "third_party/audio_library/sfx"
SR = 48000
XF = 2.0  # engine loop crossfade (s)

S = "sonniss_archive/"
B = "bigsoundbank/"
BSP = "bigsoundbank/ambience_spots/"
BAB = "bigsoundbank/ambience_beds/"


def W(src, name, length, count=1, avoid_events=True):
    return ("window", src, name, length, count, avoid_events)


def SL(src, name, n=8, thr=12.0, min_s=.25, max_s=6.0, merge=.35, tail=.45, mono=False):
    return ("slices", src, name, n, thr, min_s, max_s, merge, tail, mono)


# ---- the cuts -----------------------------------------------------------------------------------------------------
CUTS = [
    # beds: steady loop windows (seconds = loop length; two or three windows of a long take = alternatives per visit)
    W(S + "2015/Drone Airy Cavern.flac", "airy_cavern", 60, 2),
    W(S + "2015/Drone Rising Skys.flac", "rising_skys", 60, 2),
    W(S + "2015/Drone Fluttering Madness.flac", "fluttering_madness", 50, 1),
    W(S + "2019/monks on mars.flac", "monks_on_mars", 60, 2),
    W(S + "2019/Ethereal Breaths - Abstract w_Reverb.wav", "ethereal_breaths", 60, 1, avoid_events=False),
    W(S + "2015/EFX EXT GROUP Battle Steady Fighting 03 A.flac", "battle_steady", 45, 1),
    W(S + "2015/EFX EXT GROUP Unrest Murmur 01 A .flac", "unrest_murmur", 60, 1),
    W(S + "2015/EFX EXT GROUP Battle Movement Forrest 01 A.flac", "battle_movement_forest", 60, 1),
    W(S + "2017/hell ambiance 01.flac", "hell_ambiance", 55, 1),
    W(S + "2020/DRONE Hell Swarm.flac", "hell_swarm", 60, 1),
    W(S + "2023/Dark Ambience Pad High Screaming Swarm.flac", "screaming_swarm", 60, 2),
    W(S + "2018/Lava Lava Windy.flac", "lava_windy", 75, 2),
    W(S + "2018/Lava Lava Gets Close.flac", "lava_close", 75, 1),
    W(S + "2019/ETH Volcano medium activity magma erupting continuously degassing and rock falling.flac", "volcano_magma", 75, 2),
    W(S + "2018/GEY Geyser hot water lapping and splashing with light pressure steam and bubbles.flac", "geyser_bubbles", 45, 1),
    W(S + "2016/G4F SFX07-YNP-MUDPOT-Norris 2.flac", "mudpot", 75, 1),
    W(S + "2018/Burning_House_t2_Fire_high_intensity_with_sizzling_and_some_debris_RE50_1.flac", "fire_high", 75, 2),
    W(S + "2018/Burning_House_t4_Fire_low_intensity_with_crackling_MKH8060.flac", "fire_low", 75, 1),
    W(S + "2020/EFX SD Fire in Metal Stove 03.flac", "fire_stove", 60, 1),
    W(S + "2016/churches, service at Peter and Paul cathedral.flac", "cathedral_service", 75, 3),
    W(S + "2018/GS amb empty domed hall QUAD.flac", "domed_hall", 90, 2),
    W(S + "2023/Dark Ambience Drone Sanctuary Of Death.flac", "sanctuary_of_death", 75, 2),
    W(S + "2015/amb_doomdrones_statiq_01.flac", "doom_statiq", 38, 1),
    W(S + "2015/amb_doomdrones_stream_09.flac", "doom_stream", 58, 1),
    W(S + "2023/AMBDsgn_Underwater Echoes & Booms, Ominous, Ringing_344 Audio_Geophonic Design.flac", "ominous_booms", 70, 2, avoid_events=False),
    W(S + "2016/Drone_DungeonRumble_01.flac", "dungeon_rumble", 55, 1),
    W(S + "2020/INT Torture Chamber, Roomtone, Lights, Hum, Air.flac", "torture_roomtone", 75, 2),
    W(S + "2015/SFXW001_indoor_basement neutral sound.flac", "basement_roomtone", 75, 2),
    W(S + "2015/Batterie1_inside bunker 05.flac", "bunker_inside", 75, 2),
    W(S + "2017/ambient bunker water dripping wind stereo ORTF 8040.flac", "bunker_drips", 42, 1, avoid_events=False),
    W(S + "2018/Cavern Sound effect_Short - Loop.flac", "cavern", 80, 2),
    W(S + "2018/Underground atmosphere - Artificial Tunnel 3 - Loop.flac", "tunnel", 70, 2),
    W(S + "2019/ATMO EERIE Cave, Water Drips, Emptyness, Howling Interior Wind, Oppressive, LOOP.flac", "eerie_cave", 80, 1),
    W(S + "2019/Bolivia_Sorata_San_Pedro_Caves_Amb_Int_01_ST.flac", "sorata_cave", 52, 1),
    W(S + "2016/Malaysia, Exterior, Atmosphere, Cave in Niah, Waterfall, Bats, Swiftlets.flac", "niah_cave_bats", 65, 1, avoid_events=False),
    W(S + "2017/Ambience, Zinc Mine, Running Water Distant Cave Underground.flac", "zinc_mine", 80, 1),
    W(S + "2018/Coal Mine, Mine Shaft, Bottom Level, Room Tone, Tone, Hum.flac", "mine_shaft", 80, 2),
    W(S + "2015/Water_Drain_Sewer_Fienup_005.flac", "sewer_drain", 40, 1),
    W(S + "2023/DSGNDron_EMF_Designed_Drone_Ambience_Forbidden_Cave.flac", "forbidden_cave", 75, 2),
    W(S + "2017/Drone, Dark, Eerie_08.flac", "dark_eerie", 75, 1),
    W(S + "2020/Eerie Night Ambience.flac", "eerie_night", 90, 2),
    W(S + "2018/WINTER Forest night dark moon with distant wolves howls, North Laurentian Woods, Canada_LOOP.LR.flac", "winter_night_wolves", 75, 1, avoid_events=False),
    W(S + "2020/Werewolf Background Atmosphere_Loop.flac", "werewolf_atmos", 60, 1),
    W(S + "2015/Wind_Heavy_Fienup_001.flac", "wind_heavy", 75, 2),
    W(S + "2017/Wind,Ext,Breeze,Reeds,Rustle,Howl,Whip,Whistle.flac", "wind_reeds", 80, 2),
    W(S + "2017/Wind, Gusty Behind Rock Bird.flac", "wind_behind_rock", 75, 1),
    W(S + "2019/wind winter open space v2.flac", "wind_winter_open", 75, 2),
    W(S + "2017/SPDR - Venus - Evil, Harsh Winds, Extreme Weather.flac", "venus_winds", 70, 1),
    W(S + "2017/SPDR - Mercury - Solar Wind, Eruption, Pulsating.flac", "mercury_solar_wind", 70, 1),
    W(S + "2017/SPDR - Jupiter - Massive, Heavy Wind, Big.flac", "jupiter_wind", 70, 2),
    W(S + "2017/Galactic Wind.flac", "galactic_wind", 70, 1),
    W(S + "2023/Wind, Interior, Rooftop, Soft, Whoosh.flac", "wind_rooftop_int", 75, 2),
    W(S + "2015/Heavy Wind Thunder Rain_MB 01.flac", "storm_wind_rain", 80, 2, avoid_events=False),
    W(S + "2018/wind_harsh_mountain_02_30_loop.flac", "harsh_mountain", 29, 1),
    W(S + "2020/WEATHER WIND Mountain Slope, Strong, Inside Jacket Hood, Sustained Blustery, Gusty, Binaural, Patagonia, LOOP.flac", "patagonia_slope", 45, 1),
    W(S + "2017/Wind,Ext,Whoosh,Whistle,Howl,Ringing.flac", "wind_whistle_howl", 75, 2),
    W(S + "2020/WEATHER WIND Synth, Static Pitch, Evolutive, Low Medium, Howling, Whistling, Eerie.flac", "eerie_synth_wind", 70, 1),
    W(S + "2016/snow_ambience_wind_strong_08_gusty.flac", "snow_gusty", 50, 1),
    W(S + "2018/Wind Gusts 2016 Lookout Snow - Biggest Gusts Long.flac", "snow_big_gusts", 75, 2),
    W(S + "2019/07 Blizzard_Snow melting_wind_MS stereo.flac", "blizzard_melting", 75, 2),
    W(S + "2018/WINTER Forest windy whistling blizzard snow with raven bird croaking, North Laurentian Woods, Canada_LOOP.LR.flac", "winter_blizzard_forest", 75, 1),
    W(S + "2018/wind_desert_01_60_loop.flac", "desert_wind", 57, 1),
    W(S + "2019/Desert Soundscape - Wind - Loop.flac", "desert_soundscape", 75, 1),
    W(S + "2017/Desert canyon quiet, light birds and wind, large reverb_160821_006.flac", "desert_canyon", 75, 2),
    W(S + "2020/AMBIENCE Desert Soft Day.flac", "desert_soft_day", 55, 1),
    W(S + "2017/Forest cold wind in alitude the morning_120208_00.flac", "cold_altitude_wind", 80, 1),
    W(S + "2018/swamp_ambience_night_05_120_loop.flac", "swamp_night", 90, 1),
    W(S + "2017/TROPICAL Wetland swamp evening foaming frog dusk chorus.flac", "swamp_frog_chorus", 90, 1),
    W(S + "2017/TROPICAL Rainforest night sleep with soft sparse bird calls.flac", "rainforest_night", 70, 1),
    W(S + "2017/Rice field frogs and insects close, wide at night 376.flac", "rice_field_frogs", 80, 1),
    W(S + "2016/0457 - amazon jungle night.flac", "jungle_night", 80, 1),
    W(S + "2017/FRST - Amb Forest 2.flac", "forest_amb2", 80, 1),
    W(S + "2017/Forest  cicadas insects and birds at night_120113_01.flac", "forest_night_insects", 80, 1),
    W(S + "2017/Amb, Forest, Birds, Wind, Water, MS_01.flac", "forest_birds_water", 80, 1),
    W(S + "2020/Bluezone_BC0270_heaven_synth_atmosphere_004.flac", "heaven_synth", 45, 1),
    W(S + "2019/DD Watery Dreams.flac", "watery_dreams", 80, 2),
    W(S + "2023/Dream_Drone_09.flac", "dream_drone", 75, 1),
    W(S + "2020/Granular Abstract Ambient Atmosphere (2).flac", "granular_abstract", 55, 1),
    W(S + "2016/Whirlwind.flac", "dream_whirlwind", 75, 1),
    W(S + "2023/Enchanting_Bells_4.flac", "enchanting_bells", 60, 1, avoid_events=False),
    W(S + "2018/Space_Ambiences_03.flac", "space_amb3", 55, 1),
    W(S + "2019/PM_COSTAL_SPAIN_11 Marina, Docks, Floating Pier, Deck, Waves, Wind, Sail Flap, Flags, Creaks, Gr.flac", "marina_deck", 75, 1),
    W(S + "2017/DA 03 Dock Ambience_09_ Boat, Berth, Creak, Port_T09.flac", "dock_berth_creak", 47, 1, avoid_events=False),
    W(S + "2019/205300 - Crazy Harbor Seagulls - Loop.flac", "harbor_gulls", 70, 1, avoid_events=False),
    W(S + "2015/Country Night Front_MB 01.flac", "country_night", 67, 1),
    W(S + "2019/05 Crickets_owls_summer night.flac", "crickets_owls_night", 80, 2, avoid_events=False),
    W(S + "2019/43 Little owl_river_night_distant.flac", "owl_river_night", 78, 1, avoid_events=False),
    W(S + "2017/MEDIEVAL, Smithy - 24 - Bellows - Fire, oven accent.flac", "smithy_bellows", 70, 1),
    W(S + "2017/Village quiet chicken hen symphony early the morning_140306_01.flac", "village_hens", 75, 1, avoid_events=False),
    W(S + "2015/Thunderstorm_Distant_Fienup_001.flac", "distant_thunderstorm", 80, 2, avoid_events=False),
    W(S + "2017/GHOSTS Atmosphere Pishacha Turmoil.LR.flac", "pishacha_turmoil", 75, 1),
    W(S + "2020/AMBIENCE_THE_HAUNTING_LOOP_02.flac", "haunting_loop", 75, 1),
    W(S + "2016/Drone_Horror_Swirling Wind_01.flac", "horror_swirl", 56, 1),
    W(B + "ambience_beds/cave-2-s2136.flac", "bsb_cave2", 68, 1),
    W(B + "ambience_beds/cave-1-s2135.flac", "bsb_cave1", 68, 1),
    W(B + "wind/wind-from-inside-1-s1714.flac", "bsb_wind_inside1", 75, 1),
    W(B + "wind/wind-from-inside-2-s1715.flac", "bsb_wind_inside2", 75, 1),
    W(BAB + "wind-from-inside-3-s1716.flac", "bsb_wind_inside3", 75, 1),
    W(B + "wind/strong-wind-and-trees-1-s1450.flac", "bsb_wind_trees1", 75, 1),
    W(BAB + "strong-wind-and-trees-3-s1452.flac", "bsb_wind_trees3", 75, 2),
    W(BAB + "flag-in-the-wind-1-s1632.flac", "bsb_flag_wind", 75, 1, avoid_events=False),
    W(BAB + "strong-wind-3-s0153.flac", "bsb_strong_wind3", 75, 1),
    W(B + "wind/masts-whistling-1-s2443.flac", "bsb_masts1", 75, 1),
    W(BAB + "masts-whistling-2-s2444.flac", "bsb_masts2", 70, 1),
    W(BAB + "big-branching-fire-2-s0988.flac", "bsb_big_fire2", 70, 1),
    W(BAB + "fireplace-1-s0030.flac", "bsb_fireplace1", 58, 1),
    W(B + "torch_campfire_loop/fireplace-3-s2855.flac", "bsb_fireplace3", 75, 2),
    W(BAB + "frogs-1-s0997.flac", "bsb_frogs1", 75, 1, avoid_events=False),
    W(BAB + "frogs-2-s0998.flac", "bsb_frogs2", 75, 1, avoid_events=False),
    W(BAB + "froux-peat-bogs-s1349.flac", "bsb_peat_bogs", 80, 2),
    W(BAB + "nocturnal-insects-4-s1470.flac", "bsb_nocturnal_insects", 80, 1),
    W(BAB + "campaign-at-night-4-s1880.flac", "bsb_country_night", 80, 2),
    W(BAB + "forest-2-s1348.flac", "bsb_forest2", 80, 2),
    W(BAB + "forest-and-stream-2-s2714.flac", "bsb_forest_stream", 80, 1),
    W(BAB + "mountain-evening-1-s3203.flac", "bsb_mountain_evening", 80, 1),
    W(BAB + "mountain-stream-1-s2754.flac", "bsb_mountain_stream", 75, 1),
    W(BAB + "small-waterfall-2-s0219.flac", "bsb_small_waterfall", 44, 1),
    W(BAB + "cliff-1-s2570.flac", "bsb_sea_cliff", 80, 2),
    W(BAB + "small-fishing-port-1-s2571.flac", "bsb_fishing_port", 80, 1),
    W(BAB + "rope-3-s3419.flac", "bsb_rope_creak", 75, 1, avoid_events=False),
    W(BAB + "fermentation-airlock-1-s3560.flac", "bsb_airlock_bubbles", 70, 1, avoid_events=False),
    W(BAB + "wind-and-tree-squeaks-s1051.flac", "bsb_tree_squeaks", 75, 1, avoid_events=False),
    W(BAB + "evening-birds-s1859.flac", "bsb_evening_birds", 75, 1, avoid_events=False),
    W(BAB + "cicadas-s3002.flac", "bsb_cicadas", 46, 1),
    W("opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_Water_Enviroments_Waterfall.mp3", "oga_waterfall", 75, 1),
    W("opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_Weather_Winter_Wind.mp3", "oga_winter_wind", 75, 1),
    W("opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_Forest_Enviroments_Spooky_Forest.mp3", "oga_spooky_forest", 75, 1),
    W("opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_Weather_Mountain_Peak.mp3", "oga_mountain_peak", 75, 1),
    W("opengameart/ambience/jc-sounds-nature-ambient-pack-vol-1/AMB_Nature_Pack_Vol_1_Water_Enviroments_Mountain_Stream.mp3", "oga_mountain_stream", 75, 1),
    W("mixkit/ambience/terror-night-ambiance.wav", "mixkit_terror_night", 75, 1),
    W("mixkit/ambience/evil-storm-atmosphere.wav", "mixkit_evil_storm", 75, 1),
    W("mixkit/ambience/night-forest-with-insects.wav", "mixkit_night_forest", 75, 1),
    W("sonniss/2026/Sonic Bat - Stormy Night Ambience/SBsna_City Block Square Storm 003.wav", "stormy_night_square", 75, 1),
    W("sonniss/2026/Just Sound Effects - Highlands of Norway/WATRLap_Small Waves sloshing onto Rock Slabs at huge Glacial Lake _JSE_HoN_Quad.wav", "glacial_lake_lap", 75, 1, avoid_events=False),
    W("sonniss/2026/Just Sound Effects - Rocky Coast of Norway/WATRWave_Soft Waves Cliffs_JSE_RCoN_Stereo.wav", "norway_soft_waves", 80, 2),
    W("sonniss/2026/Alexander Kopeikin - Emotion and Magic/magic, drone, tension, spellbound, evanescence-002.wav", "spellbound_drone", 60, 1),
    W("sonniss/2026/344 Audio - Haunting Ambiences Vol. 5/FIRECrkl_Fire Crackling, Popping, Witch's Cauldron_344 Audio_Haunting Ambiences Vol 5.wav", "witch_cauldron", 75, 2),
    W("sonniss/2026/Cinematic Sound Design - Sci-Fi Drones/Roomtone Space Ship Interior Muted.wav", "ship_interior_muted", 70, 1),
    W("sonniss/2026/Alexander Kopeikin - 100 kHz Designed Ice/ice, movement, ice drift, ice field cracking up, initial, wide-001.wav", "ice_drift", 75, 1, avoid_events=False),
    W("wikimedia/chant_choir/Samuel_Corwin_-_09_-_Tibetan_Monks_Chanting_at_Gyuto_Branch_Monastery_House_No_422_McLeod_Ganj.ogg", "gyuto_monks", 75, 1),

    # spots: one-shot slices out of longer takes
    SL(B + "night_forest_ambience/crows-s0754.wav", "crow_caws", 10, thr=14),
    SL("opengameart/ghost/horror-sound-effects-library/Ambience_MurderofCrows_00.wav", "murder_of_crows", 6, thr=10, max_s=5),
    SL("opengameart/superpowers-assets-sound-effects/sound effects/western-fps-2d/raven-1.ogg", "raven_calls", 4, thr=12),
    SL("wikimedia/night_birds/Tawny_owl_calling_at_night_in_Tuntorp_Brastad_Sweden.ogg", "tawny_hoots", 12, thr=12, max_s=5),
    SL(BSP + "long-eared-owl-2-s0937.flac", "long_eared_owl", 6, thr=12),
    SL(BSP + "barn-owl-4-s2477.flac", "barn_owl_screech", 8, thr=12),
    SL(S + "2018/Owls 2017.03.20 - Owl Screeches.flac", "owl_screeches", 10, thr=12),
    SL("soundbible/wolf_howl_snarl/278-Many-Wolves-Howling.wav", "wolves_many", 4, thr=8, max_s=9, merge=1.0),
    SL("soundbible/wolf_howl_snarl/277-Medium-Pack-Of-Wolves-Howling.wav", "wolves_pack", 4, thr=8, max_s=9, merge=1.0),
    SL("wikimedia/wolf_howls/Wolf_howls.ogg", "wolf_howls", 5, thr=8, max_s=9, merge=1.0),
    SL(B + "rat_bat_swarm/cries-of-bats-s0458.flac", "bat_cries", 6, thr=10, max_s=4),
    SL("soundbible/rat_bat_swarm/238-Bats-Vocalizing.wav", "bat_chirps", 5, thr=10, max_s=4),
    SL(B + "rat_bat_swarm/rat-nibbling-s0185.wav", "rat_nibbles", 6, thr=10, max_s=3),
    SL(B + "rat_bat_swarm/mouse-screams-s0459.wav", "rat_squeaks", 6, thr=10, max_s=2.5),
    SL(B + "rat_bat_swarm/garden-dormouse-s1073.flac", "rodent_chitter", 6, thr=10, max_s=3),
    SL(BSP + "song-of-the-common-midwife-toad-1-s1053.flac", "midwife_toad", 6, thr=10, max_s=2),
    SL(BSP + "song-of-the-common-midwife-toad-3-s1665.flac", "midwife_toad_b", 6, thr=10, max_s=2),
    SL(BAB + "frogs-2-s0998.flac", "frog_croaks", 8, thr=10, max_s=3),
    SL(BSP + "small-chain-5-s0615.flac", "chain_rattles", 8, thr=12, max_s=4),
    SL(BSP + "rope-2-s3418.flac", "rope_creaks", 8, thr=10, max_s=4),
    SL(BSP + "whisper-1-s3255.flac", "whispers_a", 6, thr=10, max_s=4),
    SL(BSP + "whisper-2-s3256.flac", "whispers_b", 6, thr=10, max_s=4),
    SL(S + "2017/thin ice cracks crunchy 06.flac", "thin_ice_cracks", 8, thr=12, max_s=3),
    SL(S + "2017/thin ice creaks.flac", "thin_ice_creaks", 3, thr=10, max_s=4),
    SL(S + "2018/GEY Steam release hot with medium pressure and light muddy bubbles.flac", "steam_bubbles", 6, thr=8, max_s=5),
    SL(S + "2019/thunderstorm_summer_morning_distant_rumble_sparse_approaching_2.flac", "distant_rumbles", 8, thr=8, max_s=10, merge=1.5, tail=1.5),
    SL(S + "2015/EFX EXT GROUP Battle Cry 03 A.flac", "battle_cries", 4, thr=8, max_s=6, merge=.8),
    SL(S + "2015/EFX EXT GROUP Agony Scream 02 A.flac", "agony_screams", 4, thr=8, max_s=5, merge=.8),
    SL(S + "2016/GAF SFX03 - War Unit - Small Crowd Men, Orcs, Shout Intimidation, Short, Rythm, Repetition, Acceleration, Finish Long Bulk, Wou - ORTF.flac", "war_shouts", 5, thr=8, max_s=5, merge=.8),
    SL(BSP + "anvil-1-s3589.flac", "anvil_strikes", 6, thr=14, max_s=2.5),
    SL(BSP + "barking-dog-1-s0916.flac", "dog_barks", 8, thr=12, max_s=3, merge=.6),
    SL(S + "2017/metal, heavy creaks, shipwreck, ship scraping its broadside 02.flac", "hull_groans", 5, thr=8, max_s=7, merge=1.0, tail=1.0),
    SL(S + "2016/metal, heavy creaks, shipwreck, submarine deformation under pressure 07.flac", "metal_deform", 4, thr=8, max_s=7, merge=1.0, tail=1.0),
    SL("wikimedia/night_birds/American_Barn_Owl_Screech.flac", "barn_owl_screech_b", 3, thr=10),
    SL(B + "night_forest_ambience/long-eared-owl-1-s0936.flac", "long_eared_owl_b", 5, thr=12),
    SL(B + "night_forest_ambience/barn-owl-2-s1403.flac", "barn_owl_b", 5, thr=12),
    SL(S + "2020/155 Wolves_fight_autumn.flac", "wolves_fight", 4, thr=8, max_s=7, merge=1.0),
    SL(BAB + "cave-2-s2136.flac", "cave_drops", 8, thr=14, max_s=2.5),
    SL(B + "cave_ambience_drips/drops-of-water-3-s1386.flac", "water_drops", 8, thr=14, max_s=2),
    SL(B + "cave_ambience_drips/drops-of-water-4-s1387.flac", "water_drops_b", 8, thr=14, max_s=2),
    SL(BSP + "song-of-nocturnal-insect-2-s0425.flac", "insect_trills", 4, thr=8, max_s=4),
    SL(S + "2017/GHOSTS Atmosphere Pishacha Turmoil.LR.flac", "pishacha_moans", 6, thr=8, max_s=6, merge=1.0, tail=1.0),
    SL(S + "2019/205300 - Crazy Harbor Seagulls - Loop.flac", "gull_calls", 8, thr=10, max_s=3),
    SL(S + "2016/G4F SFX07-YNP-MUDPOT-Norris 2.flac", "mud_blurps", 8, thr=9, max_s=2.5),
    SL(S + "2018/Burning_House_t2_Fire_high_intensity_with_sizzling_and_some_debris_RE50_1.flac", "fire_pops", 8, thr=10, max_s=2.5),
    SL(S + "2015/EFX EXT GROUP Marching Puddle Mud 01.flac", "marching", 3, thr=6, max_s=6, merge=1.5, tail=.8),
    SL(S + "2018/Owls 2016 Owl Chirp + Flyby.flac", "owl_chirps", 4, thr=10, max_s=4),
    SL(BSP + "squeaky-wheelbarrow-1-s2516.flac", "cart_squeaks", 4, thr=8, max_s=4, merge=.8),
    SL(BSP + "delirious-laughter-13-s2103.flac", "laugh_bits", 3, thr=10, max_s=4),
]


def resolve(rel):
    """A library path as written, or the same stem with another extension (BigSoundBank serves older ids as Ogg only)."""
    if (LIB / rel).exists():
        return rel
    stem = rel.rsplit(".", 1)[0]
    for ext in (".flac", ".ogg", ".wav", ".mp3"):
        if (LIB / (stem + ext)).exists():
            return stem + ext
    return rel


def decode(path):
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-ac", "2", "-ar", str(SR), "-f", "f32le", "-"],
                       capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr.decode(errors="replace")[:300])
    return np.frombuffer(r.stdout, dtype=np.float32).reshape(-1, 2).copy()


def write(path, x, mono=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    y = x.mean(axis=1, keepdims=True) if mono else x
    pcm = (np.clip(y, -1, 1) * 32767).astype(np.int16)
    r = subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(SR), "-ac", str(pcm.shape[1]), "-i", "-",
                        "-c:a", "flac", "-compression_level", "8", str(path)], input=pcm.tobytes(), capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr.decode(errors="replace")[:300])


def frames(x, hop):
    m = x.mean(axis=1)
    n = len(m) // hop
    f = m[: n * hop].reshape(n, hop)
    lv = 10 * np.log10(np.maximum((f ** 2).mean(axis=1), 1e-12))
    spec = np.abs(np.fft.rfft(f * np.hanning(hop), axis=1)) ** 2
    fr = np.fft.rfftfreq(hop, 1 / SR)
    edges = [20, 150, 400, 1000, 2500, 6000, 16000]
    bands = np.stack([spec[:, (fr >= edges[i]) & (fr < edges[i + 1])].sum(axis=1) for i in range(6)], axis=1)
    return lv, np.log10(np.maximum(bands, 1e-14)) * 10


def windows(x, length, count, avoid_events, whole_ok=False):
    hop = SR // 4  # 250 ms
    lv, bands = frames(x, hop)
    total = len(lv)
    n = int((length + XF) * 4)
    xf = int(XF * 4)
    if total <= n + 2 and whole_ok:  # a recording made as a seamless loop may be used whole
        return [(0, len(x))]
    if n > total * .8:
        # Too little slack: a window nearly as long as the take always spans its fade-in or fade-out (a 10-30 dB dip
        # at every loop). Keep at least 20 % of the take free so the seam search has somewhere to go.
        n = max(int(total * .8), 4 * xf)
    med_all = np.median(lv)
    scores = []
    for i in range(0, total - n, 2):  # 0.5 s steps
        w = lv[i:i + n]
        med = np.median(w)
        stat = float(np.std(w))
        ev = float(np.clip(w - (med + 6), 0, None).sum()) / 4  # dB-seconds above median + 6
        head, tail = slice(i, i + xf), slice(i + n - xf, i + n)
        seam_l = abs(float(np.mean(lv[head]) - np.mean(lv[tail])))
        seam_s = float(np.mean(np.abs(bands[head].mean(axis=0) - bands[tail].mean(axis=0))))
        quiet = max(0.0, float(med_all - med) - 4)  # a fade or a quiet stretch
        s = stat + (ev * .25 if avoid_events else ev * .02) + seam_l * 1.5 + seam_s * .7 + quiet * 2
        scores.append((s, i))
    scores.sort()
    chosen = []
    for s, i in scores:
        if all(abs(i - j) >= n * .6 for _, j in chosen):
            chosen.append((s, i))
        if len(chosen) == count:
            break
    return [(i * hop, (i + n) * hop) for _, i in sorted(chosen, key=lambda t: t[1])]


def slices(x, n, thr, min_s, max_s, merge, tail):
    hop = SR // 50  # 20 ms
    m = np.abs(x).max(axis=1)
    k = len(m) // hop
    env = 20 * np.log10(np.maximum(m[: k * hop].reshape(k, hop).max(axis=1), 1e-6))
    floor = np.percentile(env, 20)
    on = np.flatnonzero(env > floor + thr)
    ev = []
    for i in on:  # runs of loud frames, joined across gaps shorter than MERGE
        if ev and i - ev[-1][1] <= int(merge * 50):
            ev[-1][1] = i + 1
        else:
            ev.append([i, i + 1])
    out = []
    for a, b in ev:
        a0 = a
        while a0 > 0 and env[a0 - 1] > floor + 4 and a - a0 < 15:
            a0 -= 1
        b0 = b
        while b0 < k - 1 and env[b0] > floor + 6 and (b0 - a0) < max_s * 50:
            b0 += 1
        b0 = min(k, b0 + int(tail * 50), a0 + int(max_s * 50))
        if (b - a) / 50 >= min_s * .5 and (b0 - a0) / 50 >= min_s:
            peak = float(env[a:b].max())
            out.append((peak - floor, max(0, a0 * hop - SR // 25), min(len(x), b0 * hop)))
    out.sort(key=lambda t: -t[0])
    picked = [(s, e) for _, s, e in out[:n]]
    if len(picked) < max(2, n // 2):
        # a continuous take (a howling pack, a swarm): no separate events, so take its loudest stretches as phrases
        w = int(max_s * .8 * 50)
        if k > w:
            c = np.convolve(10 ** (env / 10), np.ones(w), "valid")
            for i in np.argsort(-c):
                s, e = int(i) * hop, (int(i) + w) * hop
                if all(e <= a or s >= b for a, b in picked):
                    picked.append((s, e))
                if len(picked) >= n:
                    break
    return sorted(picked)


def fade(y, fin, fout):
    y = y.copy()
    a, b = int(fin * SR), int(fout * SR)
    if a:
        y[:a] *= np.linspace(0, 1, a)[:, None]
    if b and b < len(y):
        y[-b:] *= np.linspace(1, 0, b)[:, None] ** 2
    return y


def source_manifest_entry(rel):
    src = rel.split("/")[0]
    for mf in sorted((LIB / src).glob("MANIFEST*.json")):
        try:
            d = json.loads(mf.read_text(encoding="utf-8"))
        except Exception:  # noqa: BLE001
            continue
        for e in d if isinstance(d, list) else d.get("files", []):
            f = str(e.get("file", e.get("path", "")))
            if f.endswith(rel) or f.endswith(rel.split("/", 1)[-1]):
                return {k: e.get(k) for k in ("licence", "license", "licence_url", "attribution_text", "url", "title", "author") if e.get(k)}
    return {}


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    force = "--force" in sys.argv
    only = [a for a in sys.argv[1:] if not a.startswith("--")]
    manifests = {}
    for c in CUTS:
        kind, src, name = c[0], c[1], c[2]
        if only and name not in only:
            continue
        src = resolve(src)
        p = LIB / src
        source = src.split("/")[0]
        outdir = LIB / source / "ambience_cuts"
        mf = manifests.setdefault(source, {})
        if not mf:
            f = outdir / "MANIFEST.json"
            for e in (json.loads(f.read_text(encoding="utf-8")) if f.exists() else []):
                mf[e["file"]] = e
        if not p.exists():
            print("MISSING SOURCE", src)
            continue
        targets = []
        if kind == "window":
            count = c[4]
            names = [f"{name}_{k + 1}.flac" for k in range(count)] if count > 1 else [f"{name}.flac"]
            if not force and (outdir / names[0]).exists():
                continue
            x = decode(p)
            spans = windows(x, c[3], count, c[5], whole_ok=bool(re.search(r"loop", src, re.I)))
            for nm, (a, b) in zip(names, spans):
                y = x[a:b]
                targets.append((nm, fade(y, .01, .01), a / SR, (b - a) / SR, {"loop_seconds": round((b - a) / SR - XF, 2)}, False))
        else:
            _, _, _, n, thr, min_s, max_s, merge, tail, mono = c
            if not force and (outdir / f"{name}_01.flac").exists():
                continue
            x = decode(p)
            for k, (a, b) in enumerate(slices(x, n, thr, min_s, max_s, merge, tail)):
                y = x[a:b]
                pk = float(np.abs(y).max()) or 1.0
                y = y * (10 ** (-3 / 20) / pk)  # peak -3 dBFS: the takes of one family play alike; the spot gain sets the level
                targets.append((f"{name}_{k + 1:02d}.flac", fade(y, .008, min(.25, (b - a) / SR * .3)), a / SR, (b - a) / SR, {}, mono))
        for nm in names if kind == "window" else []:  # a re-cut that yields fewer windows leaves no stale entry
            stale = (outdir / nm).relative_to(ROOT).as_posix()
            if nm not in [tg[0] for tg in targets] and stale in mf:
                mf.pop(stale)
                (outdir / nm).unlink(missing_ok=True)
        meta = source_manifest_entry(src)
        for nm, y, off, dur, extra, mono in targets:
            out = outdir / nm
            write(out, y, mono)
            rel = out.relative_to(ROOT).as_posix()
            mf[rel] = dict({"file": rel, "kind": kind, "derived_from": "third_party/audio_library/sfx/" + src,
                            "offset_seconds": round(off, 3), "seconds": round(dur, 3), "bytes": out.stat().st_size,
                            "sha256": sha(out), "tool": "tools/audio/ambience/cuts.py"}, **extra, **meta)
            print("cut", rel, f"{off:.1f}+{dur:.1f}s", flush=True)
    for source, mf in manifests.items():
        for rel in [r for r in mf if not (ROOT / r).exists()]:  # entries of takes deleted by hand or by a re-cut
            print("pruned", rel)
            mf.pop(rel)
        if mf:
            f = LIB / source / "ambience_cuts" / "MANIFEST.json"
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(json.dumps(sorted(mf.values(), key=lambda e: e["file"]), indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
