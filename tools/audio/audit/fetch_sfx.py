r"""Fetch the one-shot sound effects that fill the sound design gaps found by the audit (docs/audio/SOUND_AUDIT.md).

    python -I tools/audio/audit/fetch_sfx.py [--list DIR_WITH_fYEAR.json] [--dry]

Sources: BigSoundBank (CC0, the BSB table) and the archive.org mirrors of the Sonniss GDC Game Audio Bundles (normalized FLAC), the same licence as the
ambience beds already used (royalty-free, commercial use in games, no attribution; never redistributed as loose files
or as a sound library: only packed into the game's sound pack). Files land in
third_party/audio_library/sfx/sonniss_archive/sfx_design/<category>/ and are appended to that source's MANIFEST.json
(URL, licence, SHA-256). Files are data only: never executed, only decoded by ffmpeg / the game's decoder.
Each pick is (bundle year, unique filename fragment, category folder); the category folder names the pool use.
"""
import concurrent.futures as cf, hashlib, json, pathlib, sys, urllib.error, urllib.parse, urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[3]
LIB = ROOT / "third_party/audio_library/sfx"
DEST = LIB / "sonniss_archive/sfx_design"
UA = {"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/130 Safari/537.36"}
LIC = ("Sonniss GDC Game Audio Bundle licence: royalty-free, commercial use in games, no attribution; "
       "may not be redistributed as a sound library")

