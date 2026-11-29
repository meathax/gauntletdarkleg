/* Player records and their per-frame helpers: module player (0x8001A6C4 .. 0x80021FE0). */
#ifndef GDL_GAME_PLAYER_H
#define GDL_GAME_PLAYER_H
#include <stddef.h>
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"
#include "collision.h" /* FlashState */

/* ---- timed power-up of a player record (+0x108, 10 of them) ----
 * PlayerPowerAdd / PlayerPowerUse: amount and time are floats (lwc1, c.lt.s). */
typedef struct PlayerPower {
    float amount;   /* +00 [C] strength; 0 = free slot, negative = expired (reusable) */
    int32_t kind;   /* +04 [C] power-up kind (5, 6 and 9 are halved in a level) */
    float time;     /* +08 [C] seconds left; the slot is freed when it reaches 0 */
    uint32_t flags; /* +0C [C] 0x8: the amount is shown (G_POWER_SHOWN) */
} PlayerPower;
GDL_SIZE(PlayerPower, 0x10);
#define PLAYER_POWER_COUNT 10

/* ---- player record: G_PLAYERS, 4 of them, 0x964 bytes ----
 * Proposed for gdl_structs.h; evidence per field in docs/symbols/evidence/dc_player/README.md. */
/* BEGIN Player fields (gen_struct.py) */
typedef struct Player {
    int32_t      index;                 /* +000 [C] player number 0..3: indexes G_PLAYER_DATA, G_AURA_SETS and the sound routines */
    uint8_t _pad004[0x4];
    int32_t      character;             /* +008 [C] character, second argument of PlayerDataLoad (12: the large model of PlayerSizeUpdate) */
    gaddr        node;                  /* +00C [C] MBNode of the player (scale +0x30..+0x38 set by PlayerSizeUpdate; EffectSetParent parent) */
    uint8_t _pad010[0x18];
    float        dir28[3];              /* +028 [C] facing: a beam starts 2 units ahead (PlayerMagicAttack) */
    float        pos[3];                /* +034 [C] position (PlayerNearestPickup measures from it); cleared by PlayerReload, read by PlayerGetPos */
    uint8_t _pad040[0x4];
    float        pos44[3];              /* +044 [I] point handed to the missile event of a level-up */
    float        dir[3];                /* +050 [I] read by PlayerGetDir */
    uint8_t _pad05C[0x48];
    int32_t      move_a4[3];            /* +0A4 [C] cleared by PlayerReload */
    uint8_t _pad0B0[0x18];
    int32_t      state;                 /* +0C8 [C] 0 none, 1 playing, 2..5 joining/dying, 6 waiting, 10 dead, 11 ... */
    uint8_t _pad0CC[0x8];
    float        stats[4];              /* +0D4 [C] statistics clamped to the character ranges */
    float        stat_scale[4];         /* +0E4 [C] StatScale0..3 of stats[] */
    uint8_t _pad0F4[0x4];
    uint32_t     flags_f8;              /* +0F8 [C] 0x110000: no heartbeat sound */
    uint32_t     flags_fc;              /* +0FC [C] 0x80: aura hidden in game state 0x400F; 0x100: big (PlayerSizeUpdate) */
    uint8_t _pad100[0x8];
    PlayerPower  powers[10];            /* +108 [C] timed power-ups */
    uint8_t _pad1A8[0x6];
    uint16_t     exit_timer;            /* +1AE [C] fields left of the level exit (PlayerExitTick) */
    uint16_t     timer_1b0;             /* +1B0 [C] set to 180 by PlayerGameOver */
    uint16_t     beat_timer;            /* +1B2 [C] fields to the next low-health heartbeat */
    uint8_t _pad1B4[0x14];
    float        pace_1c8;              /* +1C8 [C] subtracted from pace_8b4 in PlayersPaceUpdate */
    uint8_t _pad1CC[0x3C];
    uint8_t      initials[3];           /* +208 [C] three initials drawn by PlayerDrawInitials (_ = space) */
    uint8_t _pad20B[0x405];
    gaddr        link;                  /* +610 [C] linked record whose first word is a player number (XP is shared with it) */
    uint8_t _pad614[0x8C];
    gaddr        aura;                  /* +6A0 [C] Atree slot of the level aura (+0x6A8 its set id): built from level 30 and 80 */
    uint8_t _pad6A4[0x4];
    int32_t      aura_set;              /* +6A8 [C] set id of the aura tree (compared with set +4) */
    uint8_t _pad6AC[0x88];
    FlashState   flash;                 /* +734 [C] hit flash stepped by FlashEffectStep */
    uint8_t _pad74C[0x8];
    float        bright;                /* +754 [C] model brightness, decays by 0.9 per frame */
    float        health;                /* +758 [C] <= 0: no health (PlayerHealthTick); cleared by PlayerDie */
    float        rage;                  /* +75C [C] 0..100, raised by experience of kind 1 */
    uint8_t _pad760[0x4];
    int32_t      gold_total;            /* +764 [C] sum of the magnitudes of PlayerAddGold */
    int32_t      exit_dest;             /* +768 [C] destination chosen by PlayerExitTick */
    int32_t      credits;               /* +76C [C] passed to StatEndGame */
    uint8_t _pad770[0x30];
    int32_t      level;                 /* +7A0 [C] 1..99 */
    int32_t      xp;                    /* +7A4 [C] experience, never negative */
    int32_t      xp_next;               /* +7A8 [C] experience of the next level (LevelXp) */
    uint8_t _pad7AC[0x4];
    int32_t      gold;                  /* +7B0 [C] at most 99999 */
    uint8_t _pad7B4[0x14];
    int32_t      resp_7c8;              /* +7C8 [C] cleared by PlayerReload */
    float        resp_7cc;              /* +7CC [C] set to 4.0 by PlayerReload */
    int32_t      resp_7d0;              /* +7D0 [C] cleared by PlayerReload */
    uint8_t _pad7D4[0x10];
    float        exit_7e4;              /* +7E4 [C] half the rise margin of PlayerExitTick */
    uint8_t _pad7E8[0x48];
    float        screen_x;              /* +830 [C] screen position of the initials */
    float        screen_y;              /* +834 [C] (384-line design units) */
    gaddr        held;                  /* +838 [I] item record the player holds (item_effects_80043730) */
    uint8_t _pad83C[0x4];
    float        exit_base;             /* +840 [C] height copied to exit_top when the exit starts */
    float        exit_top;              /* +844 [C] */
    uint8_t _pad848[0x8];
    gaddr        target;                /* +850 [C] object the player is bound to (+0x10 flags, +0x18 parent, +0x28 node) */
    uint8_t _pad854[0x28];
    int32_t      action_class;          /* +87C [C] ActionClass of the action shown (texmod.c PlayerActionAnimate); rage grows only while it is below 7 */
    uint8_t _pad880[0xC];
    uint32_t     flags_88c;             /* +88C [C] 0x10000000: the aura animation is updated with (1, 2) */
    uint8_t _pad890[0xC];
    int32_t      over_89c[2];           /* +89C [C] cleared by PlayerGameOver */
    int32_t      play_time;             /* +8A4 [C] frames of play (printed m:ss as /3600 and /60 by PlayersPaceUpdate); cleared by PlayerGameOver */
    float        play_rate;             /* +8A8 [C] seconds of play per credit */
    uint8_t _pad8AC[0x4];
    int32_t      gold_got;              /* +8B0 [I] gold picked up (negative PlayerAddGold) */
    float        pace_8b4;              /* +8B4 [C] */
    float        pace_8b8;              /* +8B8 [C] pace_8b8 - (pace_8b4 - pace_1c8) truncated: minutes of play */
    uint8_t _pad8BC[0x4];
    float        pace;                  /* +8C0 [C] pace factor 0.1..10 (PlayersPaceUpdate) */
    uint8_t _pad8C4[0x8];
    int32_t      kill_8cc;              /* +8CC [I] set to 4 by PlayerDie */
    uint8_t _pad8D0[0x24];
    int16_t      flash_on;              /* +8F4 [C] 1 while the hit flash runs */
    uint8_t _pad8F6[0x12];
    int32_t      drain_time;            /* +908 [C] fields counted toward the next health drain */
    int32_t      drain_period;          /* +90C [C] 0: no drain */
    uint8_t _pad910[0x54];
} Player;
GDL_SIZE(Player, 0x964);
GDL_OFFSET(Player, index, 0x0); GDL_OFFSET(Player, character, 0x8); GDL_OFFSET(Player, node, 0xC);
GDL_OFFSET(Player, dir28, 0x28); GDL_OFFSET(Player, pos, 0x34); GDL_OFFSET(Player, pos44, 0x44);
GDL_OFFSET(Player, dir, 0x50); GDL_OFFSET(Player, move_a4, 0xA4); GDL_OFFSET(Player, state, 0xC8);
GDL_OFFSET(Player, stats, 0xD4); GDL_OFFSET(Player, stat_scale, 0xE4); GDL_OFFSET(Player, flags_f8, 0xF8);
GDL_OFFSET(Player, flags_fc, 0xFC); GDL_OFFSET(Player, powers, 0x108); GDL_OFFSET(Player, exit_timer, 0x1AE);
GDL_OFFSET(Player, timer_1b0, 0x1B0); GDL_OFFSET(Player, beat_timer, 0x1B2); GDL_OFFSET(Player, pace_1c8, 0x1C8);
GDL_OFFSET(Player, initials, 0x208); GDL_OFFSET(Player, link, 0x610); GDL_OFFSET(Player, aura, 0x6A0);
GDL_OFFSET(Player, aura_set, 0x6A8); GDL_OFFSET(Player, flash, 0x734); GDL_OFFSET(Player, bright, 0x754);
GDL_OFFSET(Player, health, 0x758); GDL_OFFSET(Player, rage, 0x75C); GDL_OFFSET(Player, gold_total, 0x764);
GDL_OFFSET(Player, exit_dest, 0x768); GDL_OFFSET(Player, credits, 0x76C); GDL_OFFSET(Player, level, 0x7A0);
GDL_OFFSET(Player, xp, 0x7A4); GDL_OFFSET(Player, xp_next, 0x7A8); GDL_OFFSET(Player, gold, 0x7B0);
GDL_OFFSET(Player, resp_7c8, 0x7C8); GDL_OFFSET(Player, resp_7cc, 0x7CC); GDL_OFFSET(Player, resp_7d0, 0x7D0);
GDL_OFFSET(Player, exit_7e4, 0x7E4); GDL_OFFSET(Player, screen_x, 0x830); GDL_OFFSET(Player, screen_y, 0x834);
GDL_OFFSET(Player, held, 0x838); GDL_OFFSET(Player, exit_base, 0x840); GDL_OFFSET(Player, exit_top, 0x844);
GDL_OFFSET(Player, target, 0x850); GDL_OFFSET(Player, action_class, 0x87C); GDL_OFFSET(Player, flags_88c, 0x88C);
GDL_OFFSET(Player, over_89c, 0x89C); GDL_OFFSET(Player, play_time, 0x8A4); GDL_OFFSET(Player, play_rate, 0x8A8);
GDL_OFFSET(Player, gold_got, 0x8B0); GDL_OFFSET(Player, pace_8b4, 0x8B4); GDL_OFFSET(Player, pace_8b8, 0x8B8);
GDL_OFFSET(Player, pace, 0x8C0); GDL_OFFSET(Player, kill_8cc, 0x8CC); GDL_OFFSET(Player, flash_on, 0x8F4);
GDL_OFFSET(Player, drain_time, 0x908); GDL_OFFSET(Player, drain_period, 0x90C);
/* END Player fields */

