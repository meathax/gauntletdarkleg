/* Module world (0x8004CE88 .. 0x800527F4): the world (level geometry) of the current level, the realm and
 * level tables, level fog, and a few per-frame helpers that the linker placed here.
 *
 * Data:
 * - the world file "worlds.rom" (G_WORLD_FILE, loaded by WorldFileLoad) holds the world objects: records of
 *   0x3C bytes (WorldObj), a tree linked by object indices (+0x2C next sibling, +0x2E first child); the
 *   started world keeps their base in G_WORLD_OBJS;
 * - two marker nodes (G_WORLD_NODE_A / _B) are shown or hidden by the debug display toggle (G_WORLD_SHOW);
 * - the realm table (G_REALMS: 13 records of 0x2C bytes; G_REALM the current index) and the world data
 *   (G_WORLD_DATA: +0x16 current level index, +0x18 level count, +0x1C levels of 0x80 bytes; G_LEVEL_INFO the
 *   current level record);
 * - the level header G_LEVEL_HEADER (0x8022BFF0): +0x7C animation file of the world, +0x80 its model set.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use elsewhere or from the data. */
#ifndef GDL_GAME_WORLD_H
#define GDL_GAME_WORLD_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- world objects (records of 0x3C bytes in the world file) ---- */
typedef struct WorldObj {
    char name[0x10];      /* +00 [C] name (compared with strcmp) */
    uint32_t flags;       /* +10 [C] OR-ed along a list by WorldObjListFlags; 0x10000000: effect spawned */
    uint32_t pad_14;      /* +14 */
    gaddr next;           /* +18 [C] next record of a flag list (WorldObjListFlags) */
    uint8_t pad_1c[0x0C]; /* +1C */
    gaddr node;           /* +28 [C] MBNode of the object */
    int16_t sibling;      /* +2C [C] index of the next sibling, -1: none */
    int16_t child;        /* +2E [C] index of the first child, -1: none */
    uint8_t pad_30[0x0C]; /* +30 */
} WorldObj;
_Static_assert(sizeof(WorldObj) == 0x3C, "WorldObj size");

/* ---- realm records (13 at G_REALMS) ---- */
typedef struct GameRealm {
    int32_t id;           /* +00 [C] realm id, high byte of a level code (id << 8 | level) */
    char name[0x0B];      /* +04 [I] "castle", "mount", "desert", ... */
    int8_t letter;        /* +0F [C] level-name letter ('A', 'B', 'C', ...) */
    int32_t open;         /* +10 [C] non-zero: the realm can be entered (next / previous realm search) */
    int32_t last_level;   /* +14 [C] last level of the realm (previous-level search), -1: none */
    int32_t bonus;        /* +18 [C] added to G_REALM_BONUS_BASE by WorldRealmBonusSet */
    uint8_t pad_1c[0x10]; /* +1C [I] "powerups" */
} GameRealm;
_Static_assert(sizeof(GameRealm) == 0x2C, "GameRealm size");
#define REALM_COUNT 13

/* ---- globals ---- */
#define G_WORLD_NODE_B 0x8021CE18u   /* gaddr [C]: second marker node (shown in display modes 1 and 3) */
#define G_WORLD_OBJS_B 0x8021CE1Cu   /* gaddr [C]: object base of the second world (collision world) */
#define G_WORLD_NODE_PARENT 0x8021CE24u /* gaddr [C]: node under which WorldPsysCreate puts its systems */
#define G_WORLD_NODE_A 0x8021CE28u   /* gaddr [C]: first marker node (shown in display modes 2 and 3) */
#define G_WORLD_FILE_B 0x8021CE2Cu   /* gaddr [C]: second world file (collision world), 0: none */
#define G_WORLD_OBJS 0x8021CE34u     /* gaddr [C]: WorldObj records of the started world */
#define G_WORLD_FILE 0x8021CE38u     /* gaddr [C]: world file "worlds.rom", 0: none */
#define G_LEVEL_CODE_DEFAULT 0x8021D450u /* int32 [C]: level code returned without world data */
#define G_WORLD_SHOW 0x80191DB4u     /* int32 [C]: debug display mode of the two worlds (1, 2, 3) */
#define G_WORLD_ANIM_STREAM 0x80191DB0u /* gaddr [C]: stream record of the world animation file */
#define G_REALM 0x80191DF8u          /* int32 [C]: current realm index, < 0: none */
#define G_REALM_BONUS_BASE 0x8021CBDCu /* int32 [C] */
#define G_REALM_BONUS 0x8021CC60u    /* int32 [C]: G_REALM_BONUS_BASE + the realm's bonus */
#define G_REALMS 0x801543E0u         /* GameRealm[13] [C] */
#define G_REALM_TABLE_4 0x801542F8u  /* uint32[] [C]: read by WorldTable42f8 */
#define G_WORLD_DATA 0x8015461Cu     /* gaddr [C]: world data record (+4 name, +0x16 level index, +0x18 count, +0x1C levels) */
#define G_LEVEL_INFO 0x80154624u     /* gaddr [C]: current level record (+8 name, +0x60 fog) */
#define G_LEVEL_NEXT 0x80154628u     /* gaddr [C]: level record chosen by WorldLevelNextSet */
#define G_WORLD_FOG_SET 0x80154634u  /* int32 [C]: 1 after WorldSetFog */
#define G_LEVEL_HEADER 0x8022BFF0u   /* level header: +0x7C animation file of the world, +0x80 its model set */
#define G_WORLD_ANIM_FILE 0x8022C06Cu /* gaddr [C]: animation file of the world (= G_LEVEL_HEADER + 0x7C) */
#define G_WORLD_MODEL_SET 0x8022C070u /* int32 [C]: model set of the world (= G_LEVEL_HEADER + 0x80), -1: none */
#define G_WORLD_NAME_IDS 0x8022C0D0u /* int32[6] [C]: ids of the named-world table */
#define G_WORLD_NAME_RECS 0x8022C0F0u /* gaddr[6] [C]: records of the named-world table (+0x10 name) */
#define G_IDENTITY_3X4 0x80158D60u   /* float[12] [C]: identity matrix */
#define G_MB_LAYER_WORLD 0x8021D194u /* gaddr [C]: default parent of new nodes */
#define G_CTYPE_BASE 0x80150D40u          /* uint8[257] [C]: C library character classes (index c + 1; 2 = lower case) */
#define G_RUNE_BASE 0x80237B20u      /* float[3] [C]: base point of the runestone camera */
#define G_PLAYERS 0x8021E3F0u        /* player records, stride 0x964 (+0xC8 state, +0x34 position) */
#define PLAYER_SIZE 0x964u
#define G_RUNE_SCREEN_ON 0x801923BCu /* int32 [C]: set by RuneScreenFree */
#define G_RUNE_BLITS 0x80191F20u     /* gaddr[4] [C]: blits of the runestone screen */
#define G_RUNE_BLIT_4 0x80191F34u    /* gaddr [C] */
#define G_RUNE_BLITS_8 0x80191F38u   /* gaddr[8] [C] */
#define G_RUNE_TEXT 0x80191F78u      /* char[] [C]: text whose lines RuneTextLines counts */
#define G_FX_TABLE 0x8022CF30u       /* effect kinds, records of 12 bytes (+0: loaded) */
#define G_REALM_ID 0x8021CE90u       /* int32 [C]: id of the current realm (9: break effects are kind 0x42) */

