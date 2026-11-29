/* Module "level_logic" (0x8002394C .. 0x800255D8, link order): the per-frame
 * update of the players' HUD extras (item icons, the "IT" marker, debug
 * overlays), attaching players to moving nodes, the enemy type name table,
 * the milestone route of a level (the chain of milestones the camera and the
 * enemies follow), enemy target and object selection, the per-level reset of
 * the enemy tables and three enemy-type scale functions.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_GAME_LEVEL_LOGIC_H
#define GDL_GAME_LEVEL_LOGIC_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- enemy type table (rodata 0x801278D0, 40 entries) ---- */
typedef struct EnemyTypeEntry {
    int32_t type;    /* +00 [C] enemy type (0..40; 25 is missing) */
    char name[16];   /* +04 [C] file name stem: "sco", "tro", ... "garm" */
    char label[16];  /* +14 [C] upper-case label: "SCO", ... "GARM1" */
} EnemyTypeEntry;
GDL_OFFSET(EnemyTypeEntry, name, 0x04); GDL_OFFSET(EnemyTypeEntry, label, 0x14); GDL_SIZE(EnemyTypeEntry, 0x24);
#define G_ENEMY_TYPES 0x801278D0u      /* EnemyTypeEntry[40] */
#define ENEMY_TYPE_COUNT 40
#define ENEMY_TYPE_DEATH 0x1B          /* [C] the type that ignores players with flag 0x80000 at +0xF8 and keeps +0x304 */

/* ---- player record fields used here (G_PLAYERS, stride 0x964) ---- */
#define G_PLAYERS 0x8021E3F0u       /* player records (also in frame_misc.h) */
#define PLAYER_STRIDE 0x964u
#define PLR_NODE_PTR 0x00Cu    /* gaddr [C] the player's MBNode (reparented by the attach functions) */
#define PLR_POS 0x034u         /* float[3] [C] position printed by the floor overlay; saved to PLR_POS_SAVE on attach */
#define PLR_SCREEN_POINT 0x044u /* float[3] [C] point projected for the floor overlay */
#define PLR_WORLD_POS 0x050u   /* float[3] [C] position used for distances */
#define PLR_POS_SAVE 0x0BCu    /* float[3] [C] */
#define PLR_STATE 0x0C8u       /* int32 [C] 0 none, 1 playing, 4, 6, 7 ..., 0xB skipped by the HUD */
#define PLR_FLAGS_F8 0x0F8u    /* uint32 [C] bit 0x80000: ignored by enemy type 0x1B */
#define PLR_FLAGS_FC 0x0FCu    /* uint32 [C] bit 4: not a target */
#define PLR_HUD_DELAY 0x1B0u   /* int16 [C] the HUD is updated for a player in state 0 while this is > 0 */
#define PLR_ITEM_BITS 0x7B8u   /* uint32 [C] bits 0..11: the twelve HUD_BLITS_B icons; bits 0..12 counted */
#define PLR_ITEM_BITS2 0x7BCu  /* uint32 [C] bits 0..7: the eight HUD_BLITS_C icons */
#define PLR_ATTACH_ORIGIN 0x7C8u /* float[3] [C] subtracted from the attach position */
#define PLR_ATTACH_B 0x7D4u    /* [C] second argument of world_8004e690 */
#define PLR_FLAGS_860 0x860u   /* uint32 [C] bit 0x4000: attached by PlayerAttachAt */
#define PLR_FLOOR_NAME2 0x850u /* gaddr [C] name shown when there is no floor */
#define PLR_FLOOR_NAME 0x854u  /* gaddr [C] name of the floor */
#define PLR_TIME_CR 0x8A8u     /* float [C] printed as TIME/CR */
#define PLR_TARGETED 0x900u    /* int32 [C] enemies that chose this player (printed as TARGET) */
#define PLR_THREAT 0x904u      /* float [C] +2 per enemy close to this player; added to the target score beyond 5x the creature +0x21C */
#define PLR_DEBUG_938 0x938u   /* int32 [C] printed by the floor overlay */
#define PLR_HUD_ON 0x93Cu      /* int32 [C] non-zero: select_screens_8002281c draws the player's panel */
#define PLR_FLAGS_8FE_LL 0x8FEu /* uint16 [C] bit 0x20 (= PLR_FLAGS_8FE of pickups_hud.h): attached, no floor */