#define PLAYER_COUNT 4
#define PLAYER_STRIDE 0x964u

/* ---- globals ---- */
#define G_PLAYERS 0x8021E3F0u          /* Player[4] [C] */
#define G_GAME_STATE 0x8021CC00u      /* int: g_gameState (0x400A: type-6 locators are skipped) */
#define G_LEVEL_STATE 0x8021D16Cu       /* int32: current level; negative while loading the common items */
#define G_PLAYER_DATA 0x80226C30u      /* gaddr[4] [C]: character data loaded for each player (PlayerDataLoad), indexed by record +0x00 */
#define G_CAMERA_FREEZE2 0x8021CEA4u   /* int32 [I]: likewise */
#define G_PLAYER_FILES 0x80220AB0u     /* player files [4] [C], stride 0x3C: +0 character (-1: default model),
                                        * +0x08 model name or 0, +0x0C model, +0x10 animation tree, +0x14 model slot,
                                        * +0x18 animation buffer size (0: FileLoad), +0x20 animation file; effects model:
                                        * +0x24 model, +0x28 tree, +0x2C slot, +0x30 buffer size, +0x38 animation file */
#define PLAYER_FILES_STRIDE 0x3Cu
#define G_POWER_SHOWN 0x8021CD1Cu      /* float [C]: amount of the last shown power-up (flags 0x8) */
#define G_GAME_MODE 0x8021D494u        /* int32 [I]: 3 = experience of kinds other than -2 counts five times */
#define G_IT_PLAYER 0x8021CD14u       /* int32 [C]: player owning G_IT_BLIT, -1 none */
#define G_IT_BLIT 0x8015B538u      /* gaddr [C]: blit freed with MBFreeBlit when its owner dies */
#define G_PLAYERS_IN_GAME 0x8021CC44u  /* uint32 [C]: bit per player in the game, cleared by PlayerGameOver */
#define G_ATTRACT_STAGE 0x8021CBC0u    /* int32 [I]: below 14 the waiting-player check needs G_CHARACTER_SELECT */
#define G_CHARACTER_SELECT 0x8021CC08u /* int32 [I] */
#define G_CHAR_TABLE_A0 0x80153804u    /* int32[] [C] indexed by *arg (CharTableA, flag 0) */
#define G_CHAR_TABLE_A1 0x8015378Cu    /* int32[] [C] (flag non-zero) */
#define G_CHAR_TABLE_B0 0x801538F4u    /* int32[] [C] indexed by s16 arg+0xC4 (CharTableB, flag 0) */
#define G_CHAR_TABLE_B1 0x8015387Cu    /* int32[] [C] (flag non-zero) */