PICKS = [
    # light blade swings / thrown knives and swords (Valkyrie, Knight, Jester throws)
    (2020, "MeleeSwingsPack_96khz_Mono_DesignedSwings12", "swing"), (2020, "MeleeSwingsPack_96khz_Stereo_HighSwings15", "swing"),
    (2020, "MeleeSwingsPack_96khz_Stereo_NormalSwings39", "swing"), (2018, "whoosh_weapon_knife_swing_04", "swing"),
    (2018, "Sword Slide Swish", "swing"), (2015, "gore - metal knife swing - 17", "swing"), (2015, "gore - metal knife swing - 4.", "swing"),
    (2015, "gore - metal knife swing - 5", "swing"), (2015, "Fast Action Swish_HW 05", "swing"), (2015, "Action Swish_HW 02", "swing"),
    (2020, "Whoosh_Fast_02", "swing"), (2015, "FencingFoil,swoosh", "swing"), (2015, "Seq 2.1 whoosh #1 96 HK1", "swing"),
    (2015, "Seq1.15 whoosh #1 96 HK1", "swing"), (2019, "MELEE - CK - ROPE WHOOSH Fast Light 01", "swing"),
    # heavy weapon swings (Warrior, Dwarf, golems, heavy turbos)
    (2020, "MeleeSwingsPack_96khz_Stereo_LowSwings31", "heavy_swing"), (2023, "SWSH_Swing 3 Large 03", "heavy_swing"),
    (2018, "Bluezone_BC0236_metal_whoosh_021", "heavy_swing"), (2018, "Bluezone_BC0236_metal_whoosh_037", "heavy_swing"),
    (2016, "Whoosh_Rod_Pole_022", "heavy_swing"), (2019, "Whoosh,Sound Design,Airy,Full,Forceful,Soft", "heavy_swing"),
    (2023, "SWSH_Woodstick Swish 03", "heavy_swing"), (2015, "Whoosh_Swing_Fishing Pole_Full_Fienup", "heavy_swing"),
    # bows and arrows
    (2019, "crossbow1,carbonbolt,atbow,snap,buzz", "arrow"), (2019, "Vaeyanbow,midflight", "arrow"), (2019, "Pinakabow,mythic", "arrow_magic"),
    (2019, "Hawk's Arrow Flies Bow and Arrow shoot 2", "arrow"), (2020, "BOW Arrow Hit 05", "arrow_hit"), (2020, "PARTICLES_WHOOSH_Arrow 01", "arrow"),
    (2018, "Crossbow -Arrow Hit 2", "arrow_hit"),
    # blade on metal / armour
    (2015, "Machete_Hit_Ring_Fienup_001", "blade_metal"), (2017, "Weapon_Impact_Parry_01", "blade_metal"), (2017, "Plate_Impact_Hard_02", "blade_metal"),
    (2017, "Chainmail_Impact_Hard_03", "blade_metal"), (2020, "SWORD Hit Metal 02", "blade_metal"), (2015, "gore - large metal knife ring - 8", "blade_metal"),
    (2023, "SWSH_Sword Slash Impact V2 Assorted 18", "blade_metal"),
    # weapon into flesh (enemy hit, player damage)
    (2015, "large metal blade wet stab slash and remove from flesh - hard - 1.", "flesh_hit"), (2015, "large metal blade wet stab slash and remove from flesh - hard - 4", "flesh_hit"),
    (2015, "large metal blade wet stab slash and remove from flesh - medium - 14", "flesh_hit"), (2015, "medium metal blade wet impact in to flesh and removed - 6", "flesh_hit"),
    (2015, "wood beating flesh wet blood splat - medium - 11", "flesh_hit"),
    (2015, "wood beating flesh wet blood splat - soft - 4", "flesh_hit"), (2015, "EFX SD GORE Chop 02 C", "flesh_hit"), (2015, "EFX SD GORE Punch 02 B", "flesh_hit"),
    (2015, "Punch_Spurt Blood_Fienup_001", "flesh_hit"), (2015, "Slice_Crunchy_Fienup_002", "flesh_hit"), (2016, "Stab_Punch_Hit_136", "flesh_hit"),
    (2017, "punch_general_body_impact_03", "flesh_hit"), (2017, "punch_grit_wet_impact_05", "flesh_hit"), (2018, "Body Hits - Deep Punch 02", "flesh_hit"),
    (2019, "PM_BB_CLEAN_STABS_20", "flesh_hit"), (2019, "PM_BB_DESIGNED_CINEMATIC_CHOPS_19", "flesh_hit"), (2019, "PM_BB_DESIGNED_CINEMATIC_CHOPS_25", "flesh_hit"),
    (2019, "Melee_Sword_Attack_04", "flesh_hit"), (2019, "Melee_Deep_Wound_05", "flesh_hit"), (2020, "PM_LB_DESIGNED_PUNCH_SIMPLE_CLEAN_DEEP_48", "flesh_hit"),
    (2020, "PUNCH_PERCUSSIVE_HEAVY_06", "flesh_hit"), (2020, "/Stab 3.", "flesh_hit"), (2024, "WEAPAxe_Long Two-Handed Axe Flesh Hit", "flesh_hit"),
    # gore bursts, deaths, gibs
    (2015, "flesh guts gore impact blood squirt wet - hard - 49", "gore"), (2015, "flesh guts gore impact blood squirt wet - medium - 104", "gore"),
    (2015, "flesh and bone crunch - hard - 5", "gore"), (2015, "flesh and bone crunch wet - hard - 4", "gore"), (2015, "bone break wet juicy - hard - 2", "gore"),
    (2016, "Splatter_Splat_153", "gore"), (2016, "Crunch_Rip_024", "gore"), (2019, "Smash_Gore_Juicy_Smash_07", "gore"), (2019, "Attack_Gore_Flesh_Rip_01", "gore"),
    (2018, "GORE - Head_Explode_6", "gore"), (2018, "GORE - WEAP - Disembowel_Gore_5", "gore"), (2023, "Beheading 02", "gore"), (2023, "Heavy Body Crunch 02", "gore"),
    (2015, "EFX SD GORE Snap 05 C", "bone"), (2015, "Bone Cracking 18", "bone"), (2015, "Bone Cracking 34", "bone"), (2015, "bone break and flesh tear dry - soft - 5", "bone"),
    (2020, "PD39,Polystyrene,Snap,Bone,Break", "bone"), (2018, "mud_splat_heavy_03", "gore"),
    (2023, "Zombie Bite 04", "bite"), (2016, "BiteCreakBloodJuicy_002", "bite"), (2018, "Monster Bite 3", "bite"),
    # slime and acid
    (2015, "Borax,Impact,Slime,Gore,Various05", "slime"), (2015, "Borax,Impact,Slime,Gore,Various16", "slime"), (2015, "Borax,Impact,Slime,Gore,Various22", "slime"),
    (2015, "Jelly,Movement,Gore,Liquid,Splat,Impact,Slime,Various09", "slime"), (2015, "Gore,Slime,Creature,Meat,Blood,Short,Movement,Various13", "slime"),
    (2018, "Elemental - Acid Cast_2", "acid"), (2020, "CHEMICAL ACID Sizzle, Burn, Short 02", "acid"),
    # stone and rock
    (2015, "Drop Rock On Rock Debris_RBD 03", "stone"), (2015, "Hit Rock Debris_RBD 02", "stone"), (2015, "Smash Rock On Debris_RBD 04", "stone"),
    (2016, "rock impact medium 26", "stone"), (2016, "Rupture - Concrete_Impact_B02", "stone"), (2016, "Rupture - Marble_Impacts_06", "stone"),
    (2017, "Hit Rock into Gravel_RBDII 06", "stone"), (2017, "Rock Hit and Bounce Dirt_RBDII 06", "stone"), (2018, "boulder_impact_on_stones_14", "stone"),
    (2018, "brick_impact_debris_02", "stone"), (2020, "PM_RI_Source_53 Rocks Impact Hit Single Stone", "stone"), (2020, "PM_RI_Source_92 Rocks Impact Hit Single Stone", "stone"),
    (2020, "PM_SB_SOURCE_16 Impact brick rock dirt gravel single hit", "stone"), (2020, "PM_SB_SOURCE_61 Impact brick rock dirt gravel single hit", "stone"),
    (2020, "Tatak_ROCKS_Single Rock Impact on Stones", "stone"), (2020, "PM_RI_Designed_19 Rocks Impact Hit Big LFE Heavy", "stone_heavy"),
    (2020, "PM_RI_Designed_7 Rocks Impact Hit Big LFE Heavy", "stone_heavy"), (2020, "PM_SB_DESIGNED_IMPACT_48 Impact brick rock", "stone_heavy"),
    (2017, "Crumbling Rock Slide_RBDII 07", "rockfall"), (2018, "rockslide_02", "rockfall"), (2018, "dirt_collapse_05", "rockfall"),
    (2019, "Rocks Falling from the Sky", "rockfall"), (2020, "Bluezone_BC0271_debris_falling_rock_dust_002", "rockfall"),
    (2023, "Bluezone_BC0287_annihilation_debris_falling_rock_001", "rockfall"), (2023, "building_collapse_debris_falling_rock_rubble_008", "rockfall"),
    (2019, "GROUND IMPACT Large, Falling Rocks, Various 04", "rockfall"), (2020, "0093_Rock_Quick_Drag_On_Rock_003", "stone_drag"),
    (2020, "0119_Rock_Quick_Drag_On_Rock_029", "stone_drag"), (2018, "Rock_Impact_Slide_Wood_Cave_MONO_04", "stone_drag"),
    # wood
    (2023, "WOODImpt_Impact Wood 23_DDUMAIS", "wood"), (2016, "STICK HIT-07 - DEFEND", "wood"), (2016, "WOODEN SWORD HIT-11", "wood"),
    (2019, "impact_wood_debris_fall_hit_02", "wood"), (2017, "Impacts Soft - Short, Crack", "wood"), (2020, "Bluezone_BC0269_creature_wood_attack_impact_dust_006", "wood"),
    (2023, "Bluezone_BC0279_forest_wood_log_debris_falling_3_007", "wood_break"), (2019, "wood_breaking_cracking_snapping_breaking", "wood_break"),
    (2018, "Wood_Impact_Wood_Sawdust_5", "wood_break"),
    # ice
    (2016, "Ice_chunk_heavy_07", "ice"), (2016, "Ice_impact_lite_02", "ice"), (2016, "Ice_smash_light_02", "ice"), (2016, "debris_ice_001", "ice"),
    (2016, "axe_ice_005", "ice"), (2018, "IC0151 BIG CHISEL HIT DEBRIS 06", "ice"), (2018, "IC0318 KETTLEBELL SMASH DEBRIS 02", "ice"),
    (2017, "thick ice hits impacts debris bright 03", "ice"), (2017, "ICE Thin Smashed Brittle Fragments 55", "ice"),
    (2023, "Bluezone_BC0278_ice_crack_break_078", "ice"), (2023, "Bluezone_BC0278_ice_crack_break_189", "ice"), (2018, "ice_freeze_crack_04", "ice"),
    (2016, "Ice_block_drag_03", "ice_drag"),
    # magic by element
    (2019, "Dark_Spell_Life_Tap_03", "magic_dark"), (2023, "MAGEvil_Dark Spell Dark Energy Attack", "magic_dark"), (2020, "Magic_Spells_CastShort_Push14", "magic_dark"),
    (2020, "Magic_Spells_CastLong_Combo_Dark02", "magic_dark"), (2020, "Magic_Spells_Impact_Creation20", "magic_dark"), (2019, "Arcane_Spell_Doppler_Shift_03", "magic_dark"),
    (2020, "Magic_Explosion_Short19", "magic_dark"), (2023, "TK_Woosh_14", "magic_dark"), (2018, "casting_charge_matter_grow_04", "magic_dark"),
    (2018, "dark_portal_wind_effect_04", "portal"), (2019, "SORCERY - DESIGNED - MAGIC BLACK Summon Necromancer", "portal"),
    (2020, "Magic_Transformation03", "portal"), (2017, "GHOSTS Pass-By Witchery Shiver", "portal"),
    (2019, "Fire_Spell_Dragon_Trap_03", "magic_fire"), (2020, "Bluezone_BC0261_mountain_dweller_texture_fire_whoosh_003", "magic_fire"),
    (2018, "torch_whoosh_20", "magic_fire"), (2018, "Steampunk Weapons - Firestorm Flamer - set_1", "magic_fire"),
    (2020, "Magic_Spells_CastLong_Frost03", "magic_ice"), (2020, "Magic_Spells_CastShort_Ice_General24", "magic_ice"), (2020, "Magic_Spells_Impact_Ice13", "magic_ice"),
    (2019, "MAGIC ICE Whoosh, Ice Bloc, Debris 01", "magic_ice"), (2019, "Ice_Spell_Ice_Spell_Buff_Positive_02", "magic_light"),
    (2020, "Magic_Spells_CastShort_Electricity_General08", "magic_lightning"), (2020, "Magic_Spells_Impact_Electricity25", "magic_lightning"),
    (2020, "Magic_Spells_CastLong_Electricity11", "magic_lightning"), (2023, "MagicPack2_ElectricitySpells_Spell2-002", "magic_lightning"),
    (2018, "electric_surge_blast_04", "magic_lightning"),
    (2020, "Magic_Spells_CastLong_Air_Charm02", "magic_light"), (2020, "SMOOTH Light", "magic_light"), (2020, "Magic_Spells_CastShort_Air_Whistling04", "magic_air"),
    (2020, "Magic_Spells_Impact_Air24", "magic_air"), (2019, "MAGIC AIR Large Whoosh, Swirl, Wind Gust", "magic_air"),
    (2020, "Magic_Spells_Impact_Water_Low23", "splash"), (2023, "MAGElem_Water Spell Splash Attack Medium 2", "splash"),
    (2020, "Magic_Spells_CastShort_Water_General07", "splash"), (2020, "LIQUID HIT Lake, Branch, Splash", "splash"),
    # gates, doors, chains, mechanisms, locks
    (2023, "DOORMetl_Big Metal Gate Open Close 03", "gate"), (2023, "DOORHdwr_Big Metal Gate Pushbar Squeak 02", "gate"),
    (2020, "Exterior Metal Door Gate Close, Rattle 2", "gate"), (2017, "DOORS_WOOD_GATE_OPEN_2", "gate"), (2024, "DOORGate_Wooden Metal Hinge Creaks", "gate"),
    (2020, "Exterior Metal Door Gate Bolt Latch 7", "latch"), (2015, "hotel_door_metal_deadbolt_unlock_02", "latch"),
    (2017, "Latchlocker,steel,lever,small,close,release", "latch"), (2020, "CST_Chest_Ancient_Close2", "chest"),
    (2015, "Chain Metal Drop On Floor_VS 02", "chain"), (2017, "Metal_Chain_Hit_10", "chain"), (2019, "METAL CHAIN Old Barn, Manipulation, Clinking 04", "chain"),
    (2020, "Heavy_Chain-Foley_On_Wood", "chain"), (2020, "Dog_Chain-Hits", "chain"), (2020, "Jingle_Chain-Sustained_Foley", "chain"),
    (2024, "Bluezone_BC0302_industrial_lever_switch_014", "lever"), (2024, "Bluezone_BC0302_industrial_lever_switch_039", "lever"),
    (2017, "Rotation,Metal,Crank,Gears,Squeak,Rattle,Loop,Short", "mechanism"), (2017, "Rotation,Metal,Crank,Woody,Grind,Serrated,Loop,Short", "mechanism"),
    (2017, "Mechanism -  Designed Mega Steam Lever-001", "lever"),
    # treasure, potions, food
    (2019, "Coins_In_Sack_Held_By_Drawstring_06", "coins"), (2019, "Coins_Drop_Carpet_06", "coins"), (2020, "Drop Couple of Gold Coins on Coins 03", "coins"),
    (2020, "Lift Coin Bag 01", "coins"), (2017, "Money,Coins,Handle", "coins"), (2015, "Varazuvi - California Foley/coins2", "coins"),
    (2018, "Coins_Pouch_Leather_Drop_Into_Takes_3", "coins"),
    (2015, "Champagne_Cork_Pop_Fienup_001", "potion"), (2018, "Cork,Pop,Strong,Classic", "potion"), (2020, "bottle_pop_003", "potion"),
    (2024, "OBJCont_Flask,wood,canteen,medium,clothstrap", "potion"), (2023, "LIQMvmt_Liquid Movement Plop Slosh Single 07", "potion"),
    # creature voices by family
    (2015, "EFX SD Aggressive Zombie 02 C", "undead"), (2015, "EFX SD Aggressive Zombie 32 C", "undead"), (2016, "ZombieVocalizationsGeneral_003", "undead"),
    (2019, "Zombie Groan Pitched Down (6)", "undead"), (2019, "Zombie Subject B Groan (8)", "undead"), (2019, "Zombie Subject C Zombie Brat Groan (9)", "undead"),
    (2017, "troll_monster_death_01", "troll"), (2017, "troll_monster_growl_long_05", "troll"), (2017, "troll_monster_hurt_pain_01", "troll"),
    (2017, "troll_monster_taunt_03", "troll"), (2018, "MONSTER Yeti grumble 02", "troll"), (2018, "Monster Within - Large Beast - Taunt2Stun03", "troll"),
    (2015, "TheLibrarybyMTC_GrowlMonster_Effort_92_96k", "troll"), (2015, "TheLibrarybyMTC_GrowlMonster_Roar_26_96k", "troll"),
    (2020, "Bluezone_BC0261_mountain_dweller_creature_orc_grunt_003", "orc"), (2020, "Orc Speech_Giving Orders 3", "orc"),
    (2016, "Monster_Struggle_Grunt_240", "orc"), (2016, "Monster_Pain_Death_121", "orc"), (2017, "Creature_Monster_Attack_09", "orc"),
    (2017, "Creature_Monster_Pain_01", "orc"), (2018, "6Monsters_Behemoth_Talk_04", "orc"), (2018, "Monster Within - Bearer - Vocal_TakeDamage03", "orc"),
    (2015, "EFX SD Rage Monster 13 B", "beast"), (2016, "Monster_Roar_Growl_009", "beast"), (2016, "Monster_Roar_Growl_164", "beast"),
    (2018, "Monster Growls 4", "beast"), (2020, "Creature Snarl 2_Mono", "beast"), (2015, "Growl Dry 14", "beast"),
    (2015, "Roar Dry 5", "beast"), (2015, "Creature Roar 13", "beast"),
    (2015, "Creature Hiss 4", "reptile"), (2015, "Hisses Dry 11", "reptile"), (2015, "Hisses Dry 16", "reptile"), (2018, "snake_hiss_03", "reptile"),
    (2018, "DRY_Raptor_roar_08", "reptile"), (2019, "Zombie Subject B Hiss (1)", "reptile"),
    (2020, "Bluezone_BC0263_creature_crab_organic_texture_attack_impact_009", "insect"), (2020, "Bluezone_BC0263_creature_crab_organic_texture_carapace_crack_squishy_003", "insect"),
    (2016, "GAF SFX01 - HORROR - DESIGNED - CorpseInsect_01", "insect"), (2015, "Creature Screeches 12", "insect"),
    (2018, "6Monsters_BlackBoss_Scream_04", "demon"), (2018, "6Monsters_TwinHead_Death_03", "demon"), (2020, "Fire Monster Vocals_6", "demon"),
    (2020, "Corroded Thorat_Mono", "demon"), (2018, "Breaths,Male,Exhale,Ghost,Evil,Hostile,Snarl,1", "demon"), (2015, "EFX SD Monster Voices 11 A", "demon"),
    (2015, "Dragon Roaring 4", "dragon"), (2015, "Dragon Long Huff 2", "dragon"), (2017, "Creature_Dragon_Roar_01", "dragon"),
    (2018, "DRY_T-Rex_roar_03", "dragon"), (2018, "DRY_Pterodactyl_roar_01", "dragon"), (2020, "Dinosaur Growl 3_Mono", "dragon"),
    (2023, "MonsterPack2_LargeMonster11_Roar03", "dragon"),
    (2015, "EFX INT Dog Growl 33 A", "wolf"), (2015, "EFX INT Dog Snarling 24 C", "wolf"), (2015, "EFX INT Mutt Growl 42 B", "wolf"),
    (2019, "CREATURE GHOST Male, Whisper, Breathe, Language, Short, DRY 01", "ghost"), (2020, "Male Ghostly Voice, Hide, Creepy, Air, Spirit", "ghost"),
    (2020, "Scary ghost impact effect", "ghost"), (2020, "Eerie ghost scary transition", "ghost"),
    (2020, "Screeching Monster 2-1", "screech"), (2015, "Creature Scream_SI 07", "screech"), (2015, "TheLibrarybyMTC_ScreechMonster_Roar_34_96k", "screech"),
    # ---- layered explosions (each layer its own pool, no file in two layers)
    # transient crack (2-6 kHz)
    (2023, "Bluezone_BC0277_explosion_mortar_002_01", "xp_core"),
    (2019, "Explode,Crack,Sweetener", "xp_rumble"), (2015, "Firecracker, Medium Distance 07", "xp_crack"),
    (2016, "Explosives - Sweetners_07", "xp_body"), (2020, "Bluezone_BC0271_tank_artillery_cannon_shot_012", "xp_core"),
    (2024, "EXPLReal_Medium Realistic Explosion 15", "xp_core"), 
    (2019, "Bluezone_BC0244_explosion_009_01", "xp_crack"), 
    
    (2016, "3maze - High Impact/short_bright_004", "xp_crack"), 
    (2016, "Swoosh_Rope_Whip_075", "xp_crack"), 
    # low-end body (sub-heavy thump)
    (2018, "SFX_Sub_Sonic_Bass_04", "xp_rumble"), (2018, "SFX_Sub_Sonic_Bass_09", "xp_rumble"), (2018, "SFX_Sub_Sonic_Bass_18", "xp_rumble"),
    (2018, "SFX_Sub_Sonic_Bass_28", "xp_rumble"), (2020, "Low Boom 3", "xp_body"),
    (2020, "IMPACT_LOW_THUD_10", "xp_body"), (2020, "DeepExplosion02", "xp_body"), (2020, "Boom_Hit_01", "xp_body"),
    (2019, "Effective Trailer Booms/Boom 005", "xp_body"), (2019, "Effective Trailer Booms/Boom 036", "xp_body"),
    (2019, "Effective Trailer Booms/Boom 040", "xp_body"), (2019, "Effective Trailer Booms/Boom 091", "xp_body"),
    # huge low-end booms (boss, kamikaze, generators)
    (2019, "Planet_Explosion_Low-04", "xp_rumble"), 
    (2023, "DSGNBoom_Cinematic Hit 2_344", "xp_sub"), (2023, "DSGNBoom_Impact Hit_Chef Audio_Cinematic Sound FX_10", "xp_sub"),
    (2024, "DSGNBoom_Cinematic Hit_MWSFX_CF 05", "xp_sub"), (2016, "Impact_Boom_Distorted_02", "xp_sub"), (2023, "DSGNBoom_Distorted Hit 07", "xp_sub"),
    # explosion core (mid body of a real blast)
    (2017, "explosion_large_08", "xp_core"), (2018, "explosion_large_07", "xp_core"),
    (2020, "Bluezone_BC0271_explosion_outdoors_large_005", "xp_core"), (2023, "Bluezone_BC0277_explosion_urban_004_02", "xp_core"),
    (2024, "EXPLDsgn_Nuclear Explosion 07", "xp_sub"), (2015, "EFX EXT Mortar Explosion 08", "xp_core"),
    
    # distant rumble / air tail
    (2018, "Distant Blast 05", "xp_rumble"), (2018, "Distant Blast 17", "xp_rumble"), (2018, "Distant Blast 26", "xp_rumble"),
    (2018, "Distant Blast 38", "xp_rumble"), 
    (2024, "Tank Mine - EXPLOSION - Mounted on Metal Beam - DISTANT", "xp_rumble"), 
    (2015, "Thunder_Rumble_Mid_Fienup_024", "xp_rumble"),
    # debris tails by material: wood (barrels), metal (mine carts, planes), stone (bombs)
    (2024, "WOODCrsh_Designed Wood Crash And Debris 13", "xp_debris_wood"), (2023, "scrap wood falling  interior", "xp_debris_wood"),
    (2023, "sand falling on scrapwood", "xp_debris_wood"), (2017, "Rustles - Pile, Debris 22", "xp_debris_wood"),
    (2018, "Bluezone_BC0236_metal_debris_055", "xp_debris_metal"), (2018, "Bluezone_BC0236_metal_debris_097", "xp_debris_metal"),
    (2015, "Bouncing Metal Rattle Scrap Debris_UC 06", "xp_debris_metal"), (2015, "Crush Rattle Metal Scrap Debris_UC 04", "xp_debris_metal"),
    (2015, "Drop Fall Metal Rattle Scrap Debris_UC 10", "xp_debris_metal"), (2017, "Metal Scrap Pile, Rustle, Drop, Long Tail 03", "xp_debris_metal"),
    (2020, "Tatak_ROCKS_Pebbles Dust Tumbling Rolling Debris", "xp_debris_stone"), (2015, "Debris Brick_RBD 02", "xp_debris_stone"),
    (2023, "Smashing a ceramics tile on concrete", "xp_debris_stone"), (2019, "Brick_bricks_shuffle_impact", "xp_debris_stone"),
    (2023, "Bluezone_BC0286_invader_debris_impact_011", "xp_body"), (2020, "Tatak_ROCKS_Falling Heavy Dusty Debris", "xp_debris_stone"),
    # ---- gore and flesh
    (2016, "Blood-Squeeze_Drip_045", "blood_spray"),
    (2015, "crunchy flesh impact and blood squirt - hard -  8", "blood_spray"), (2017, "Mouthy,cheek,press,squirt", "blood_spray"),
    (2024, "GORESplt_Gore Splatter 01", "blood_spray"), 
    (2015, "Leeks,Break,Bone,Crack,Body,Arm13", "bone_crack"), (2015, "Celery,Bite,Crunch,Slow,Bone,Break,Stick,Creak,Various07", "bone_crack"),
    
    (2015, "EFX SD Flesh Pry Gristle 05", "guts"), (2015, "EFX SD GORE Flesh Pry 05", "guts"), (2015, "flesh guts gore movements wet - 22", "guts"),
    (2015, "RIPS AND TEARS DESIGNED Humanoid Guts 04", "guts"), (2015, "Gore,Slime,Creature,Meat,Blood,Short,Movement,Various45", "guts"),
    (2015, "Gore,Slime,Creature,Meat,Blood,Short,Movement,Various56", "guts"), (2015, "Gore,Slime,Creature,Meat,Blood,Medium,Movement,Various09", "guts"),
    (2020, "Bluezone_BC0272_creature_texture_mud_006", "guts"),
    (2015, "EFX SD GORE Fast Rip 01", "flesh_tear"), (2015, "small metal blade flesh movement with rip and gouge wet - 1", "flesh_tear"),
    (2015, "RIPS AND TEARS Bread Tear 05", "flesh_tear"),
    (2018, "Body Hits - Body Slam Floor 08", "gore_sub"), (2019, "RL_bodyfall_Dirt_M4_Close_Stereo_Hard_Impact_10", "gore_sub"),
    
    (2015, "Borax,Impact,Slime,Gore,Various63", "slime_burst"),
    # ---- enemy deaths and hurts per family
    (2020, "Orc Creature Library/pain_scream_5", "orc_death"), (2023, "MonsterPack2_Monster09_Death02", "orc_death"),
    (2020, "Monster9_Death10", "orc_death"), (2015, "Monster Pack 01/Monster 20", "troll_death"), (2015, "Monster Pack 01/Monster 31", "troll_death"),
    (2020, "Orc Creature Library/hit_injured_5", "orc_hurt"),
    (2017, "voice_male_b_death_low_09", "male_death"), (2016, "Male_Shout-of-Pain_132", "male_death"),
    (2016, "Grunt_Pain_Male_BB_10", "male_death"), (2019, "Man, Pain Hurt Grunt Big 03", "male_death"), (2023, "VOXScrm_Male in Shock 4", "male_death"),
    (2020, "ARMOR Body Drop Chain Leather Short 02", "armour_fall"), (2019, "RL_bodyfall_Metal_Grid_M3_Close_Stereo_Hard_Impact_07", "armour_fall"),
    
    (2015, "Robert Cordova - Base/Wood Rattle 10", "bone_collapse"), (2015, "Robert Cordova - Base/Wood Rattle 27", "bone_collapse"),
    (2023, "rummaging through compact wood dry branches", "bone_collapse"),
    (2020, "Banshee Damage VO 07", "spectral_wail"), (2017, "SH101_Human_Female_Scream_Alien_OtherWorldly", "spectral_wail"),
    (2020, "Insect Creature Attack VO 02", "insect_death"),
    (2020, "Dog_German Short-Haired Pointer_Bark and Whimper", "dog_source"), 
    (2020, "Camel D, Grunt, Groan, Roar, Gargle", "troll_death"),
    (2020, "Bluezone_BC0269_creature_wood_texture_crack_heavy_rumble_006", "wood_splinter"),
    (2020, "Bluezone_BC0269_ambience_wind_blowing_short_texture_tree_falling_002", "wood_splinter"),
    (2017, "Creature_Alien_Death_01", "demon_death"), (2015, "Creature Combo 13", "demon_death"),
    (2023, "Test Subject 2  12", "undead_death"), (2023, "Test Subject 3 10", "undead_death"), (2023, "Test Subject 4 05", "undead_death"),
    (2023, "Test Subject 6 09", "undead_death"), (2020, "ZOMBIE Idle 04", "undead_death"),
    (2020, "Swamp Fish Creature Damage VO 08", "reptile_death"),
]
# OpenGameArt (CC0 or CC BY 3.0 only): page -> (download url, licence, author, category folder under sfx/opengameart/sfx_design/)
OGA = {"squeaky-rat": ("https://opengameart.org/sites/default/files/qubodupSqueakyRat.7z", "CC0", "qubodup", "rat"),
       "guttural-vocals": ("https://opengameart.org/sites/default/files/gutteral-beast.zip", "CC BY 3.0", "Ogrebane", "troll_death"),
       "wolf-monster-sound": ("https://opengameart.org/sites/default/files/wolf_monster_5.mp3", "CC0", "CaveboyTup", "wolf_yelp")}  # wolf_monster_6.mp3 is the same recording as _5