/* ---- creature (enemy) record fields used here (G_CREATURES of collision.h, stride 0x368) ---- */
#define G_CREATURES 0x80220BB0u
#define CREATURE_STRIDE_LL 0x368u
#define CRT_TYPE 0x000u        /* int32 [C] enemy type */
#define CRT_FIELD_04 0x004u    /* int32 [C] cleared by CreaturesReset */
#define CRT_QUERY_POS 0x02Cu   /* float[3] [C] centre of the object search */
#define CRT_FIELD_38 0x038u    /* int32 [C] 2 after CreaturesReset */
#define CRT_POS 0x048u         /* float[3] [C] position for player distances */
#define CRT_FIELD_54 0x054u    /* int32 [C] cleared by CreaturesReset */
#define CRT_IN_USE 0x09Cu      /* int32 [C] cleared by CreaturesReset */
#define CRT_FIELD_1BC 0x1BCu   /* int32 [C] cleared by CreaturesReset */
#define CRT_FIELD_1C0 0x1C0u   /* int32 [C] cleared by CreaturesReset */
#define CRT_FIELD_200 0x200u   /* int32 [C] cleared by CreaturesReset */
#define CRT_SCORE_SCALE 0x21Cu /* float [C] beyond 5x this distance a player's PLR_THREAT counts */
#define CRT_HEADING 0x228u     /* float [C] facing angle */
#define CRT_TARGET 0x250u      /* int16 [C] target player, -1 = none */
#define CRT_TARGET_PREV 0x252u /* int16 [C] the previous target */
#define CRT_TARGET_SCORE 0x254u /* float [C] distance plus bonuses of the target */
#define CRT_TARGET_DIST 0x258u /* float [C] distance to the target */
#define CRT_CLOSE 0x2BAu       /* int16 [C] 1: target within 50 units; 0: no player in play */
#define CRT_FOV 0x2D8u         /* float [C] half view angle (pi or more: all round) */
#define CRT_RANGE 0x2DCu       /* float [C] sight range */
#define CRT_SPECIAL_TARGET 0x304u /* int32 [C] type 0x1B: nearest player with flag 0x80000 */
#define CRT_OBJ_FOUND 0x320u   /* int32 [C] 1 when CRT_OBJ_INDEX is valid */
#define CRT_OBJ_INDEX 0x324u   /* int32 [C] nearest object of kind 2 */
#define CRT_OBJ_DIST 0x328u    /* float [C] */
#define CREATURE_COUNT_MAX 25

/* ---- globals ---- */
#define G_GAME_STATE 0x8021CC00u       /* int32: game state (0x400F: in a level; bit 0x8000: attract) */
#define G_GAME_FLAGS 0x8021CCF0u       /* u32: bit 1 = debug overlays */
#define G_ACTIVE_PLAYERS 0x8021CC30u   /* int32 */
#define G_LEVEL_STATE 0x8021D16Cu      /* int32: current level */
#define G_LEVEL_MODE 0x8021CE90u       /* int32: 6 = the mode in which type 26 is 1.5 times stronger */
#define G_PLAYERS_IN_GAME 0x8021CC44u   /* u32: bit n = player n present */
#define G_LL_ATTRACT 0x8021D048u       /* int32 [I]: non-zero in the attract sequence (g_attract_8021d048) */
#define G_LL_DEBUG_TARGETS 0x8021D470u /* int32 [I]: with flag 2: the target overlay instead of the floor overlay */
#define G_IT_PLAYER 0x8021CD14u     /* int32: the player who is "IT" (enemies go for him), -1 = none */
#define G_IT_BLIT 0x8015B538u       /* gaddr MBBlit: the "IT" marker */
#define G_ITEM_ICON_TIMER 0x8021CD20u    /* int32: fields left to show the item icons (g_passport_8021cd20) */
#define G_LL_DEBUG_TEXT_FLAG 0x80158CE4u /* int32: 1 while the floor overlay prints (game_services text flag 0x20) */
#define G_LL_MOVES 0x8021D720u         /* per-player records of 0x1C bytes; +0x18 float: non-zero = on the floor */
#define G_FRAME_COUNT 0x8021CC18u    /* int32 (frame counter): enemies re-choose a target when (tick & 7) == (index & 7)
                                        * (+1 per GameStateUpdate frame) */