#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame (2 or 3); read as u16 too */
#define G_GAME_FLAGS 0x8021CCF0u        /* u32: bit 0 blocks the steppers */
#define G_LEVEL_MODE 0x8021CE90u         /* int: 5 and 6 rename generators "CAT" / "HEL" */
#define G_SCREEN_HEIGHT 0x8021D1F8u    /* int32 [I]: display height in lines (384 = design height) */
#define G_PAUSED 0x8021CBB4u           /* int32 [I]: g_paused */
#define G_HELP_PAUSE 0x8021D0C4u          /* int32 [I]: also stops PlayersPaceUpdate */
#define G_PACE_TABLE 0x801532F4u       /* float[] [C]: base pace per G_PACE_INDEX */
#define G_PACE_INDEX 0x8021CC60u       /* int32 [C] */
#define G_PLAYER_NAMES 0x80153320u     /* gaddr[4] [C]: names printed by the pace debug line */
#define G_DEBUG_PRINT_ON 0x80168CE4u   /* int32 [C]: 1 around the pace debug print */
#define G_PACE_RATE 0x8021CCA4u        /* float [C]: seconds of play per credit, all players */
#define G_PACE_SKILL 0x8021CC54u       /* float [C]: minutes measure per frame of play, before clamping */
#define G_PACE_DIFFICULTY 0x8021CBECu  /* float [C]: 0..10 */
#define G_PACE_SPEED 0x8021CCBCu       /* float [C]: smoothed game speed */
#define G_PACE_SPEED_INV 0x8021CC48u   /* float [C]: 1 / G_PACE_SPEED (10 when it is at most 0.1) */
#define G_PACE_FIXED 0x8021D4A0u       /* int32 [C]: > 0 keeps the speed at 1 */
#define STR_PACE_FMT 0x801276A8u       /* "%d:%02d %3.1f" */
#define G_PLAYER_PATH 0x8015B540u      /* char[] [C]: path built by the loaders */
#define STR_CHAR_DIRS 0x801270A8u      /* char[4] per character [C]: "war", "val", ... */
#define G_COLOUR_NAMES 0x80152DECu     /* gaddr[8] [C]: colour (file) names per slot */
#define G_DEFAULT_DIRS 0x80152F40u     /* gaddr[] [C]: directories of the default model */
#define G_LOWRES 0x8021CC7Cu    /* int32 [C]: 1 = low-resolution display; also the index into G_DEFAULT_DIRS */
#define G_LEVELLED_MODELS 0x80152F00u  /* int32 per character [C]: non-zero: models per ten levels */
#define STR_PLAYERS_FMT 0x801274B0u    /* "players/%s/%s" */
#define STR_PLAYERS_LEVEL_FMT 0x8012749Cu /* "players/%s/%s%d0" */
#define STR_PLAYERS_ANIM_FMT 0x801274DCu /* "players/%s/anim" */
#define STR_ANIM_ROM 0x801274ECu       /* "anim.rom" */
#define STR_PLAYERS_SFX_FMT 0x801274F8u /* "players/%s/sfx%s" */
#define STR_PLAYER_OBJECTS_ROM 0x801274C0u /* "objects.rom" (the copy of module player; items.h STR_OBJECTS_ROM is another) */
#define STR_TEXTURES_ROM 0x801274CCu   /* "textures.rom" */
#define STR_SM_RUNE_FMT 0x8012754Cu    /* "SM_RUNE_%s_%02d" */
#define STR_RUNE_COLOURS 0x8012750Cu   /* char[4][4] [C]: "blu" "red" "yel" "gre" */
#define STR_SM_KEY_FMT 0x8012755Cu     /* "SM_KEY_%s" */
#define STR_KEY_COLOURS 0x8012752Cu    /* char[8][4] [C]: colour names of the eight key blits */
#define STR_TURBO_GLOW 0x80127568u     /* "TURBO_GLOW" */
#define STR_BTMBK_LEVL 0x80127574u     /* "BTMBK_LEVL" */
#define STR_BTMBK_GOLD 0x80127580u     /* "BTMBK_GOLD" */
#define STR_BTMBK_HELTH 0x8012758Cu    /* "BTMBK_HELTH" */
#define STR_RUNE_COUNT 0x80127598u     /* "RUNE_COUNT" */
#define STR_RUNE13 0x801275A4u         /* "RUNE13" */
#define G_PLAYER_HUD_980 0x80220980u   /* uint32[4] [C]: cleared with the HUD blits */
#define G_PLAYER_HUD_A50 0x80220A50u   /* int32[4] [C]: set to -1 with the HUD blits */
#define G_PLAYER_FILES_SIZED 0x80152F48u /* int32 [C]: 1 once PlayerLoadFiles has sized the slots */
#define G_CREATURES 0x80220BB0u /* creature records (collision.h G_CREATURES): +0x2C position, +0x9C in use, +0x2B4 s16 */
#define CREATURE_RECORD_STRIDE 0x368u
#define G_DEMO_LEVEL 0x8021D120u       /* int32 [I]: exit destination when G_CHARACTER_SELECT >= 13 */
#define G_EXIT_DEST_2 0x8021CBE8u      /* int32 [I]: exit destination in character-select state 2 */
#define G_EFFECT_TEXMOD_LIGHT 0x8021CF84u /* int32 [I]: texmod "DEATHLIGHT" */
#define G_LEVEL_INFO 0x80154624u       /* gaddr [C]: current level record, name at +8 */
#define STR_LEVEL_B5 0x801276B8u       /* "B5" */
#define G_MAGIC_COLOUR_NEXT 0x80153334u /* int32 [C]: counter giving casts without a colour the next of four */
#define G_EFFECTS 0x8022D610u   /* effect records [C], stride 0xD8, MBNode at +0 */
#define G_PLAYER_COUNTERS_A 0x8021D440u /* uint32[4] [C]: cleared at level start */
#define G_PLAYER_COUNTERS_B 0x8021CC38u /* uint32[2] [C]: cleared at level start */
#define G_MID_BLITS 0x8021CE78u        /* gaddr[2] [C]: the S3_MID and S4_MID blits (+4: hidden byte) */
#define G_PLAYER_FLAGS_D454 0x8021D454u /* uint32 [I]: bit 0 hides the mid blits in game state 0x400A */
#define G_PLAYERS_NODE 0x8021CD10u     /* gaddr [C]: node made by PlayersLevelStart */
#define G_MB_LAYER_WORLD_P 0x8021D194u /* gaddr: G_MB_LAYER_WORLD (mb_core.h) */
#define G_IDENTITY_3X4 0x80158D60u     /* float[12] [C]: identity matrix (G_MB_IDENTITY_MATRIX), the start matrix of new nodes */
#define G_ITEM_ICON_TIMER 0x8021CD20u    /* int32 [I]: cleared at level start */
#define G_MAIN_2DE8 0x80152DE8u        /* int32 [I]: cleared at level start */
#define STR_S3_MID 0x801275ACu         /* "S3_MID" */
#define STR_S4_MID 0x801275B4u         /* "S4_MID" */
#define G_ITEMS 0x8021CDA8u           /* gaddr: Item[] */
#define ITEM_RECORD_STRIDE 0xD8u      /* item record (items.h Item): +0 definition, +0x2C position, +0xAC s16 (-1 free),
                                       * +0xB0/+0xB5 s8 taken/hidden, +0xC4 s16 definition index */