#define G_WORLD_HEADER_B 0x8022BF50u /* header of the second world (WorldFileBind output) */
#define G_PLAYERS_ACTIVE 0x8021CBD0u /* int32 [C]: players playing */
#define G_GAME_STATE 0x8021CC00u     /* int32 [C]: game state (bit 0x8000: attract) */
#define G_ANIM_DT 0x8021CF5Cu        /* float [C]: frame time of the world animations (s) */
#define G_WORLD_ANIM_KEYS_A 0x8021CF68u /* uint32 [C]: copied from the world animation key header +0 */
#define G_WORLD_ANIM_KEYS_B 0x8021CF6Cu /* uint32 [C]: header +4 */
#define G_WORLD_ANIM_KEYS_C 0x8021CF64u /* uint32 [C]: header +8 */
#define G_GAME_OPTIONS 0x8021D450u   /* game options record: +0x44 int32 detail level */
#define G_DEBUG_FLAGS 0x8021D6F0u    /* uint32 [C]: 0x100 world texture override, 0x800 world flag 0x200000 */

#define G_WORLD_DATA_PATH 0x80191DB8u /* char[] [C]: "<realm>.wad" */
#define G_WORLD_DATA_DIR 0x80191E00u  /* ResDir handle of the loaded world data */
#define G_WORLD_DATA_BUF 0x80191E0Cu  /* gaddr [C]: heap buffer for a world data file */
#define G_WORLD_DATA_BUF_SIZE 0x80154630u /* int32 [C]: its size (the largest file) */
#define G_WORLD_DATA_ID 0x80154620u   /* int32 [C]: realm id of the loaded world data, -1: none */
#define G_LEVEL_CODE_FIRST 0x8015462Cu /* int32 [C]: code of the first open realm, level 0 */
#define G_LEVEL_INDEX 0x8021CE58u     /* int32 [C]: current level index */
#define G_FIRST_NAMED_LEVEL 0x8021CE48u /* int32 [C]: first level with flags +4 */
#define G_WORLD_COUNT 0x8021CE5Cu     /* uint32 [C]: element count of the WRLD chunk */
#define G_REALM_POWERUPS 0x8021CE44u  /* gaddr [C]: +0x1C of the current realm record */
#define G_REALM_IS_12 0x8021CE68u     /* int32 [C]: 1 in realm 12 */
#define G_LEVEL_CODE 0x8021CBE8u      /* int32 [C]: code of the level loaded last */
#define G_LEVEL_COUNTDOWN_A 0x8021CE94u /* int32 [C]: set to 9 by WorldDataLoad */
#define G_LEVEL_COUNTDOWN_B 0x8021CE88u /* int32 [C]: set to 9 by WorldDataLoad */

/* ---- runestone movie screen (world_runes.c) ---- */
#define FN_LIGHTS_RESET_RS 0x8007A598u      /* void game_debug_8007a598(int): lights and timed effects reset */