#define G_LL_DEBUG_COLUMNS 0x80127868u /* int32[4] (rodata): text column of each player's overlay: 1, 15, 37, 51 */
#define G_LL_ATTACH_DEFAULT 0x80158CF4u /* float[3]: attach position used for a null argument (= G_LEVEL_LIGHT_POS) */
#define G_LL_IDENTITY 0x80158D60u      /* float[12]: identity 3x4 */
#define G_PLAYERS_NODE 0x8021CD10u /* gaddr: parent node of a detached player */
#define G_LL_BOSS_TYPE 0x8022C0D0u     /* int32 [I]: type of the level's boss generator (g_world_8022c0d0) */
#define G_LL_NAME_BUF 0x8015B568u      /* char[]: file name built by EnemyFileName */
#define G_LL_CTYPE 0x80150D41u         /* newlib _ctype_ + 1: bit 1 = lower case */
#define G_LL_ROUTE 0x8015B650u         /* int32[128]: milestone route, -1 padded */
#define G_LL_ROUTE_COUNT 0x8015B850u   /* int32 */
#define G_LL_ROUTE_START 0x80220A60u   /* float[3]: start of the route (= G_LOCATOR7_POS_A) */
#define G_LL_MILESTONES 0x80226C50u    /* Milestone[128] (items.h): +0x1C/+0x24 forward x/z, +0x28 position */
#define MILESTONE_STRIDE 0x50u
#define G_LL_MILESTONE_COUNT 0x8021CDC4u /* int32 */
#define G_LL_MARKERS_SHOW 0x8021D474u  /* int32: debug markers (also prints a missing milestone) */
#define G_ITEMS 0x8021CDA8u       /* gaddr: object records (stride 0xD8): +0 gaddr definition, +0x2C position, +0xAC s16 (-1 free), +0xB5 s8 */
#define OBJECT_STRIDE 0xD8u
/* per-level enemy tables (EnemyTablesReset) */
#define G_LL_LEVEL_FILES 0x80226590u   /* gaddr[41]: cleared (= G_LEVEL_FILES of effects.h) */
#define G_LL_ENEMY_FILE_TYPE 0x802264E0u /* int32[41]: -1 */
#define G_LL_LEVEL_FILE_KIND 0x80226B30u /* int32[41]: 0 */
#define G_LL_ENEMY_SLOTS 0x8015B588u   /* int32[6]: -1 */
#define G_LL_ENEMY_15B5A0 0x8015B5A0u  /* int32 [I]: 0 */
#define G_LL_ENEMY_CD2C 0x8021CD2Cu    /* int32 [I]: -1 */
/* creature reset (CreaturesReset) */
#define G_LL_LAYER_WORLD 0x8021D194u   /* gaddr: parent of the creature node */
#define G_LL_CREATURE_NODE 0x8021CD30u /* gaddr: node made by CreaturesReset */
#define G_LL_CREATURE_COUNT 0x8021CD28u /* int32: 25 (= G_CREATURE_COUNT of collision.h) */
#define G_LL_CREATURE_CD38 0x8021CD38u /* int32 [I]: 0 */
#define G_ENEMY_LEADER 0x8021CD3Cu /* int32 [C]: creature index of the leader, < 0 none (enemy.h) */
#define G_LL_CREATURE_CD24 0x8021CD24u /* int32 [I]: -1 */
#define G_LL_CREATURE_CD34 0x8021CD34u /* int32 [I]: 0 */
#define G_LL_CREATURE_TAB_A 0x802260E0u /* int32[256]: cleared */
#define G_LL_CREATURE_TAB_B 0x80226730u /* int32[256]: cleared */
/* enemy type scale tables */
#define G_LL_TYPE_RANGE 0x80128048u    /* float[] (rodata): per type, compared with 2/3 and 1/3 of it */
#define G_LL_TYPE_VALUE 0x8015369Cu    /* float[] (data): per type, scaled by 2/3 or 1/3 */