#define G_LEVEL_HEADER 0x8022BFF0u    /* +0x64 gaddr: item definitions (stride 0x50, +0 kind) */
#define G_PLAYER_NODE 0x80229470u      /* gaddr[4] [C]: MBNode shown again (flag 1) by PlayerHeldRelease */
#define G_PLAYER_TREES 0x8022AA60u     /* Atree slot per player [C], stride 0x48, freed by PlayerHeldRelease */
#define PLAYER_TREE_STRIDE 0x48u
#define G_PLAYER_HELD 0x8022AF80u      /* gaddr[4] [C]: held object (its +4 is the tree node), 0 none */
#define G_PLAYER_HELD_PARENT 0x8022AB80u /* gaddr[4] [C]: node the held object returns under */
#define G_PLAYER_HELD_FROM 0x80226C40u /* gaddr[4] [C]: node whose matrix (+0x3C) and position (+0x60) the held object takes back */
#define G_PLAYER_HELD_KIND 0x8022AF90u /* int32[4] [C]: item definition index of the tree in G_PLAYER_TREES, -1 none */
#define G_DEATH_ICON_TREE 0x8021CDC0u  /* gaddr [C]: tree set shown for pick-ups of kind 4 (items.h) */
#define G_EFFECT_TEX_GOLD 0x8021CF90u  /* gaddr [C]: flash texture of power-up flag 0x100000 ("CHROMEGOLD", effects.h) */
#define G_EFFECT_TEX_SILVER 0x8021CF98u /* gaddr [C]: flash texture of power-up flag 0x10000 ("CHROMESILVER") */
#define G_STUMP_MODE 0x8021CE70u       /* int32 [C]: with record +0x7C4 set, the weapon hand object is left alone (effects.h) */
#define G_POWER_TREE_SETS 0x80235300u  /* gaddr[4][5] [C]: tree sets of the kind-5 power-ups (low four bits of +0xF4) */
#define G_AURA_TREE_1 0x8021D0D8u      /* gaddr [C]: aura tree set of power-up flag 0x1 (under the head node) */
#define G_AURA_TREE_400 0x8021D0E0u    /* gaddr [C]: flag 0x400 (the model is hidden) */
#define G_AURA_TREE_40 0x8021D0E8u     /* gaddr [C]: flag 0x40 (on the head node +0x62C) */
#define G_AURA_TREE_20 0x8021D0ECu     /* gaddr [C]: flag 0x20 (head) */
#define G_AURA_TREE_80 0x8021D0F0u     /* gaddr [C]: flag 0x80 */
#define G_AURA_TREE_10 0x8021D0F4u     /* gaddr [C]: flag 0x10 (head) */
#define G_AURA_TREE_FW 0x8021D0F8u     /* gaddr [C]: +0xF8 flag 0x200000 while +0x228 is 14 */
#define G_PASSPORTS_ON 0x8021CC64u     /* int32 [C]: > 0: passports in use (g_passport_8021cc64) */
#define G_STAT_RANGES 0x80152EE0u      /* float[4][2] [C]: clamp of stat_scale[] (G_STAT_SCALE_RANGES of pickups_hud.h) */
#define STR_BOSSGAUNTL 0x80127218u     /* "BOSSGAUNTL" */
#define STR_RF_SHLD 0x80127224u        /* "RF_SHLD" */
#define STR_FW_SHLD 0x8012722Cu        /* "FW_SHLD" */
#define STR_L_SHLD 0x80127234u         /* "L_SHLD" */
#define STR_BOSSHORNS 0x8012723Cu      /* "BOSSHORNS" */
#define STR_BOSSMASK 0x80127248u       /* "BOSSMASK" */
#define STR_HEAD_HALO 0x80127254u      /* "HEAD_HALO" */
#define STR_HEAD_XRAY 0x80127260u      /* "HEAD_XRAY" */
#define STR_BOSSGAUNTR 0x8012726Cu     /* "BOSSGAUNTR" */
#define STR_SUPERXBOW 0x80127278u      /* "SUPERXBOW" */
#define STR_HAMMER_HD 0x80127284u      /* "HAMMER_HD" */
#define STR_DEATH_ARC 0x80127290u      /* "DEATH_ARC" */
#define STR_IT_SIGN 0x8012729Cu        /* "IT_SIGN" */
#define STR_MSP 0x801272A4u            /* "MSP": initials that get the larger level-99 head */
#define G_PASSPORT_MODELS 0x80152F4Cu  /* [26] [C], stride 0x24: +0 player, +4 character, +8 initials (3), +0xC second name (3),
                                        * +0x10 model colour name, +0x20 non-zero: only with passports >= 2 */