#define G_RUNE_MOVIE_MODE 0x801923D8u       /* int32 [C]: 1, or 0x27 / 0x28 (the screens with their own movie); returned while done */
#define G_RUNE_MOVIE_DONE 0x801923B8u       /* int32 [C]: 1 when the movie is over (or there is none) */
#define G_RUNE_TEXT_BUF 0x80192378u         /* char[] [C]: the line being typed (the copy at G_RUNE_TEXT is the source) */
#define G_RUNE_TEXT_TIMES 0x8012B34Cu       /* int32[] [C]: movie frames at which the text lines start, -1 ends it */
#define G_TRANSITION_BLIT_RS 0x8021CC50u    /* gaddr [C]: blit whose byte +4 is set at the start */
#define G_NO_MAP_SCREEN_FLAGS 0x8021D454u   /* int32 [C] */
#define G_RUNE_CAM_PLAYER 0x801924B4u       /* int32 [C]: player the camera follows, < 0: none */
#define G_RUNE_CAM_YAW 0x801924B0u          /* float [C]: current camera yaw */
#define G_RUNE_CAM_CTX 0x8022C1A0u          /* attach context of the camera node (+4 rotation, +0x28 position) */
#define G_RUNE_YAW_RANGE 0x8021CF5Cu        /* float [C]: frame time (s); limits the yaw step */
#define G_MAP_LOADED 0x80191F68u            /* int32 [C]: the world load of the map screen has finished */
#define G_MAP_DELAY 0x80191F64u             /* int32 [C]: frames before LoadGauntWorld is first polled */
#define G_MAP_TIME 0x80191F60u              /* int32 [C]: fields since the map screen started */
#define G_MAP_COUNT 0x80191F5Cu             /* int32 [C]: fields left of the screen */
#define G_MAP_MODEL 0x80191F58u             /* int32 [C]: model set of the map textures */
#define G_MAP_GLOW 0x80191F34u              /* gaddr [C]: glow blit */
#define G_MAP_GLOW_STEP 0x80191F70u         /* int32 [C]: its transparency step per frame */
#define G_MAP_BLITS 0x80191F38u             /* gaddr[8] [C]: the dash blits */
#define G_MAP_NAME_BUF 0x80191EE0u          /* char[] [C]: texture name being built */
#define G_MAP_BUSY 0x8021CBB4u              /* int32 [C]: non-zero: the screen is not ended */
#define STR_MAP_DASH 0x8012B280u            /* "dash_%s_%d" */
#define FN_MAP_END_SOUND 0x80047888u        /* game_sound_80047888(): ends the map screen sound (sound board) */
#define G_TEXT_LANG 0x8021CBFCu             /* int32 [C]: 1 = the language with wide characters */


/* ---- level load (world_load.c) ---- */
#define G_WORLD_LOAD_STATE 0x80191DACu   /* int32 [C]: WorldFilesStreamStep state: -1 none, 0..4 */
#define G_WORLD_STREAM 0x8021CE14u       /* gaddr [C]: stream record of the file being streamed (+0x14 state) */
#define G_WORLD_BYTES 0x8021CE30u        /* int32 [C]: bytes of the world files (worlds.rom + colworlds.rom) */
#define G_WORLD_ANIM_BYTES 0x8021CE20u   /* int32 [C]: bytes of anim.rom */
#define G_WORLD_MODEL_BYTES 0x8021CE10u  /* int32 [C]: heap used by the level's model */
#define G_WORLD_ANIM_TEX 0x8022C074u     /* int32 [C]: result of the white-texture lookup (state 3) */
#define G_COLLISION_WORLDS 0x8021D490u   /* int32 [C]: non-zero: colworlds.rom is loaded */
#define G_WORLD_DIR_NAME 0x8022C090u     /* char[] [C]: copy of the level directory name */
#define G_WORLD_NAME_TYPES 0x8022C110u   /* int32[6] [C]: class of each table entry (WorldTypesBuild) */
#define G_WORLD_NAME_SLOTS 0x8022C130u   /* int32[6] [C]: id of the entry of each class (< 6), -1: none */
#define G_WORLD_LIMITED 0x8021D45Cu      /* int32 [C]: < 2: classes are reduced (2 -> 4) and low ids dropped */
#define G_ENEMY_NAMES 0x8015336Cu        /* gaddr[] [C]: names of the enemy types, indexed by id */
#define G_WORLD_REPORT 0x80191E58u       /* int32 [C]: the memory report is on */
#define G_DEBUG_DISPLAY 0x8021CCE8u      /* int32 [C]: debug display on (the report switches itself off when 0) */
#define G_WORLD_REPORT_OTHER 0x80191E5Cu /* int32 [C] */
#define G_WORLD_REPORT_NODES 0x8021CCB0u /* int32 [C] */
#define G_WORLD_REPORT_ENEMIES 0x80191E60u /* int32[6] [C]: bytes of each table entry */
#define G_WORLD_REPORT_WEAPONS 0x80191E78u /* int32 [C] */
#define G_WORLD_REPORT_ITEMS 0x80191E7Cu /* int32 [C] */
#define G_HEAP_USED 0x8021D27Cu          /* int32 [C]: bytes used in the level heap */
#define STR_WLD_COLWORLDS_ROM 0x8012AAECu /* "colworlds.rom" */
#define STR_WLD_WHITE 0x8012AB08u        /* "AAAWHITE" */
#define STR_WLD_BAD_TYPE 0x8012ACA4u     /* "Enemy type ..." (debug message, one id argument) */
#define STR_WLD_REP_OTHER 0x8012ACC8u    /* "OTHER:    %d" */
#define STR_WLD_REP_WORLD 0x8012ACDCu
#define STR_WLD_REP_NODES 0x8012ACF0u
#define STR_WLD_REP_OBJECTS 0x8012AD04u
#define STR_WLD_REP_ANIM 0x8012AD18u
#define STR_WLD_REP_ITEMS 0x8012AD2Cu
#define STR_WLD_REP_WEAPONS 0x8012AD40u
#define STR_WLD_REP_ENEMIES 0x8012AD54u
#define STR_WLD_REP_ENTRY 0x8012AD68u    /* "  %-8s %8d" */
#define STR_WLD_REP_BLANK 0x8012AD74u
#define STR_WLD_REP_TOTAL 0x8012AD8Cu
#define FN_HEAP_FREE 0x800C563Cu         /* int game_services_800c563c(void): free bytes of the level heap (size - used) */
#define FN_ENEMY_SOUNDS_LOAD 0x80049DD0u /* game_sound_Shit1close_9dd0(index, record + 8): the sounds of an enemy type */
#define FN_DEBUG_TEXT_MODE 0x800C3F58u   /* game_services_800c3f58(mode): debug text layer mode (0x1800, -1) */
#define FN_DEBUG_LINE 0x800C41B8u        /* game_services_800c41b8(column, line, format, ...): debug text line */

