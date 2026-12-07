"""Source list for the curated footstep set (slice_steps.py). Paths are globs under third_party/audio_library/sfx/.

class  : output folder (surface, or a locomotion/gear layer class)
weight : heavy (boots, armour, stomps) | light (shoes) | soft (bare feet, slippers, sneakers, crouch) | auto
take   : most one-shots kept per source file; gap/prom/max/...: slicer settings (see cut_steps)
Licences come from the source manifests (common.licence_for); SoundJay and Mixkit are never used.
"""

SA = "sonniss_archive/footsteps/"
OGA = "opengameart/"
BSB = "bigsoundbank/"

# Surface classes the engine knows (FloorMat in runtime/sound_engine.cpp, same order as kMatSuffix) and the
# locomotion / gear layer classes. cap = most files kept per class, z = outlier limit (robust z-score).
SURFACES = ["stone", "wood", "metal", "water", "snow", "sand", "grass", "ice", "mud", "gravel", "carpet"]
CLASSES = {s: {"cap": 48, "z": 3.0} for s in SURFACES}
CLASSES["water"]["z"] = 4.0  # two kinds of recording (puddle splash, wading shoe): keep both
CLASSES.update({
    "gear_armour": {"cap": 24, "z": 3.5},
    "gear_leather": {"cap": 24, "z": 3.5},
    "giant": {"cap": 20, "z": 3.5},
    "skitter": {"cap": 16, "z": 3.5},
    "paw": {"cap": 16, "z": 3.5},
    "bone": {"cap": 14, "z": 3.5},
})

GIANT = {"pitch": (11, 18), "thump": True, "lowpass": 2400}   # 0.61x speed, own 52 Hz sub thump, dark
SKITTER = {"pitch": (5, 4)}                                    # 1.25x speed: small chitinous claws