#define G_WEAPONS_TREE 0x8021CD90u     /* gaddr [C]: "weapons" tree file (effects.h); 0: no missiles or held weapon */
#define G_WEAPONS_TEXMOD 0x8021CD50u   /* gaddr [C]: model of the weapons textures (effects.h) */
#define G_CTYPE 0x80150D41u            /* uint8[] [C]: newlib _ctype_ + 1; bit 2 = lower case */
#define G_COLOUR_NAMES_UC 0x80152DFCu  /* gaddr[4] [C]: "YEL" "BLU" "RED" "GRE"... (G_COLOUR_NAMES + 0x10) */
#define G_R_WRIST_NAMES 0x80152E6Cu    /* gaddr[] per character [C]: right wrist object suffix */
#define G_L_WRIST_NAMES 0x80152E2Cu    /* gaddr[] per character [C]: left wrist object suffix */
#define G_ACTION_NAMES 0x8012C848u /* gaddr[0x7C] [C]: player action names (texmod.h) */
#define G_VBL_AT_LAST_FRAME 0x8021CBF4u /* int32 [C]: g_vblAtLastFrame, -1 after a load */
#define STR_NODE_EXISTS 0x801275BCu    /* "PLAYER OBJ NODE EXISTS BEFORE LOAD_PLAYER" */
#define STR_CHAR_NAMES_UC 0x801270E8u  /* char[4] per character [C]: "WAR", "VAL", "WIZ", ... */
#define STR_TREE_NAME_FMT 0x801275E8u  /* "%s_%s" */
#define STR_ATREE_NOT_FOUND 0x801275F0u /* "Player Atree %s not found" */
#define STR_NAME_CAT_FMT 0x8012760Cu   /* "%s%s" */
#define STR_CFGLOW_FMT 0x80127614u     /* "%sCFGLOW" */
#define STR_HEAD_FMT 0x80127620u       /* "%sHEAD" */
#define STR_DUMMY_FMT 0x80127628u      /* "%sDUMMY" */
#define STR_HANDGLOW_FMT 0x80127630u   /* "%s_HANDGLOW" */
#define STR_WEAP_HOLD 0x8012763Cu      /* "WEAP_HOLD" */
#define STR_WEAP_HD_FMT 0x80127648u    /* "WEAP_%s_HD%d" */
#define STR_BOMB 0x80127658u           /* "BOMB" */
#define STR_BOMB00 0x80127660u         /* "BOMB00" */
#define STR_SHADOWL1 0x80127668u       /* "SHADOWL1" */
#define G_DRAIN_PERIODS 0x80152EACu    /* uint8[4] [C]: health drain period (0, 90, 60, 30) by difficulty bits 9..10 */
#define G_MAIN_OPTIONS 0x8021CBC8u /* uint32 [I]: g_main_8021cbc8; bits 9..10 choose the drain period */
#define G_CAMERA_FREEZE_P 0x8021CF40u  /* int32 [I]: G_CAMERA_FREEZE (frame_misc.h) */
#define G_WORLD_RUNNING 0x8021CE38u    /* int32 [I]: g_world_8021ce38; 0: a started player is not placed */
#define G_ENEMY_CBD0 0x8021CBD0u       /* int32 [I]: g_enemy_8021cbd0; non-zero: a continuing player keeps the creatures around */
#define G_PLAYER_DAMAGE_MODE 0x8021D460u /* int32 [C]: 0 normal, 1 no damage taken (healing still counts), >= 3 nothing happens */
#define G_WORLD_CE9C 0x8021CE9Cu       /* int32 [I]: g_world_8021ce9c; non-zero: players take no damage */
#define G_BOSS_CREATURE 0x8021D164u    /* int32 [I]: creature number of the boss, -1 none */
#define G_BOSS_FIGHT 0x8021D168u       /* int32 [I]: g_boss_camera_8021d168; non-zero: damage is summed per player */
#define G_BOSS_DAMAGE 0x80237AB0u      /* float[4] [C]: damage taken during the boss fight */
#define G_GAME_TIME_MS 0x8021CF60u     /* uint32 [C]: g_gameTimeMs; bit 0 picks the 50-health message */
#define G_DROP_POINT 0x80220A60u       /* float[3] [C]: position where the last player left (G_LOCATOR7_POS_A) */
#define STR_KEY 0x801271A0u            /* "KEY" */
#define STR_KEYRING 0x801276A0u        /* "KEYRING" */
#define G_DEBUG_CAMERA 0x8021CED0u     /* int32 [I]: g_camera_8021ced0; non-zero: the debug camera holds the players */
#define G_CUR_CAMERA_SEL 0x8021CF04u   /* int32 [C]: g_curCamera: 1 follows player 0 under the transmitter, else 0 */
#define G_TRANSMITTER_ALL 0x8021CEF0u  /* int32 [I] */
#define G_PLAYERS_LOCKED 0x8021CC88u   /* int32 [C]: set by a waiting player without switches 0xAA, or late in the character select */
#define G_PLAYER_SWITCHES 0x8021D6F0u  /* uint32[4] [C]: switch bits of each player (0xAA tested) */
#define G_PLAYER_SELECT_FLAGS 0x8021D790u /* uint32[4] [C]: 0xE00 pressed during the count-downs, 0x100 cleared by a continue */
#define G_PLAYER_D710 0x8021D710u      /* uint32[4] [C]: cleared by a continue */
#define G_CAMERA_CEE0 0x8021CEE0u      /* int32 [C] */
#define G_CAMERA_CEE8 0x8021CEE8u      /* int32 [C] */
#define G_CAMERA_CEB0 0x8021CEB0u      /* int32 [C] */
#define G_CAMERA_CF08 0x8021CF08u      /* int32 [C] */
#define G_CAMERA_CEFC 0x8021CEFCu      /* int32 [C]: cleared when CEE0 is 0 and CF08 not positive */
#define G_TRANSMITTER_CT 0x8021CEC8u   /* debug line values */
#define G_TRANSMITTER_C1 0x8021CEDCu
#define G_TRANSMITTER_C2 0x8021CEACu
#define G_TRANSMITTER_RATIO 0x8021CF30u /* float */
#define STR_TRANSMITTER_FMT 0x801276BCu /* "TRANSMITTER: CT=%02X, C1=%02X, C2=%02X, RATIO=%4.2f" */
#define G_SELECT_MINUTES 0x8021D050u   /* int32 [C]: longest count-down shown in the character select (minutes) */
#define G_SELECT_SECONDS 0x8021D054u   /* int32 [C]: and its seconds */
#define G_CONTINUE_HEALTH 0x8021CC2Cu  /* int32 [C]: a waiting player below this health is offered a continue */
#define G_CONTINUES 0x8021CBBCu        /* int32 [C]: continues taken */
#define G_CONTINUES_B 0x8021CBE4u      /* int32 [C]: likewise (second counter) */
#define G_TEXT_LANGUAGE 0x8021CBFCu    /* int32 [I]: 1 selects font 4 for the continue text */
#define G_HUD_NUMBER_X_P 0x80152ED8u   /* uint16[4] [C]: G_HUD_NUMBER_X (pickups_hud.h) */
#define G_HUD_TEXT_COLOURS 0x80152EB0u /* uint32[4] [C]: colour of each player's HUD text */
#define G_PICKUP_TURN 0x80153330u      /* int32 [C]: rotating first player of the pick-up use */
#define G_AURA_SETS 0x80235390u        /* gaddr[2] per character [C]: aura animation sets (level 30, level 80) */

/* ---- character data of a player (G_PLAYER_DATA entry) ---- */
#define CHR_STAT0_MIN 0x24u /* float pairs (min, max) of stats[0..3] */
#define CHR_STAT0_MAX 0x28u
#define CHR_STAT3_MIN 0x2Cu
#define CHR_STAT3_MAX 0x30u
#define CHR_STAT1_MIN 0x34u
#define CHR_STAT1_MAX 0x38u
#define CHR_STAT2_MIN 0x3Cu
#define CHR_STAT2_MAX 0x40u
#define CHR_POWER_SCALE 0x54u /* float [C]: multiplies every power-up amount */

/* ---- object record fields read here (collision.h describes the record) ---- */
#define OBJ_FLAGS 0x10u   /* uint32 */
#define OBJ_PARENT 0x18u  /* gaddr */
#define OBJ_NODE 0x28u    /* gaddr */