/* ---- strings ---- */
#define STR_WLD_WORLDS_ROM 0x8012AAE0u    /* "worlds.rom" */
#define STR_WLD_ANIM_ROM 0x8012AAFCu      /* "anim.rom" */
#define STR_LEVELS_LEVEL 0x8012ABECu  /* "levels/level%s" */
#define STR_ANIM_ROM_2 0x8012AB14u    /* "anim.rom" (second copy) */
#define STR_PCT_S_WAD 0x8012AB20u     /* "%s.wad" */
#define STR_WORLDDATA 0x8012AB28u     /* "worlddata" */
#define STR_NO_WORLD_DATA_FILE 0x8012AB34u /* "No world data file: %s" */
#define STR_NO_CAMERAS 0x8012AB4Cu    /* "World Data %s has no cameras" */
#define STR_NO_AUDIO 0x8012AB6Cu      /* "World Data %s has no audio" */
#define STR_S_NAME 0x8012AB88u        /* "S_%sNAME" */
#define STR_NO_WORLDS 0x8012AB94u     /* "Worldata with no worlds: %s" */
#define STR_NO_WORLD_DATA 0x8012ABB0u /* "No world data: %s" */
#define STR_NO_WORLD_DATA_TYPE 0x8012ABC4u /* "No world data type %d" */
#define STR_NO_VALID_WORLDS 0x8012ABDCu /* "No valid worlds" */
#define STR_DYNAMIC_PARENT 0x8012AA84u /* "World obj with dynamic parent" */
#define STR_PSYS 0x8012AAA4u          /* "PSYS" */
#define STR_PSYS_BAD_NAME 0x8012AAACu /* "World psys: bad name: %s" */
#define STR_PSYS_MAX 0x8012AAC8u      /* "World psys: %d > max %d" */

/* ---- guest routines called by this module ---- */
#define FN_FILE_LOAD 0x800C5228u      /* gaddr FileLoad(dir, name) */
#define FN_FILE_SIZE 0x800C5354u      /* int FileSize(dir, name) */
#define FN_FILE_STREAM_START 0x800C5B18u /* gaddr FileStreamStart(dir, name, offset, size, dest, callback) */
#define FN_ATREE_ALLOC 0x8006DB20u    /* AtreeAlloc(file, model set, -1) */
#define FN_ATREE_FILE_LOAD 0x8004E708u /* int world_Anim_e708(dir, gaddr *out, name, model set) */
#define FN_SPRINTF 0x8011BA20u        /* int sprintf(buf, fmt, ...) */
#define FN_EFFECT_SPAWN 0x80074F84u   /* gaddr collision_80074f84(kind, pos, 0, 0.0, 0x2B, 0, 4, 0) */
#define FN_SOUND_AT 0x8004BCB0u       /* game_sound_8004bcb0(pos) */
#define FN_FILE_EXISTS 0x800C52A4u    /* int FileExists(dir, name) */
#define FN_FILE_LOAD_INTO 0x800C4F8Cu /* int FileLoadInto(dir, name, limit, dest) */
#define FN_AUDIO_FIND_SOUND 0x80044934u /* int AudioFindSound(name, 0, 1) */
#define FN_WORLD_LOAD_START 0x80050C38u /* world_Chimera_0c38(code): start loading the level's world */
#define FN_LOAD_GAUNT_WORLD 0x80051000u /* int LoadGauntWorld(void): one step of the world load, non-zero when done */
#define FN_HEAP_ALLOC 0x800C54A0u     /* gaddr game_services_800c54a0(bytes): block from the level heap */
#define FN_DEBUG_PRINTF 0x800C4784u   /* DebugPrintf(fmt, ...) */
#define FN_FATAL_ERROR 0x800C486Cu    /* FatalError(fmt, ...) */
#define FN_MB_NEW_WORLD_PSYS 0x800BE260u /* MBNewWorldPsys(0, node, def, flags & 0x1000, obj) */
#define FN_WORLD_STREAM_CB 0x8004D7C4u /* stream callback of the world animation file (WorldStreamAdvance) */