# BigSoundBank (CC0, Joseph Sardin): id -> (title, category folder under sfx/bigsoundbank/sfx_design/)
BSB = {"0840": ("Flight of a pigeon", "wings"), "0476": ("Flight of a pigeon 2", "wings"), "2891": ("Flight bird 1", "wings"),
       "2892": ("Flight bird 2", "wings"), "2893": ("Flight bird 3", "wings"), "2894": ("Flight bird 4", "wings"),
       "0549": ("Archery", "arrow"), "1073": ("Garden dormouse", "rat")}


def get(url, dst):
    if dst.exists() and dst.stat().st_size > 0:
        return
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=300) as r, open(tmp, "wb") as f:
        while (b := r.read(1 << 20)):
            f.write(b)
    tmp.replace(dst)


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        while (b := f.read(1 << 20)):
            h.update(b)
    return h.hexdigest()


LIC_URL = {"CC0": "https://creativecommons.org/publicdomain/zero/1.0/", "CC BY 3.0": "https://creativecommons.org/licenses/by/3.0/"}
AUDIO = (".wav", ".ogg", ".flac", ".mp3")


def fetch_oga():
    """OpenGameArt picks: single audio files or archives (zip / 7z, extracted as data: audio members only)."""
    import shutil, subprocess, tempfile, zipfile
    out = []
    for page, (url, lic, author, cat) in OGA.items():
        page = page.split("#")[0]
        dest = LIB / "opengameart/sfx_design" / cat
        fn = urllib.parse.unquote(url.rsplit("/", 1)[-1])
        try:
            if fn.lower().endswith(AUDIO):
                files = [dest / fn]
                get(url, files[0])
            else:
                with tempfile.TemporaryDirectory() as td:
                    arc = pathlib.Path(td) / fn
                    get(url, arc)
                    xd = pathlib.Path(td) / "x"
                    xd.mkdir()
                    if fn.lower().endswith(".zip"):
                        with zipfile.ZipFile(arc) as z:
                            for m in z.infolist():
                                if m.filename.lower().endswith(AUDIO) and ".." not in m.filename:
                                    (xd / pathlib.PurePath(m.filename).name).write_bytes(z.read(m))
                    else:
                        subprocess.run(["C:/Program Files/7-Zip/7z.exe", "e", "-y", f"-o{xd}", str(arc)] + [f"*{e}" for e in AUDIO] + ["-r"],
                                       check=True, capture_output=True)
                    files = []
                    for f in sorted(xd.iterdir()):
                        if f.suffix.lower() in AUDIO and f.name not in ("belch.wav",) and not (
                                f.suffix.lower() != ".flac" and f.with_suffix(".flac").exists()):  # one copy per sound
                            dest.mkdir(parents=True, exist_ok=True)
                            shutil.copyfile(f, dest / f.name)
                            files.append(dest / f.name)
            for f in files:
                title = OGA_TITLES.get(page, page)
                out.append({"title": f"{title} / {f.name}", "url": f"https://opengameart.org/content/{page}", "download_url": url,
                            "file": f.relative_to(ROOT).as_posix(), "bytes": f.stat().st_size, "sha256": sha(f), "licence": lic,
                            "licence_url": LIC_URL[lic],
                            "attribution_text": f'"{title}" by {author} (https://opengameart.org/content/{page}), licensed {lic}', "use": cat})
        except Exception as e:  # noqa: BLE001
            print("FAILED", url, e, flush=True)
    return out