/* ---- original routines called through the bridge ---- */
#define FN_STAT_ADD_D4 0x8001A448u      /* PlayerStatAddD4(player, delta) (module pickups_hud) */
#define FN_STAT_ADD_D8 0x8001A494u
#define FN_STAT_ADD_DC 0x8001A4E0u
#define FN_STAT_ADD_E0 0x8001A52Cu
#define FN_STAT_SCALE0 0x8001A578u      /* float StatScale0(float) */
#define FN_STAT_SCALE1 0x8001A5A4u
#define FN_STAT_SCALE2 0x8001A5D0u
#define FN_STAT_SCALE3 0x8001A5FCu
#define FN_PLAYER_FLOOR_ATTACH 0x80019B90u /* PlayerFloorAttach(player, offset) */
#define FN_POPUPS_CLEAR_PLAYER 0x80019D88u /* PickupPopupsClearPlayer(player) */
#define FN_PLAYER_DATA_LOAD 0x80038DD8u /* PlayerDataLoad(character, arg, 0) */
#define FN_ITEM_EFFECTS_43730 0x80043730u /* int item_effects_80043730(player record) */
#define FN_SOUND_498DC 0x800498DCu      /* game_sound_800498dc(player) */
#define FN_SOUND_4BAE8 0x8004BAE8u      /* game_sound_8004bae8(player, -1): experience lost */
#define FN_STAT_END_GAME 0x8006159Cu    /* StatEndGame(player, credits) */
#define FN_PASSPORT_64A8C 0x80064A8Cu   /* passport_80064a8c(record, 1) */
#define FN_PASSPORT_65048 0x80065048u   /* int passport_80065048(record) */
#define FN_TEXANIMS_TICK 0x8006F010u    /* AnimFileTexAnimsTick(tree) */
#define FN_EFFECT_SET_PARENT 0x80074B48u /* EffectSetParent(effect, object) */
#define FN_COLL_759D4 0x800759D4u       /* gaddr collision_800759d4(0, player) */
#define FN_MISSILE_EVENT 0x8008B014u    /* missiles_8008b014(event, player, position) */
#define FN_MB_FREE_BLIT 0x800AD738u     /* MBFreeBlit(blit) */
#define FN_BK_RUNESTONE 0x80021FE0u     /* select_screens_BkRuneStone_1fe0(player, 0) */
#define FN_GRID_QUERY_BEGIN 0x80079BD8u /* CollGridObjectQueryBegin(position, radius bits) */
#define FN_GRID_QUERY_NEXT 0x80079CACu  /* int CollGridObjectQueryNext(): next item number, -1 at the end */
#define FN_SQRTF 0x801170E4u            /* library sqrtf: called only when the sqrt instruction returned a NaN */
#define FN_ATREE_FREE_TREE 0x8006E0BCu  /* AtreeFreeTree(gaddr *slot) */
#define FN_ATREE_BUILD 0x8006D7A0u      /* gaddr AtreeBuild(set, slot, 0, flags) */
#define FN_ATREE_UPDATE 0x8006E548u     /* AtreeUpdate(slot, a, b) */
#define FN_MB_NODE_REPARENT 0x800ABAF0u /* MBNodeReparent(node, parent) */
#define FN_MB_NODE_SET_TRANSPARENCY 0x800AC3E8u /* MBNodeSetTransparency(node, transparency, recurse) */
#define FN_MB_NODE_SET_FLAGS 0x800AC748u   /* MBNodeSetFlags(node, mask, recurse) */
#define FN_MB_NODE_CLEAR_FLAGS 0x800AC7F8u /* MBNodeClearFlags(node, mask, recurse) */
#define FN_MAT_COPY3X3 0x800C6200u      /* MatCopy3x3(src, dst) */
#define FN_SOUND_4B07C 0x8004B07Cu      /* game_sound_8004b07c(character): size-change sound */
#define FN_MB_NODE_SET_BRIGHTNESS 0x800AC5F8u /* MBNodeSetBrightness(node, brightness, recurse) */
#define FN_MB_NODE_SET_TEX_OVERRIDE 0x800AC53Cu /* MBNodeSetTexOverride(node, sel, override, recurse) */
#define FN_FLASH_EFFECT_STEP 0x800764DCu /* int FlashEffectStep(state, node, guard) */
#define FN_TEXT_PRINTF_SCALED 0x8004C250u /* TextPrintfScaled(x, y, font, colour, scale, fmt, ...) */
#define FN_SOUND_HEARTBEAT 0x80049990u  /* game_sound_80049990(player): low-health heartbeat */
#define FN_MAIN_16888 0x80016888u      /* float main_80016888(void): base pace */
#define FN_DEBUG_PRINT_AT 0x800C3F74u  /* game_services_800c3f74(name, line, fmt, ...): debug print */
#define FN_SPRINTF 0x8011BA20u         /* int sprintf(char *, const char *, ...) */
#define FN_MBOX_LOAD_MODEL 0x800A7168u /* gaddr MBOX_LoadModel(path, slot, 0, 0, old) */
#define FN_FILE_LOAD_INTO 0x800C4F8Cu  /* game_services_800c4f8c(dir, name, size, buffer): load into a buffer */
#define FN_FILE_LOAD 0x800C5228u       /* gaddr FileLoad(dir, name) */
#define FN_ATREE_ALLOC 0x8006DB20u     /* gaddr AtreeAlloc(anim file, model, old) */
#define FN_MB_REMOVE_NODE 0x800AB924u  /* MBRemoveNode(node, recurse) */
#define FN_PSYS_REMOVE_ALL 0x80019C34u /* PlayerPsysRemoveAll(record) (module pickups_hud) */
#define FN_EFFECTS_KILL_ATTACHED 0x80071E60u /* EffectsKillAttached(node, 1, player) */
#define FN_DEBUG_PRINTF 0x800C4784u    /* DebugPrintf(fmt, ...) */
#define FN_PLAYER_DATA_UNLOAD 0x80038F78u /* PlayerUnload_helper_8f78(player) */
#define STR_NODE_HAS_KIDS 0x80127674u  /* "PLAYER OBJ NODE HAS KIDS AFTER ATREEDELETE" */
#define FN_CREATURE_QUERY_BEGIN 0x80079A24u /* CollGridCreatureQueryBegin(position, radius bits) */
#define FN_CREATURE_QUERY_NEXT 0x80079AF8u  /* int CollGridCreatureQueryNext(): next creature number, -1 at the end */
#define FN_CREATURE_DAMAGE 0x80027220u /* enemy_80027220(creature, amount, -1, 0, 0, 0, 0) */
#define FN_SOUND_EXIT 0x8004B48Cu      /* game_sound_8004b48c(position): exit sound */
#define FN_WORLD_F198 0x8004F198u      /* int world_8004f198(1): next level */
#define FN_WORLD_F2B8 0x8004F2B8u      /* int world_8004f2b8(1) */
#define FN_FLASH_STATE_INIT 0x80076560u /* FlashStateInit(state, base, period, rate, repeats) */
#define FN_STRCMP 0x8011BDC4u          /* strcmp */
#define FN_MISSILE_OWNER 0x8008D1D0u   /* int missiles_8008d1d0(flags): player the cast belongs to */
#define FN_MAGIC_BEAM 0x800756F8u      /* collision_800756f8(start, step, 100, area, strength, flags, player, colour + 7) */
#define FN_MAGIC_RING 0x80075890u      /* int collision_80075890(0, area, strength, flags, player): effect number */
#define FN_MAGIC_BLAST 0x80075600u     /* collision_80075600(pos, area, strength, flags, player) */
#define FN_SOUND_MAGIC 0x80049B90u     /* game_sound_80049b90(colour, pos, ring) */
#define FN_MB_ADD_BLIT_BY_NAME 0x800ADA2Cu /* gaddr MBAddBlitByName(name, x, y) */
#define FN_MB_NEW_NODE 0x800AB7B8u     /* gaddr MBNewNode(parent, matrix, 1) */
#define FN_POPUPS_RESET 0x80019C90u    /* PickupPopupsReset() (module pickups_hud) */
#define FN_PLAYER_DATA_OPEN 0x80038C44u /* PlayerDataOpen() */
#define FN_PLAYER_UNLOAD 0x8001E5D8u    /* PlayerUnload(player) (this module) */
#define FN_MB_SPHERE_IN_VIEW 0x800A48F0u /* int MBSphereInView(pos, radius) */
#define FN_ITEM_RANDOM 0x8003A8B8u     /* uint ItemRandom(salt, range, advance) (module items) */
#define FN_MAT_COPY3X4 0x800C61B8u     /* MatCopy3x4(src, dst) */
#define FN_SOUND_PREVIEW 0x80049A98u   /* game_sound_80049a98(player): a pick-up is shown above the player */
#define FN_MBOX_FIND_OBJECT_QUIET 0x800A6A3Cu /* gaddr MBOX_FindObjectQuiet(name) */
#define FN_MB_SET_OBJECT 0x800A263Cu   /* MBSetObject(node, object) */
#define FN_MB_NEW_OBJECT_NODE 0x800A26DCu /* gaddr MBNewObjectNode(object, 0, parent, flags) */
#define FN_MB_NEW_OBJECT_NODE_BY_NAME 0x800A6BC0u /* gaddr MBNewObjectNodeByName(name, 0, parent, flags) */
#define FN_SINF 0x80116C4Cu            /* library sinf */
#define FN_SOUND_DEATH_ARC 0x80047B1Cu /* game_sound_80047b1c(position, player): the death arc starts */
#define FN_SOUND_47B94 0x80047B94u     /* game_sound_80047b94(): the death arc ends */
#define FN_SOUND_4B02C 0x8004B02Cu     /* game_sound_8004b02c(player): power-up 0x400 ends */
#define FN_SOUND_4B0F4 0x8004B0F4u     /* game_sound_8004b0f4(player): power-up 0x1 ends */
#define FN_MBOX_FIND_OBJECT 0x800A67B8u /* int MBOX_FindObject(name, model, model, mode) */
#define FN_MBOX_FIND_TEXTURE 0x800A6CE8u /* gaddr MBOX_FindTexture(name, 0, model, model, 1) */
#define FN_MB_TEXTURE_RECORD 0x800A56C8u /* gaddr MBTextureRecord(texture) */
#define FN_MB_TEXTURE_RECORD_SET 0x800A574Cu /* MBTextureRecordSet(texture, record) */
#define FN_ATREE_NODE_FIND_BY_OBJECT 0x8006E110u /* gaddr *AtreeNodeFindByObject(tree, object) */
#define FN_ATREE_BUILD_FROM_FILE 0x8006DD4Cu /* gaddr AtreeBuildFromFile(file, name, slot, path, flags) */
#define FN_FATAL_ERROR 0x800C486Cu     /* FatalError(fmt, ...) */
#define FN_STRCPY 0x8011BE04u          /* strcpy */
#define FN_STRNCPY 0x8011C1F0u         /* strncpy */
#define FN_STRNCMP 0x8011C198u         /* strncmp */
#define FN_MISSILE_LOAD_PLAYER 0x8008B8E8u /* MissileLoadPlayer(record) */
#define FN_PSYS_PUSH_FIRST 0x80019BF0u /* PlayerPsysPushFirst(record) (module pickups_hud) */
#define FN_SLOTS_CLEAR 0x8001A628u     /* PlayerSlotsClear(record) (module pickups_hud) */
#define FN_SLOTS_DROP_KIND9 0x8001A688u /* PlayerSlotsDropKind9(record) (module pickups_hud) */
#define FN_PLAYER_START_POINT 0x800384B8u /* effects_tables_HirokoKoike_84b8(player): puts the player at its start point */
#define FN_MAT_FROM_ANGLES 0x800C79F4u /* MatFromAngles(out, angles) */
#define FN_MISSILE_DAMAGE_ADJUST 0x8008D234u /* missiles_8008d234(&amount, &flags, record +0xF8, stat_scale[1] bits) */
#define FN_RAGE_BURST 0x80075B58u      /* collision_80075b58(player, strength): rage paid for a hit */
#define FN_IOASIC_22A0 0x800D22A0u     /* ioasic_800d22a0(player bit) (IOASIC) */
#define FN_IOASIC_1C5C 0x800D1C5Cu     /* int ioasic_800d1c5c(void) (IOASIC) */
#define FN_IOASIC_1D08 0x800D1D08u     /* int ioasic_800d1d08(1) (IOASIC): bits 16.. tested */
#define FN_SOUND_WARNING 0x80048510u   /* game_sound_80048510(level, player): health warning 0..3 */
#define FN_SOUND_HURT 0x80048D9Cu      /* game_sound_80048d9c(player) */
#define FN_SOUND_HURT3 0x80048E78u     /* game_sound_80048e78(player) */
#define FN_SOUND_BURN 0x800490CCu      /* game_sound_800490cc(player): damage with flag 0x800 */
#define FN_SOUND_GRUNT 0x80049864u     /* game_sound_80049864(player, kind) */
#define FN_ITEM_ADD_BY_NAME 0x8003D50Cu /* gaddr ItemAddByName(1, 2, name, matrix) (module items) */
#define FN_LEVEL_LOGIC_24170 0x80024170u /* level_logic_80024170(player) */
#define FN_PASSPORT_64034 0x80064034u  /* passport_80064034(record) */
#define FN_PASSPORT_640EC 0x800640ECu  /* passport_800640ec(record) */
#define FN_SOUND_484D8 0x800484D8u     /* game_sound_800484d8(player) */
#define FN_MISSILES_B6F8 0x8008B6F8u   /* missiles_8008b6f8() */
#define FN_MAT_ROTATE_VEC 0x800C6E98u  /* MatRotateVec(matrix, in, out) */
#define FN_LEVEL_LOGIC_23F04 0x80023F04u /* level_logic_80023f04(player or -1) */
#define FN_DEBUG_LINE 0x800C41B8u      /* game_services_800c41b8(x, y, fmt, ...): debug text line */
#define FN_VIEW_WORLD_TO_SCREEN_F 0x80061350u /* ViewWorldToScreenF(view, &x, &y, position) */
#define FN_EFFECTS_380E0 0x800380E0u   /* effects_tables_800380e0(record) */
#define FN_SOUND_487FC 0x800487FCu     /* game_sound_800487fc(player) */
#define FN_ITEM_NEARBY_MILESTONES 0x8003B28Cu /* ItemNearbyMilestones(record) (module items) */
#define FN_ITEM_EFFECTS_3EF8 0x80043EF8u /* item_effects_Brid_3ef8(position) */
#define FN_EFFECTS_33D14 0x80033D14u   /* effects_tables_Pojobody1He_3d14(record) */
#define FN_ENEMY_3168C 0x8003168Cu     /* enemy_8003168c(record) */
#define FN_HUD_DRAW_PLAYER_NUMBER 0x8001A1D8u /* HudDrawPlayerNumber(player, number) (module pickups_hud) */
#define FN_PASSPORT_6594C 0x8006594Cu  /* int passport_8006594c(player) */
#define FN_PASSPORT_65B98 0x80065B98u  /* passport_80065b98(player) */
#define FN_PASSPORT_66048 0x80066048u  /* int passport_80066048(player) */
#define FN_PASSPORT_64B20 0x80064B20u  /* passport_80064b20(record) */
#define FN_PASSPORT_642F4 0x800642F4u  /* passport_800642f4(record) */
#define FN_CHARSEL_83CFC 0x80083CFCu   /* character_select_80083cfc(player, 1 or 2) */
#define FN_MB_BG_MODEL_PLUS_ONE 0x800A78F8u /* int MBBGModelPlusOne() */
#define FN_IOASIC_1E90 0x800D1E90u     /* int ioasic_800d1e90(1) (IOASIC): a credit was taken */
#define FN_SOUND_4B270 0x8004B270u     /* game_sound_8004b270() */
#define FN_SOUND_4B29C 0x8004B29Cu     /* game_sound_8004b29c(player) */
#define FN_HISCORE_62158 0x80062158u   /* hiscore_80062158(player) */
#define FN_STATS_18EAC 0x80018EACu     /* int stats_screens_80018eac(player) */
#define FN_DRAW_STRING_TEXT_M_LINES 0x8004CA04u /* DrawStringTextMLines(x, y, font, 1, colour, text, ...) */
#define FN_ITEM_EFFECTS_41D70 0x80041D70u /* item_effects_Pineapple_1d70(record) */
#define FN_SOUND_4AF80 0x8004AF80u     /* game_sound_8004af80(mode, position) */
#define FN_POPUPS_UPDATE 0x80019E64u   /* PickupPopupsUpdate() (module pickups_hud) */
#define FN_SOUND_47E14 0x80047E14u     /* game_sound_80047e14() */
#define FN_MB_ADD_BLIT 0x800AD79Cu     /* gaddr MBAddBlit(node, texture, x, y, width, height) */
#define FN_MB_FIND_TEXTURE_MODE 0x800A6E94u /* gaddr MBOX_FindTextureMode(name, 0, 1) */
#define FN_FILE_SIZE 0x800C5354u       /* int FileSize(dir, name) */
#define FN_FILE_EXISTS 0x800C52A4u     /* int FileExists(dir, name) */
#define FN_ALLOC_C54A0 0x800C54A0u     /* gaddr game_services_800c54a0(bytes): buffer of a player file slot */