/* ---- functions ---- */
gaddr WorldObjAttach(gaddr obj, gaddr parent);            /* 0x8004CE88 */
void WorldPsysCreate(gaddr base, gaddr obj, gaddr parent);  /* 0x8004CFF4 */
uint32_t WorldObjListFlags(gaddr obj);                     /* 0x8004D184 */
gaddr WorldFileBind(gaddr hdr, gaddr file);                /* 0x8004D1A4 */
gaddr WorldObjFindFrom(gaddr obj, gaddr name);             /* 0x8004D4E8 */
gaddr WorldObjFind(gaddr name);                            /* 0x8004D590 */
void WorldFileLoad(gaddr dir);                             /* 0x8004D5B8 */
void WorldStreamAdvance(gaddr stream);                     /* 0x8004D7C4 */
int32_t WorldModelLoadStart(gaddr dir);                    /* 0x8004D9C4 */
int32_t WorldModelLoadDone(void);                          /* 0x8004D9E8 */
int32_t WorldAnimStreamStart(gaddr dir);                   /* 0x8004DA04 */
int32_t WorldAnimStreamDone(void);                         /* 0x8004DA9C */
void WorldShowToggle(void);                                /* 0x8004DAEC */
void WorldStart(void);                                     /* 0x8004DBE8 */
void WorldMarkersCreate(gaddr parent);                     /* 0x8004DD6C */
void WorldReset(void);                                     /* 0x8004DDD8 */
uint32_t WorldAnimStep(gaddr anim, gaddr pose, gaddr keys);  /* 0x8004DE08 */
void WorldAnimsUpdate(void);                               /* 0x8004E220 */
gaddr WorldAnimNearestNode(gaddr pos, float limit);       /* 0x8004E30C */
void WorldObjEffectSpawn(gaddr obj, gaddr pos);            /* 0x8004E438 */
void WorldAttachPointA(gaddr ctx, gaddr offset);           /* 0x8004E480 */
void WorldAttachPointB(gaddr ctx, gaddr offset);           /* 0x8004E544 */
void WorldAttachPoints(gaddr ctx, gaddr a, gaddr b);       /* 0x8004E608 */
void WorldAttachToNode(gaddr ctx);                         /* 0x8004E644 */
void WorldAttachFromNode(gaddr ctx, gaddr a, gaddr b);     /* 0x8004E690 */
void WorldDataOpen(void);                                  /* 0x8004E868 */
void WorldDataParse(void);                                 /* 0x8004E9FC */
void WorldDataLoad(int32_t code);                          /* 0x8004EC34 */
int32_t WorldLevelLoadValid(int32_t code, uint32_t mask);  /* 0x8004F050 */
int32_t WorldAttractNextLevel(int32_t code);               /* 0x8004F3A4 */
int32_t WorldAnimFileLoad(gaddr dir, gaddr file_out, int32_t texmod, int32_t model_set); /* 0x8004E708 */
int32_t WorldAnimFileReserve(gaddr dir, gaddr buf_out);    /* 0x8004E7CC */
int32_t WorldLevelLoad(int32_t code, int32_t model_set);   /* 0x80050B80 */
uint32_t WorldTable42f8(int32_t i);                        /* 0x8004E850 */
void WorldRealmBonusSet(void);                             /* 0x8004E9B8 */
void WorldLevelNextSet(uint32_t mask);                     /* 0x8004EFB0 */
int32_t WorldLevelNext(uint32_t mask);                     /* 0x8004F198 */
int32_t WorldLevelPrev(uint32_t mask);                     /* 0x8004F2B8 */
int32_t WorldLevelCode(gaddr name);                        /* 0x8004F540 */
gaddr WorldNameById(int32_t id);                           /* 0x8004F5CC */
gaddr WorldDataName(void);                                 /* 0x8004F62C */
gaddr WorldLevelName(void);                                /* 0x8004F63C */
int32_t WorldLevelPath(gaddr buf);                         /* 0x8004F64C */
int32_t WorldRealmLetter(int32_t keep_t);                  /* 0x8004F678 */
int32_t WorldLevelNameMatch(gaddr pattern);                /* 0x8004F6D8 */
int32_t WorldEnemySubtypeClass(uint32_t subtype);          /* 0x8004F748 */
void WorldSetFog(void);                                    /* 0x8004FC10 */
void WorldFogFade(float f, uint32_t colour);               /* 0x8004FCB8 */
void WorldFogOff(void);                                    /* 0x8004FD0C */
int32_t WorldLoadNamed(gaddr dir, gaddr name, int32_t model_set); /* 0x80050B14 */
void WorldLoadStreamAdvance(gaddr stream);                 /* 0x80050FD8 */
gaddr WorldObjEffectAt(gaddr pos);                         /* 0x800517D8 */
void RuneBlitsClear(void);                                 /* 0x800518BC */
int32_t RuneTextLines(void);                               /* 0x80051F0C */
void RuneScreenFree(void);                                 /* 0x80052378 */
void RunePlayersCentre(gaddr out);                         /* 0x80052570 */
int32_t RuneTextReveal(int32_t msg, int32_t line, int32_t budget, int32_t y); /* 0x80051F50 */
int32_t RuneMovieTextUpdate(void);                         /* 0x80052448 */
int32_t RuneMapScreenUpdate(int32_t skip);                 /* 0x80051C60 */
void RuneMovieStart(int32_t mode);                         /* 0x8005221C */
void RuneCameraFollow(int32_t free, int32_t next);         /* 0x80052644 */
int32_t WorldFilesSize(gaddr dir);                         /* 0x8004D5F0 */
int32_t WorldFilesStreamStep(void);                        /* 0x8004D7EC */
void WorldTypesBuild(void);                                /* 0x8004F794 */
void WorldMemoryReport(void);                              /* 0x8004F9E8 */