/* ---- strings (rodata) ---- */
#define STR_NO_FLOOR 0x80127878u      /* "NO FLOOR" */
#define STR_F72_D4 0x80127884u        /* "%7.2f %4d" */
#define STR_F72_D2 0x80127890u        /* "%7.2f (%2d)" */
#define STR_TARGET 0x8012789Cu        /* " TARGET:%3d" */
#define STR_TIME_CR 0x801278A8u       /* "TIME/CR:%.2f" */
#define STR_RAMP 0x801278B8u          /* "RAMP" */
#define STR_D2 0x801278C0u            /* "%2d" */
#define STR_X_D 0x801278C4u           /* "x%d" */
#define STR_IT 0x801278C8u            /* "IT" */
#define STR_LL_BOSSGEN 0x801280C0u    /* "BOSSGEN" (the copy of module level_logic; items.h STR_BOSSGEN is another) */
#define STR_S_D 0x801280CCu           /* "%s%d" */
#define STR_S_C 0x801280D4u           /* "%s%c" */
#define G_LL_VARIANT_LETTERS 0x801280C4u /* char[]: + variant 4..7 = 'A', 'B', 'S', 'F' (the bytes after "GEN") */
#define STR_L1 0x801280DCu            /* "L1" */
#define STR_NO_MILESTONE 0x801280E0u  /* "Next Milestone Not Found (%02X)" */

/* ---- original routines called through the bridge ---- */
#define FN_DEBUG_TEXT_COLOUR 0x800C3F58u /* int game_services_800c3f58(int colour): -1 = default 0x1000; returns the old one */
#define FN_DEBUG_TEXT 0x800C41B8u     /* void game_services_800c41b8(int col, int row, const char *fmt, ...) */
#define FN_KEY_ICON 0x80023178u       /* void select_screens_KeyIcon_3178(int player) */
#define FN_AUDIO_DEBUG_DRAW 0x8004444Cu /* void AudioDebugDraw(void) */
#define FN_MISSILES_EMPTY 0x8008B8B8u /* void stub_missiles_8008b8b8(int player): empty routine */
#define FN_SPRINTF_LL 0x8011BA20u     /* int sprintf(char *, const char *, ...) */
#define FN_SQRTF_LL 0x801170E4u       /* library sqrtf: called only when the sqrt instruction returned a NaN */
#define FN_DEBUG_PRINTF_LL 0x800C4784u /* void DebugPrintf(const char *fmt, ...) */

void DebugDrawPlayerFloor(int32_t player);                 /* 0x8002394C */
void DebugDrawTargets(void);                               /* 0x80023AF0 */
int32_t PlayerItemBitCount(int32_t player);                /* 0x80023C24 */
void HudUpdateItemIcons(void);                             /* 0x80023C84 */
void HudUpdatePlayers(int32_t player);                     /* 0x80023F04 */
void HudHidePlayer(int32_t player);                        /* 0x80024170 */
void HudFreePlayerBars(int32_t player);                    /* 0x800242FC */
void PlayerAttachToNode(gaddr player, gaddr parent, const float *offset); /* 0x8002436C (offset may be NULL) */
void PlayerAttachAt(gaddr player, gaddr parent, const float *pos);        /* 0x80024410 (pos may be NULL) */
void PlayerDetachFromNode(gaddr player, int32_t restore);  /* 0x80024484 */
void PlayerDetach(gaddr player);                           /* 0x80024504 */
int32_t EnemyTypeFromName(const char *name);               /* 0x8002453C */
gaddr EnemyTypeName(int32_t type);                         /* 0x800245F4 */
gaddr EnemyTypeLabel(int32_t type);                        /* 0x80024634 */
gaddr EnemyFileName(int32_t type, int32_t variant, int32_t level1); /* 0x80024674 */
void MilestoneRouteBuild(void);                            /* 0x80024794 */
int32_t CreatureNearestPlayer(gaddr creature);             /* 0x80024884 */
void CreatureSelectTarget(int32_t index);                  /* 0x80024974 */
void CreatureFindObject(int32_t index);                    /* 0x80024DE8 */
int32_t MilestoneNearest(const float *pos);                /* 0x80024F80 */
int32_t MilestoneFindNext(int32_t from, float max_angle);  /* 0x80025074 */
void EnemyTablesReset(void);                               /* 0x80025334 */
void CreaturesReset(void);                                 /* 0x800253B4 */
float EnemyTypeValue(int32_t type, float range);           /* 0x80025488 */
int32_t EnemyTypeBand(int32_t type, float range);          /* 0x8002550C */
float EnemyTypeLevelValue(uint32_t type, int32_t level);   /* 0x80025574 */

#endif