static inline Player *PlayerAt(int32_t index) { return GPTR(Player, G_PLAYERS + (uint32_t)index * PLAYER_STRIDE); }
static inline gaddr PlayerAddr(int32_t index) { return G_PLAYERS + (uint32_t)index * PLAYER_STRIDE; }

/* player.c: queries and small updates */
void PlayerPowerAdd(gaddr player, int32_t kind, float time, uint32_t flags, float scale); /* 0x8001A6C4 */
void PlayerPowerUse(gaddr player, int32_t kind, uint32_t mask, float dt);               /* 0x8001A8DC */
int32_t PlayerFileTexmod(int32_t index);                 /* 0x8001C2E4 */
void PlayerCopy(gaddr src, gaddr dst);                   /* 0x8001D244 */
void PlayerFilesTexmodsAdd(int32_t index);               /* 0x8001D280 */
void PlayerFilesTexAnimsTick(int32_t index);             /* 0x8001D2D8 */
void PlayerStatsInit(gaddr player);                      /* 0x8001DEF0 */
void PlayerStatsReload(gaddr player);                    /* 0x8001DF84 */
void PlayerGetPos(int32_t index, gaddr out);             /* 0x8001E87C */
void PlayerGetDir(int32_t index, gaddr out);             /* 0x8001E8C0 */
void PlayerDie(int32_t index);                           /* 0x8001E904 */
void PlayerGameOver(int32_t index);                      /* 0x8001E9A4 */
int32_t PlayerOtherOnSolidTarget(int32_t index, gaddr target); /* 0x8001F4BC */
int32_t PlayerCameraTargetIndex(void);                   /* 0x8001F52C */
int32_t PlayersAnyAlive(void);                           /* 0x8001F5D4 */
int32_t PlayersWaitingCommon(void);                      /* 0x8001FB18 */
int32_t PlayerIsJoining(int32_t index);                  /* 0x8001FFA8 */
int32_t PlayerOthersActive(int32_t index);               /* 0x8001FFE0 */
int32_t CharTableA(gaddr record, int32_t flag);          /* 0x80021A10 */
int32_t CharTableB(gaddr record, int32_t flag);          /* 0x80021A4C */
void PlayerAddGold(int32_t index, int32_t delta);        /* 0x80021A88 */
int32_t LevelXpStep(int32_t level);                      /* 0x80021B20 */
int32_t LevelXp(int32_t level);                          /* 0x80021B48 */
int32_t LevelFromXp(int32_t xp);                         /* 0x80021BA4 */
int32_t PlayerXpAdd(gaddr player, int32_t delta);        /* 0x80021BF4 */
int32_t PlayerXpGain(int32_t index, int32_t amount, int32_t kind); /* 0x80021D38 */
int32_t PlayerLevelsAdd(int32_t index, int32_t levels);  /* 0x80021F00 */
int32_t PlayerStateCode(int32_t index);                  /* 0x80021F94 */