/* ---- level start (world_start.c, wave 1c) ---- */
#define G_LOAD_CP0 0x80191ED4u           /* uint32 [C]: CP0 Count at the last load step (LoadGauntWorld's time check) */
#define G_LOAD_STEP 0x80191E88u          /* int32 [C]: LoadGauntWorld state, -1 none (done or no world) */
#define G_LOAD_ENEMY 0x80191ED0u         /* int32 [C]: table entry LoadGauntWorld is loading */
#define G_LOAD_STREAM 0x80191ED8u        /* gaddr [C]: stream record of the file being loaded */
#define G_REALM_ID_COPY 0x8021CE64u      /* int32 [C]: G_REALM_ID at the start of the load */
#define G_LEVEL_INDEX_COPY 0x8021CE6Cu   /* int32 [C]: G_LEVEL_INDEX at the start of the load */
#define G_LEVEL_PATH 0x80191E90u         /* char[] [C]: "levels/level<name>" of the level being loaded */
#define G_OPT_D790 0x8021D790u           /* uint32 [C]: option flags (0x100: load the generators' animation file) */
#define G_LEVEL_DEFAULT_ID 0x8021D16Cu   /* int32 [C]: level record +0x34 (id of the level's default enemy), < 0: none */
#define G_GEN_ANIM 0x8021CD2Cu           /* int32 [C]: animation file of the generators (-1: none) */
#define G_WEAPONS_FILE 0x8021CD50u       /* int32 [C]: result of reserving the weapons file (-1: none) */
#define G_WEAPONS_BUF 0x8021CD90u        /* gaddr [C]: its buffer */
#define G_POWERUPS_FILE 0x8021CDB0u      /* int32 [C]: result of reserving the realm's powerups file */
#define G_POWERUPS_BUF 0x8021CD48u       /* gaddr [C]: its buffer */
#define STR_WS_GENERATORS 0x8012ADA0u    /* "generators" */
#define STR_WS_CRITTERS 0x8012AE94u      /* "critters" */
#define STR_WS_WEAPONS 0x8012AF24u       /* "weapons" */
#define STR_WS_DRAGON 0x8012AEA0u        /* "dragon.wad" ... the critter files of the boss entries 0x1E .. 0x28 */
#define STR_WS_CHIMERA 0x8012AEACu
#define STR_WS_DJINN 0x8012AEB8u
#define STR_WS_DRIDER 0x8012AEC4u
#define STR_WS_PBOSS 0x8012AED0u
#define STR_WS_YETI 0x8012AEDCu
#define STR_WS_WRAITH 0x8012AEF4u        /* entry 0x24 */
#define STR_WS_LICH 0x8012AEE8u          /* entry 0x25 */
#define STR_WS_SKORNE1 0x8012AF00u
#define STR_WS_SKORNE2 0x8012AF0Cu
#define STR_WS_GARM 0x8012AF18u
#define FN_WS_DATA_LOAD 0x8004EC34u      /* WorldDataLoad(code) */
#define FN_WS_LEVEL_PATH 0x8004F64Cu     /* WorldLevelPath(buf) */
#define FN_WS_FILES_SIZE 0x8004D5F0u     /* WorldFilesSize(dir) */
#define FN_WS_TYPES_BUILD 0x8004F794u    /* WorldTypesBuild() */
#define FN_WS_CRITTER_FILE_LOAD 0x80093D08u /* CritterFileLoad(dir, name) */
#define FN_WS_ENEMY_RESERVE 0x80025850u  /* EnemyFileReserve(type, subtype) */
#define FN_WS_CRITTER_TYPES_INIT 0x80093A44u /* CritterTypesInit(hdr, load) */
#define FN_WS_ITEM_TREES_RESET 0x8003A5B4u /* ItemTreesReset() */
#define FN_WS_ANIM_RESERVE 0x8004E7CCu   /* WorldAnimFileReserve(dir, buf_out) */
#define FN_WS_MODELS_SAVE 0x800A6F74u    /* MBModelsSave() */
#define FN_WS_READ_COUNT 0x80010FBCu     /* ReadCp0Count() */
#define FN_WS_AUDIO_PING 0x80044AB0u     /* AudioDcsPing() */
#define FN_WS_MAP_MUSIC 0x80047790u      /* AudioMapMusic() */
#define FN_WS_GAME_SOUND_8880 0x80048880u /* game sound after the map screen is built */
#define FN_WS_SHOW_STATIC 0x80015AFCu    /* GameShowStaticScreen(-2, 1, -1) */
#define FN_WS_PLAYER_MODELS_LOAD 0x8001D5B8u /* PlayerModelsLoad(index, record, -1, name) */
#define FN_BK_RUNESTONE 0x80021FE0u      /* HudPanelSet(player, code): called as guest code (its model stands in) */
#define STR_MAP_LEVEL 0x8012B240u        /* "maps/level%s" */
#define STR_MAP_TILE 0x8012B250u         /* "map_%s_%02d" */
#define STR_MAP_TRANSITION 0x8012B25Cu   /* "TRANSITION_SCREEN" */
#define STR_MAP_GLOW_NAME 0x8012B270u    /* "map_%s" */
#define STR_MAP_GLOW 0x8012B278u         /* "glow" */
#define STR_MAP_POSITIONS 0x8015569Cu    /* {x, y}[4] [C]: positions of the four map tiles */
#define G_ENEMY_MODEL_SETS 0x802264E0u   /* int32[] [C]: model set of each creature file slot (by entry id) */
#define G_ENEMY_ANIM_FILES 0x80226590u   /* gaddr[] [C]: animation file buffer of each creature file slot */
#define FN_WS_MODEL_LOAD_START 0x8004D9C4u /* WorldModelLoadStart(dir) */
#define FN_WS_MODEL_LOAD_DONE 0x8004D9E8u /* WorldModelLoadDone() */
#define FN_WS_FILES_STREAM_STEP 0x8004D7ECu /* WorldFilesStreamStep() */
#define FN_WS_ANIM_STREAM_START 0x8004DA04u /* WorldAnimStreamStart(dir) */
#define FN_WS_ANIM_STREAM_DONE 0x8004DA9Cu /* WorldAnimStreamDone() */
#define FN_WS_ENEMY_DIR 0x800256A4u      /* EnemyFileDir(out, type, subtype) */
#define FN_WS_BG_MODEL_START 0x800A8578u /* MBOX_BGLoadModelStart(dir, model) */
#define FN_WS_BG_MODEL_DONE 0x800A86E8u  /* MBOX_BGLoadModelDone() */
#define FN_WS_ATREE_ALLOC 0x8006DB20u    /* AtreeAlloc(file, model set, -1) */
#define FN_WS_ENEMY_KIND_FLIP 0x80025914u /* EnemyFileKindFlip(slot) */
#define FN_WS_CRITTER_LOAD_START 0x80093AD8u /* CritterLoadStart(0) */
#define FN_WS_CRITTER_LOAD_POLL 0x80093BF4u /* CritterLoadPoll(limit) */
#define FN_WS_TMEM_SAVE 0x800A311Cu      /* MBTmemSave() */
#define FN_WORLD_LOAD_STREAM_CB 0x80050FD8u /* stream callback of the animation files (WorldLoadStreamAdvance) */
#define STR_LGW_TIMEOUT 0x8012AF5Cu      /* "LoadGauntWorld Timeout, state=%d" */
#define STR_LGW_MODEL 0x8012AF80u        /* "WORLD: MODEL   " and the other load texts, 16 bytes apart */
#define STR_LGW_TEXTURES 0x8012AF90u     /* "WORLD: TEXTURES" */
#define STR_LGW_LIGHTMAP 0x8012AFA0u     /* "WORLD: LIGHTMAP" */
#define STR_LGW_WORLD 0x8012AFB0u        /* "WORLD: WORLD   " */
#define STR_LGW_ANIM 0x8012AFC0u         /* "WORLD: ANIM    " */
#define STR_LGW_ENEMY_MODEL 0x8012AFD0u  /* "ENEMY%d: MODEL  " */
#define STR_LGW_ANIM_ROM 0x8012AFE4u     /* "anim.rom" (third copy) */
#define STR_LGW_ENEMY_ANIM 0x8012AFF0u   /* "ENEMY%d: ANIM   " */
#define STR_LGW_CRITTERS 0x8012B004u     /* "CRITTERS        " */
#define STR_LGW_WEAPONS_MODEL 0x8012B018u /* "WEAPONS: MODEL   " */
#define STR_LGW_WEAPONS_TEXTURES 0x8012B02Cu /* "WEAPONS: TEXTURES" */
#define STR_LGW_WEAPONS_ANIM 0x8012B040u /* "WEAPONS: ANIM    " */
#define STR_LGW_POWERUPS_MODEL 0x8012B054u /* "POWERUPS: MODEL   " */
#define STR_LGW_POWERUPS_TEXTURES 0x8012B068u /* "POWERUPS: TEXTURES" */
#define STR_LGW_POWERUPS_ANIM 0x8012B07Cu /* "POWERUPS: ANIM    " */
int32_t LoadGauntWorld(void);                              /* 0x80051000 */
/* level start-up (WorldLevelInit 0x8004FD44) */
#define G_LV_E84 0x80191E84u             /* float [C]: time the intro fade began, 0: not yet */
#define G_LV_TIMER_A 0x8021CC90u         /* int32 [C]: 18000 at the level start (5 minutes of fields) */
#define G_LV_TIMER_B 0x8021CBD4u         /* int32 [C]: 18000 at the level start */
#define G_LV_A60 0x80220A60u             /* int32[3] [C]: cleared at the level start */
#define G_LV_D18 0x8021CD18u             /* int32 [C] */
#define G_LV_D164 0x8021D164u            /* int32 [C]: -1 at the level start */
#define G_LV_E54 0x8021CE54u             /* int32 [C]: -1 at the level start (effect id of the boss intro) */
#define G_LV_E80 0x8021CE80u             /* int32 [C]: -1 at the level start (boss slot of the intro fade) */
#define G_LV_E8C 0x8021CE8Cu             /* int32 [C] */
#define G_LV_E84B 0x8021CE84u            /* int32 [C]: 1 when the camera is frozen or the level is a still */
#define G_LV_E70 0x8021CE70u             /* int32 [C]: boss-intro state (0 none .. 6) */
#define G_LV_E50 0x8021CE50u             /* float [C]: time of the next boss-intro step */
#define G_LV_E80F 0x80191E80u            /* float [C]: game time at the level start */
#define G_LV_E60 0x8021CE60u             /* float [C]: -100, then the level header's float - 4.5 */
#define G_LV_E9C 0x8021CE9Cu             /* int32 [C]: runestone screen on (WorldFrameUpdate calls RunestonesUpdate) */
#define G_LV_E4C 0x8021CE4Cu             /* int32 [C] */
#define G_LV_D020 0x8021D020u            /* float [C]: fade value of the level intro */
#define G_OPT_D494 0x8021D494u           /* int32 [C]: option 3: the first player in the game holds the bonus */
#define G_GAME_TIME 0x8021CF58u          /* float [C]: seconds */
#define G_LEVEL_HEADER_FLOAT 0x8022C008u /* float [C]: level header +0x18 */
#define G_CRITTER_TYPES_LOADED 0x802374C0u /* int32 [C]: non-zero: critter types are loaded */
#define G_ENEMY_FILE_KINDS 0x80226B30u   /* int32[] [C]: file kind of each creature file slot (0: not loaded) */
#define G_DECOR_COUNT 0x80191E10u        /* int32 [C]: decoration world objects of the level (4 in realm A5 / F2 levels) */
#define G_DECOR_NAME 0x80191E38u         /* char[16] [C]: their name stem ("A5XPXLNC_LNING" / "F2XPNC_LNING") */
#define G_DECOR_NODES 0x80191E18u        /* gaddr[4] [C]: their world objects */
#define G_DECOR_TIMES 0x80191E28u        /* float[4] [C]: next flash time of each */
#define G_LEVEL_FOG_COLOUR 0x80154638u   /* uint32 [C]: fog colour of the level (WorldFogFade) */
#define STR_WLI_A5 0x8012ADACu           /* "A5" */
#define STR_WLI_A5_NAME 0x8012ADB0u      /* "A5XPXLNC_LNING" (15 bytes with the NUL) */
#define STR_WLI_F2 0x8012ADC0u           /* "F2" */
#define STR_WLI_F2_NAME 0x8012ADC4u      /* "F2XPNC_LNING" (13 bytes with the NUL) */
#define STR_WLI_NAME_FMT 0x8012ADD4u     /* "%s%d" */
#define STR_WLI_NO_OBJ 0x8012ADDCu       /* "Can't find WORLDOBJ: %s" */
#define FN_WLI_DEBUG_8AFC0 0x8007AFC0u   /* game_debug_8007afc0() */
#define FN_WLI_WORLD_START 0x8004DBE8u   /* WorldStart() (a model stands in for it in the harness) */
#define FN_WLI_CRITTER_NOP 0x80093D74u   /* CritterNop() */
#define FN_WLI_ENEMY_FILE_LOAD 0x80025780u /* EnemyFileLoad(id, class) */
#define FN_WLI_ITEM_LOAD_WEAPONS 0x8003A7B8u /* ItemLoadWeapons() */
#define FN_WLI_ITEM_LOAD_POWERUPS 0x8003A800u /* ItemLoadPowerups(dir) */
#define FN_WLI_ITEM_LOAD_FILES 0x8003A6B0u /* ItemLoadFiles() */
#define FN_WLI_TEXMOD_ADD_SCROLL 0x8006F17Cu /* TexmodAddScroll(file, model set) */
#define FN_WLI_ENEMY_ADD_SCROLLS 0x80025948u /* EnemyFilesAddScrolls() */
#define FN_WLI_ITEM_WEAPON_TEXMODS 0x8003A84Cu /* ItemWeaponTexmodsAdd() */
#define FN_WLI_ITEM_FILES_TEXMODS 0x8003A770u /* ItemFilesTexmodsAdd() */
#define FN_WLI_PLAYER_TEXMODS 0x8001D280u /* PlayerFilesTexmodsAdd(player) */
#define FN_WLI_EFFECTS_INIT 0x800714D4u  /* EffectsInit() */
#define FN_WLI_ITEM_BIND_TREES 0x8003A904u /* ItemBindDefinitionTrees() */
#define FN_WLI_CRITTER_TYPES_BIND 0x800935B8u /* CritterTypesBind(0) */
#define FN_WLI_ITEM_CHECK 0x8003CDCCu    /* ItemCheck() */
#define FN_WLI_TRANSMITTER_ADD 0x8003ACB0u /* TransmitterAdd() */
#define FN_WLI_COLL_GRID_SETUP 0x800796E4u /* CollGridSetup(float a, float b) */
#define FN_WLI_NAME_MATCH 0x8004F6D8u    /* WorldLevelNameMatch(pattern) */
#define FN_WLI_OBJ_FIND 0x8004D590u      /* WorldObjFind(name) */
#define FN_WLI_NODE_SET_FLAGS 0x800AC748u /* MBNodeSetFlags(node, mask, recurse) */
#define FN_WLI_FOG_FADE 0x8004FCB8u      /* WorldFogFade(float f, colour) */
#define FN_WLI_FOG_OFF 0x8004FD0Cu       /* WorldFogOff() */
void WorldLevelInit(void);                                 /* 0x8004FD44 */
/* per-frame world update (WorldFrameUpdate 0x80050344) */
#define G_CAMERA_FREEZE 0x8021CF40u      /* int32 [C]: non-zero: the camera is frozen (level intro) */
#define G_GAME_FLAGS 0x8021CCF0u         /* uint32 [C]: bit 8: debug text */
#define G_DEBUG_D794 0x8021D794u         /* uint32 [C]: switches of player 1 (0x800: toggle the collision world display) */
#define G_PAUSED 0x8021CBB4u             /* int32 [C] */
#define G_HELP_PAUSE 0x8021D0C4u         /* int32 [C] */
#define G_BOSS_FIGHT 0x8021D168u         /* gaddr [C]: boss record during a boss fight, 0 otherwise */
#define G_LV_INTRO 0x8021CEA4u           /* int32 [C]: level intro fade on (1), done (2) */
#define G_ANIM_TIME 0x8021CF4Cu          /* float [C]: animation clock, seconds */
#define G_BOSS_SLOTS 0x8022D610u         /* records of 0xD8 bytes [C]: +0 node, +0x50 flags, +0x54 end time */
#define STR_WF_C5 0x8012ADF4u            /* "C5" */
#define STR_WF_NODE0 0x8012ADF8u         /* "C5XCNODE#0" */
#define STR_WF_NO_NODE0 0x8012AE04u      /* "Can't find WORLDOBJ: C5XCNODE#0" */
#define STR_WF_NODE1 0x8012AE24u         /* "C5XCNODE#1" */
#define STR_WF_NO_NODE1 0x8012AE30u      /* "Can't find WORLDOBJ: C5XCNODE#1" */
#define STR_WF_TRANSITION 0x8012AE50u    /* "TRANSITION_SCREEN" */
#define STR_WF_EYEBALL 0x8012AE64u       /* "PBOSSEYEBALL" */
#define FN_WF_SHOW_TOGGLE 0x8004DAECu    /* WorldShowToggle() */
#define FN_WF_ANIMS_UPDATE 0x8004E220u   /* WorldAnimsUpdate() */
#define FN_WF_COLL_GRID_REBUILD 0x80079900u /* CollGridRebuild() */
#define FN_WF_RUNESTONES_UPDATE 0x80052984u /* RunestonesUpdate() */
#define FN_WF_BOSS_LOOT_UPDATE 0x8009DAF4u /* BossLootUpdate() */
#define FN_WF_SET_FOG 0x8004FC10u        /* WorldSetFog() */
#define FN_WF_NODE_CLEAR_FLAGS 0x800AC7F8u /* MBNodeClearFlags(node, mask, recurse) */
#define FN_WF_DEBUG_A184 0x8007A184u     /* game_debug_8007a184(float, float) */
#define FN_WF_FIND_TEXTURE_QUIET 0x800A6EC0u /* MBOX_FindTextureQuiet(name, 0) */
#define FN_WF_MB_ADD_BLIT 0x800AD79Cu    /* MBAddBlit(node, texture, x, y, width, height) */
#define FN_WF_MEMORY_REPORT 0x8004F9E8u  /* WorldMemoryReport() */
#define FN_WF_FIND_OBJECT_QUIET 0x800A6A3Cu /* MBOX_FindObjectQuiet(name) */
#define FN_WF_SET_OBJECT 0x800A263Cu     /* MBSetObject(node, object id) */
#define FN_WF_EFFECT_FREE 0x80071C1Cu    /* EffectFree(id) */
#define FN_WF_SOUND_REALM 0x8004BB4Cu    /* GameSoundRealm(kind, position) */
#define FN_WF_NODE_SET_TRANSPARENCY 0x800AC3E8u /* MBNodeSetTransparency(node, alpha, mode) */
void WorldFrameUpdate(void);                               /* 0x80050344 */
int32_t WorldLoadStart(int32_t code);                      /* 0x80050C38 */
int32_t MapScreenLoad(int32_t count, int32_t flag);        /* 0x800518E4 */

#endif