SOURCES = [
    # ---- stone (flagstones, concrete, tiles) ----
    {"class": "stone", "glob": SA + "2017/Tovusound*/015_*Asphalt_Boot*.flac", "weight": "heavy", "take": 16},
    {"class": "stone", "glob": OGA + "metal-footsteps-on-concrete/metal_steps_*.wav", "weight": "heavy", "take": 1},
    {"class": "stone", "glob": SA + "2016/Levan*Soldier*/FS Concrete*.flac", "weight": "light", "take": 4},
    {"class": "stone", "glob": BSB + "footsteps_more/fast-steps-on-concrete-*", "weight": "light", "take": 8},
    {"class": "stone", "glob": BSB + "footsteps_more/footsteps-shoe-on-concrete-*", "weight": "light", "take": 6},
    {"class": "stone", "glob": BSB + "footsteps_stone/*", "weight": "light", "take": 6},
    {"class": "stone", "glob": "kenney/impact-sounds/Audio/footstep_concrete_*.ogg", "weight": "light", "take": 1},
    {"class": "stone", "glob": OGA + "fantozzis-footsteps-grasssand-stone/Fantozzi-footsteps/flac/Fantozzi-Stone*.flac", "weight": "soft", "take": 1},
    {"class": "stone", "glob": BSB + "footsteps_more/steps-slipper-on-tiling-*", "weight": "soft", "take": 8},
    {"class": "stone", "glob": OGA + "different-steps-on-wood-stone-leaves-gravel-and-mud/stone01.ogg", "weight": "light", "take": 4},
    # ---- wood (planks, decks, floors) ----
    {"class": "wood", "glob": BSB + "footsteps_wood/footsteps-wood-1845-*", "weight": "heavy", "take": 8},
    {"class": "wood", "glob": BSB + "footsteps_more/man-footsteps-on-the-wooden-floor-*", "weight": "heavy", "take": 8},
    {"class": "wood", "glob": BSB + "footsteps_wood/footsteps-wood-15*", "weight": "light", "take": 5},
    {"class": "wood", "glob": BSB + "footsteps_wood/footsteps-wood-32*", "weight": "light", "take": 5},
    {"class": "wood", "glob": BSB + "footsteps_more/steps-on-a-wooden-floor-2-*", "weight": "light", "take": 6},
    {"class": "wood", "glob": BSB + "footsteps_more/footsteps-shoe-on-parquet-*", "weight": "light", "take": 6},
    {"class": "wood", "glob": SA + "2018/The Sound Pack Tree*/1879*Wooden*.flac", "weight": "light", "take": 8},
    {"class": "wood", "glob": SA + "2023/RYK*/wooden floor*.flac", "weight": "light", "take": 4},
    {"class": "wood", "glob": "kenney/impact-sounds/Audio/footstep_wood_*.ogg", "weight": "light", "take": 1},
    {"class": "wood", "glob": OGA + "different-steps-on-wood-stone-leaves-gravel-and-mud/wood0*.ogg", "weight": "light", "take": 3},
    {"class": "wood", "glob": SA + "2016/Levan*Civilian*/FS Wood*.flac", "weight": "soft", "take": 4},
    {"class": "wood", "glob": BSB + "footsteps_more/footsteps-barefoot-on-wooden-stairs-*", "weight": "soft", "take": 8},
    # ---- metal (plate, grate, stairs) ----
    {"class": "metal", "glob": SA + "2016/Levan*Soldier*/FS Metal*.flac", "weight": "heavy", "take": 4},
    {"class": "metal", "glob": SA + "2017/Tovusound*/237_*Metal_Boot*.flac", "weight": "heavy", "take": 14},
    {"class": "metal", "glob": SA + "2019/Studio 23*/*Metal_Boots*.flac", "weight": "heavy", "take": 10},
    {"class": "metal", "glob": SA + "2018/The Sound Pack Tree*/1845*Metal*.flac", "weight": "light", "take": 10},
    {"class": "metal", "glob": SA + "2015/Timothy*/*Walk*.flac", "weight": "soft", "take": 1},
    {"class": "metal", "glob": SA + "2015/Timothy*/*Run*.flac", "weight": "soft", "take": 1},
    # ---- water (puddles, shallow water) ----
    {"class": "water", "glob": SA + "2020/Wav Junction*/0014_*puddle*.flac", "weight": "auto", "take": 24, "max": 0.75, "decay": 38, "gap": 0.3, "dbl": 6.0, "tail": 18},
    {"class": "water", "glob": BSB + "footsteps_more/shoes-in-the-water-*", "weight": "auto", "take": 16, "max": 0.8, "decay": 38, "gap": 0.3, "dbl": 6.0, "tail": 18},
    {"class": "water", "glob": OGA + "12-player-movement-sfx/14_Step_water_02.wav", "weight": "light", "take": 2, "max": 0.75},
    {"class": "water", "glob": OGA + "40-cc0-water-splash-slime-sfx/splash_[01][0-9].ogg", "weight": "auto", "take": 1, "max": 0.6, "decay": 38, "dbl": 6.0, "tail": 18},
    {"class": "water", "glob": OGA + "6-short-water-splashes/*/water_splash-0[25].flac", "weight": "soft", "take": 1, "max": 0.6, "decay": 38, "dbl": 6.0, "tail": 18},
    # ---- snow ----
    {"class": "snow", "glob": SA + "2018/Alexander Fokshtein*/Snow Footstep Light Slow.flac", "weight": "soft", "take": 8, "max": 0.7},
    {"class": "snow", "glob": SA + "2020/Bluezone*/*walk_deep*.flac", "weight": "heavy", "take": 6, "max": 0.7},
    {"class": "snow", "glob": SA + "2020/Bluezone*/*walk_0*.flac", "weight": "light", "take": 6, "max": 0.7},
    {"class": "snow", "glob": SA + "2020/Bluezone*/*walk_light*.flac", "weight": "soft", "take": 6, "max": 0.7},
    {"class": "snow", "glob": SA + "2020/Bluezone*/*run_*.flac", "weight": "light", "take": 6, "max": 0.6},
    {"class": "snow", "glob": SA + "2018/Soundrangers*/footstep_multiple_snow_boot*.flac", "weight": "heavy", "take": 10, "max": 0.6},
    {"class": "snow", "glob": SA + "2019/Studio 23*/*Snow_Singles*.flac", "weight": "light", "take": 10, "max": 0.7},
    {"class": "snow", "glob": SA + "2020/Wav Junction*/0002_*Snow*.flac", "weight": "light", "take": 8, "max": 0.7},
    {"class": "snow", "glob": SA + "2016/Pole Position*/snow_foley_walking*.flac", "weight": "heavy", "take": 8, "max": 0.7},
    {"class": "snow", "glob": SA + "2023/RYK*/snow*.flac", "weight": "light", "take": 2, "max": 0.7},
    {"class": "snow", "glob": BSB + "footsteps_snow/*", "weight": "auto", "take": 6, "max": 0.7},
    {"class": "snow", "glob": BSB + "footsteps_more/on-snow-*", "weight": "auto", "take": 6, "max": 0.7},
    {"class": "snow", "glob": OGA + "9-wet-snow-steps/*/*.flac", "weight": "soft", "take": 1, "max": 0.7},
    {"class": "snow", "glob": OGA + "4-dry-snow-steps/*/*.flac", "weight": "light", "take": 1, "max": 0.7},
    {"class": "snow", "glob": "kenney/impact-sounds/Audio/footstep_snow_*.ogg", "weight": "light", "take": 1},
    # ---- ice (hard packed, icy crunch) ----
    {"class": "ice", "glob": SA + "2018/Alexander Fokshtein*/Ice Footsteps Hard Packed.flac", "weight": "heavy", "take": 14},
    {"class": "ice", "glob": SA + "2018/Gamemaster*/footstep_ice_crunchy*.flac", "weight": "light", "take": 2},
    {"class": "ice", "glob": SA + "2019/Soundopolis*/Footsteps_Icy*.flac", "weight": "light", "take": 2},
    {"class": "ice", "glob": OGA + "42-snow-and-gravel-footsteps/*/*gravel_and_ice_*.flac", "weight": "auto", "take": 1},
    {"class": "ice", "glob": BSB + "footsteps_more/steps-in-the-frozen-grass-*", "weight": "soft", "take": 8},
    # ---- sand / dirt ----
    {"class": "sand", "glob": OGA + "fantozzis-footsteps-grasssand-stone/Fantozzi-footsteps/flac/Fantozzi-Sand*.flac", "weight": "light", "take": 1},
    {"class": "sand", "glob": SA + "2016/Levan*Civilian*/FS Ground*.flac", "weight": "light", "take": 4},
    {"class": "sand", "glob": SA + "2019/PMSFX*/PM_SDNG_Single*.flac", "weight": "heavy", "take": 2},
    {"class": "sand", "glob": SA + "2019/PMSFX*/PM_SDNG_Stereo_Walk*.flac", "weight": "auto", "take": 24},
    # ---- gravel / rubble / ash rock ----
    {"class": "gravel", "glob": BSB + "footsteps_gravel/*", "weight": "auto", "take": 8},
    {"class": "gravel", "glob": BSB + "footsteps_more/step-on-gravel-*", "weight": "auto", "take": 4},
    {"class": "gravel", "glob": BSB + "footsteps_more/steps-on-gravels-*", "weight": "auto", "take": 8},
    {"class": "gravel", "glob": BSB + "footsteps_more/feet-on-pebbles-*", "weight": "soft", "take": 8},
    {"class": "gravel", "glob": SA + "2019/Studio 23*/*Gravel_Loafers*.flac", "weight": "light", "take": 12},
    {"class": "gravel", "glob": SA + "2017/Tovusound*/289_*Rocks*.flac", "weight": "heavy", "take": 3},
    {"class": "gravel", "glob": OGA + "42-snow-and-gravel-footsteps/*/*snow_covered_gravel_[0-9]*.flac", "weight": "auto", "take": 1},
    {"class": "gravel", "glob": OGA + "different-steps-on-wood-stone-leaves-gravel-and-mud/gravel.ogg", "weight": "light", "take": 4},
    # ---- grass / leaves / forest floor ----
    {"class": "grass", "glob": BSB + "footsteps_more/steps-in-the-grass-*", "weight": "auto", "take": 8},
    {"class": "grass", "glob": BSB + "footsteps_more/steps-in-the-*-grass-s*", "weight": "auto", "take": 6},
    {"class": "grass", "glob": BSB + "footsteps_more/running-in-the-tall-grass-*", "weight": "light", "take": 6},
    {"class": "grass", "glob": BSB + "footsteps_more/feet-in-leaves-*", "weight": "soft", "take": 6},
    {"class": "grass", "glob": BSB + "footsteps_leaves/*", "weight": "auto", "take": 6},
    {"class": "grass", "glob": BSB + "footsteps_wood/footsteps-wood-1301-*", "weight": "heavy", "take": 6},
    {"class": "grass", "glob": SA + "2017/Tovusound*/169_*Grass*.flac", "weight": "light", "take": 10},
    {"class": "grass", "glob": SA + "2018/Sounds Visual*/*.flac", "weight": "auto", "take": 10},
    {"class": "grass", "glob": SA + "2020/PMSFX*/PM_SDGS_*Meadow*.flac", "weight": "heavy", "take": 2},
    {"class": "grass", "glob": SA + "2023/RYK*/grass*.flac", "weight": "light", "take": 2},
    {"class": "grass", "glob": "kenney/impact-sounds/Audio/footstep_grass_*.ogg", "weight": "light", "take": 1},
    {"class": "grass", "glob": OGA + "different-steps-on-wood-stone-leaves-gravel-and-mud/leaves0*.ogg", "weight": "soft", "take": 3},
    # ---- mud / swamp ----
    {"class": "mud", "glob": OGA + "25-cc0-mud-sfx/mud_*.ogg", "weight": "auto", "take": 1, "max": 0.6, "decay": 36, "dbl": 7.0},
    {"class": "mud", "glob": BSB + "footsteps_more/steps-in-the-mud-*", "weight": "auto", "take": 14, "max": 0.7, "decay": 36, "dbl": 7.0},
    {"class": "mud", "glob": SA + "2020/Bluezone - Mountain*/*mud*.flac", "weight": "heavy", "take": 6, "max": 0.6, "decay": 36, "dbl": 7.0},
    {"class": "mud", "glob": SA + "2023/RYK*/mud*.flac", "weight": "light", "take": 4, "max": 0.6},
    {"class": "mud", "glob": OGA + "different-steps-on-wood-stone-leaves-gravel-and-mud/mud02.ogg", "weight": "light", "take": 4},
    # ---- carpet / rug (office, chapel runners) ----
    {"class": "carpet", "glob": "kenney/impact-sounds/Audio/footstep_carpet_*.ogg", "weight": "light", "take": 1},
    {"class": "carpet", "glob": SA + "2018/The Sound Pack Tree*/1806*Carpet*.flac", "weight": "soft", "take": 12},
    {"class": "carpet", "glob": BSB + "footsteps_more/feet-slipper-on-floor-*", "weight": "soft", "take": 6},
    # ---- gear layers (per step, under the footfall) ----
    {"class": "gear_armour", "glob": SA + "2017/Joshua Reinhardt*/PR ARMY GEAR*.flac", "weight": "heavy", "take": 12, "max": 0.45, "prom": 8},
    {"class": "gear_armour", "glob": SA + "2018/Gamemaster*/foley_soldier_gear*.flac", "weight": "heavy", "take": 4, "max": 0.45, "prom": 8},
    {"class": "gear_armour", "glob": SA + "2017/Double Trouble*/Chainmail*.flac", "weight": "heavy", "take": 3, "max": 0.45},
    {"class": "gear_armour", "glob": OGA + "footsteps-leather-cloth-armor/footsteps/step_metal*.ogg", "weight": "heavy", "take": 1, "max": 0.45},
    {"class": "gear_leather", "glob": SA + "2017/Joshua Reinhardt*/PR LEATHER BACKPACK*.flac", "weight": "light", "take": 12, "max": 0.4, "prom": 8},
    {"class": "gear_leather", "glob": SA + "2017/Double Trouble*/LeatherArmor*.flac", "weight": "light", "take": 4, "max": 0.4, "prom": 8},
    {"class": "gear_leather", "glob": OGA + "footsteps-leather-cloth-armor/footsteps/step_lth*.ogg", "weight": "light", "take": 1, "max": 0.4},
    {"class": "gear_leather", "glob": OGA + "footsteps-leather-cloth-armor/footsteps/step_cloth*.ogg", "weight": "soft", "take": 1, "max": 0.4},
    {"class": "gear_leather", "glob": "kenney/rpg-audio/Audio/cloth*.ogg", "weight": "soft", "take": 1, "max": 0.4},
    # ---- creature locomotion ----
    {"class": "giant", "glob": SA + "2017/Tovusound*/015_*Asphalt_Boot*.flac", "weight": "heavy", "take": 8, "derive": GIANT,
     "note": "sliced boot step, played at 0.61x speed, 52 Hz decaying sub thump added (own synthesis), 2.4 kHz low-pass"},
    {"class": "giant", "glob": BSB + "footsteps_wood/footsteps-wood-1845-*", "weight": "heavy", "take": 6, "derive": GIANT,
     "note": "sliced step, played at 0.61x speed, 52 Hz decaying sub thump added (own synthesis), 2.4 kHz low-pass"},
    {"class": "giant", "glob": SA + "2019/PMSFX*/PM_SDNG_Stereo_Walk*.flac", "weight": "heavy", "take": 6, "derive": GIANT,
     "note": "sliced step, played at 0.61x speed, 52 Hz decaying sub thump added (own synthesis), 2.4 kHz low-pass"},
    {"class": "skitter", "glob": SA + "2020/Joshua Reinhardt*/Tallons_*.flac", "weight": "light", "take": 16, "gap": 0.07, "max": 0.25, "derive": SKITTER,
     "note": "sliced talon footfall, played at 1.25x speed"},
    {"class": "paw", "glob": SA + "2020/Joshua Reinhardt*/Paw 1_*.flac", "weight": "soft", "take": 16, "gap": 0.1, "max": 0.3},
    {"class": "bone", "glob": OGA + "bones-rattle/*.ogg", "weight": "light", "take": 1, "max": 0.35, "snr": 18},
]