/* player_load.c */
gaddr PlayerDefaultModelLoad(int32_t index);             /* 0x8001D328 */
gaddr PlayerModelLoad(int32_t index, gaddr player, int32_t colour, gaddr name, gaddr files); /* 0x8001D3DC */
gaddr PlayerModelsLoad(int32_t index, gaddr player, int32_t colour, gaddr name); /* 0x8001D5B8 */
void PlayerUnload(int32_t index);                        /* 0x8001E5D8 */
void PlayerReload(int32_t index);                        /* 0x8001E7E4 */
void PlayersLevelStart(void);                            /* 0x8001CFB0 */
void PlayerLoad(int32_t index, gaddr rec);               /* 0x8001D6E4 */

/* player_start.c */
void PlayerStart(int32_t index, int32_t mode);           /* 0x8001E094 */
void PlayerLeave(int32_t index);                         /* 0x8001EA64 */

/* player_update.c */
int32_t PlayerHealthTick(gaddr player, int32_t heartbeat); /* 0x8001FBE0 */
void PlayerFlashUpdate(gaddr player);                    /* 0x800200AC */
void PlayerDrawInitials(gaddr player);                   /* 0x800201A8 */
void PlayersPaceUpdate(void);                            /* 0x8001F62C */
void PlayerExitTick(gaddr player, int32_t dest);         /* 0x8001FD2C */

/* player_files.c */
void PlayerLoadFiles(void);                              /* 0x8001C304 */
void PlayerFileSlotsAlloc(void);                                /* 0x8001C680 */

/* player_powers.c */
void PlayerPowersUpdate(gaddr player);                   /* 0x8001B554 */

/* player_damage.c */
int32_t PlayerDamage(int32_t index, float amount, int32_t sound, uint32_t flags, gaddr vec); /* 0x8001EC5C */

/* player_main.c */
int32_t PlayerUpdate(void);                              /* 0x80020280 */

/* player_hud.c */
void PlayerHudBlitsCreate(int32_t index);                /* 0x8001C880 */

/* player_attach.c */
int32_t PlayerNearestPickup(gaddr player);               /* 0x8001A980 */
void PlayerHeldRelease(int32_t index);                   /* 0x8001AAF8 */
void PlayerPickupPreview(gaddr player);                  /* 0x8001AC08 */
int32_t PlayerTreeEnsure(gaddr slot, gaddr set, gaddr parent, uint32_t flags); /* 0x8001B078 */
void PlayerAuraUpdate(gaddr player);                     /* 0x8001B14C */
void PlayerSizeUpdate(gaddr player, int32_t allow_big, uint32_t flags); /* 0x8001B434 */
void PlayerClearCreaturesNear(gaddr pos);                /* 0x8001D118 */
void PlayerMagicAttack(int32_t index, gaddr pos, float power, uint32_t flags, int32_t kind); /* 0x800216D0 */

#endif