OGA_TITLES = {"squeaky-rat": "Squeaky Rat", "guttural-vocals": "Guttural Vocals", "wolf-monster-sound": "Wolf Monster Sound"}


def main():
    lists = pathlib.Path(sys.argv[sys.argv.index("--list") + 1]) if "--list" in sys.argv else None
    dry = "--dry" in sys.argv
    cache, jobs, missing = {}, [], []
    for year, frag, cat in PICKS:
        ident = f"sonniss-gdc-{year}-game-audio-bundle-normalized"
        if year not in cache:
            lf = (lists / f"f{year}.json") if lists else None
            cache[year] = (json.loads(lf.read_text(encoding="utf-8")) if lf and lf.exists() else
                           json.load(urllib.request.urlopen(urllib.request.Request(f"https://archive.org/metadata/{ident}/files", headers=UA))))
        names = sorted((x["name"] for x in cache[year]["result"] if frag in x["name"] and x["name"].lower().endswith(".flac")), key=len)
        if not names:
            missing.append(f"{year} {frag}")
            continue
        n = names[0]
        fn = n.rsplit("/", 1)[-1]
        jobs.append((f"https://archive.org/download/{ident}/" + urllib.parse.quote(n), DEST / cat / fn,
                     {"bundle": f"Sonniss GDC {year} Game Audio Bundle", "path_in_bundle": n, "licence": LIC,
                      "licence_url": "https://sonniss.com/gdc-bundle-license/", "attribution_text": "", "use": cat}))
    for i, (title, cat) in BSB.items():
        jobs.append((f"https://bigsoundbank.com/UPLOAD/flac/{i}.flac",
                     LIB / "bigsoundbank/sfx_design" / cat / f"{title.lower().replace(' ', '-')}-s{i}.flac",
                     {"title": title, "url": f"https://bigsoundbank.com/s{i}", "licence": "CC0 1.0 (BigSoundBank)",
                      "licence_url": "https://bigsoundbank.com/licenses.html",
                      "attribution_text": "Optional (not required): \"Additional sounds: Joseph SARDIN - BigSoundBank.com\"", "use": cat}))
    for m in missing:
        print("NOT FOUND", m)
    if dry:
        print(len(jobs), "files")
        return

    def run(j):
        url, dst, meta = j
        try:
            try:
                get(url, dst)
            except urllib.error.HTTPError:
                if "bigsoundbank" not in url:
                    raise
                url, dst = url.replace("/flac/", "/wav/").replace(".flac", ".wav"), dst.with_suffix(".wav")  # older ids: WAV only
                get(url, dst)
            if dst.read_bytes()[:4] not in (b"fLaC", b"RIFF"):
                dst.unlink()
                raise RuntimeError("not FLAC")
            return dict(meta, download_url=url, file=dst.relative_to(ROOT).as_posix(), bytes=dst.stat().st_size, sha256=sha(dst))
        except Exception as e:  # noqa: BLE001 - report and keep going
            print("FAILED", url, e, flush=True)
            return None

    with cf.ThreadPoolExecutor(6) as ex:
        got = [m for m in ex.map(run, jobs) if m]
    got += fetch_oga()
    for src in ("sonniss_archive", "bigsoundbank", "opengameart"):
        mine = [g for g in got if f"/sfx/{src}/" in g["file"]]
        mf = LIB / src / "MANIFEST.json"
        items = json.loads(mf.read_text(encoding="utf-8")) if mf.exists() else []
        keep = [i for i in items if i["file"] not in {g["file"] for g in mine}
                and ("/sfx_design/" not in i["file"] or (ROOT / i["file"]).exists())]  # drop entries of removed picks
        mf.write_text(json.dumps(sorted(keep + mine, key=lambda x: x["file"]), indent=1), encoding="utf-8")
    print(f"{len(got)} of {len(jobs)} files, {sum(g['bytes'] for g in got) / 1e6:.1f} MB -> {DEST}")


if __name__ == "__main__":
    main()
