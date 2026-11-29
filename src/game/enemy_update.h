/* Module "enemy_update" (0x8003D6D4 .. 0x800408C0, link order): the per-frame
 * update of the item objects of a level (G_ITEMS, stride 0xD8): visibility
 * and the minimum-player rule, item animations and timers, then one handler
 * per item class (generators spawn creatures, triggers drive their world
 * objects, transporters, attract-mode posts, sound emitters ...), and the
 * world objects (doors, lifts) that the triggers move.
 *
 * Item and ItemDef are the structures of game/items.h.  The class-specific
 * words at Item +0xC4 (Item.u) are read here through the views below; they
 * are proposed as further members of Item.u in gdl_structs.h.  Fields marked
 * [C] are used by verified code of this module, [I] only stored or copied. */
#ifndef GDL_ENEMY_UPDATE_H
#define GDL_ENEMY_UPDATE_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"
#include "game/items.h"

/* ---- Item.u of class 3 (creature generators) ---- */
typedef struct ItemGenerator {
    int16_t kind;      /* +C4 [C] creature kind spawned; -1 = none */
    int8_t spawned;    /* +C6 [C] creatures of the current wave already spawned */
    int8_t pad_c7;     /* +C7 */
    int8_t step;       /* +C8 [C] waves / placement step (modes 12..14) */
    int8_t chain;      /* +C9 [C] mode 13: creature spawned last (-1 none) */
    int8_t level;      /* +CA [C] generator level 1..3 (<= 0: inactive) */
    int8_t mode;       /* +CB [C] passed to the spawn as its AI word; 11 burst, 12 side by side, 13 chained, 14 fanned, 15 burst on load */
    int16_t timer;     /* +CC [C] fields until the next spawn */
    int16_t hold;      /* +CE [C] 7 after a side-by-side wave, cleared on a restart */
    float phase;       /* +D0 [C] 0..1, steps the spawn delay between G_GEN_DELAY_MIN and G_GEN_DELAY_MAX */
    float angle;       /* +D4 [C] added to the facing of each creature spawned */
} ItemGenerator;

/* ---- Item.u of class 4 (single creature placed in the level) ---- */
typedef struct ItemSpawner {
    int16_t kind;      /* +C4 [C] creature kind; < 0 none; 26/27 need bit 0 of trigger_bits */
    int8_t level;      /* +C6 [C] */
    int8_t ai;         /* +C7 [C] */
    uint32_t pad_c8;
    uint32_t trigger_bits; /* +CC [C] bit 0: armed (set by ItemMarkNearestPost) */
} ItemSpawner;

/* ---- Item.u of class 2 (pick-ups) ---- */
typedef struct ItemPickup {
    uint16_t pad_c4;
    int16_t wobble;    /* +C6 [C] fields of wobble left */
    float yaw;         /* +C8 [C] base yaw of the wobble */
    uint32_t pad_cc;
    gaddr glow;        /* +D0 [C] glow object; its node (+4) is scaled with the animation */
} ItemPickup;

/* ---- Item.u of class 5 (triggers; game/items.h names +C4..+CC) ---- */
typedef struct ItemTrigger {
    gaddr wobj;        /* +C4 [C] world object driven (Item.u.trig.owner) */
    int16_t flags;     /* +C8 [C] 1 toggle, 2 latch open, 4 timed, 0x400 player mask must equal G_TRIGGER_MASK,
                        *          0x800 timed from G_ENEMY_CBD0, 0x1000 shake the camera, 0x2000 arm the nearest post */
    uint8_t pad_ca[0x0A];
    float until;       /* +D4 [C] game time until which a timed trigger stays */
} ItemTrigger;

/* ---- Item.u of class 9 (attract-mode posts) ---- */
typedef struct ItemPost {
    uint8_t demo;      /* +C4 [C] demo number - 3 written to G_CHARACTER_SELECT */
    uint8_t pad_c5[3];
    uint32_t players;  /* +C8 [C] mask of the players standing on the post */
} ItemPost;

/* ---- Item.u of class 10 (moving decorations) and 12 (camera / rotating platforms) ---- */
typedef struct ItemMover {
    gaddr target;      /* +C4 [C] class 12: world object turned / tracked */
    float vel[3];      /* +C8 [C] class 10: velocity; class 12 subtype 0: turn rate, subtype 2: rate, limit, angle */
} ItemMover;

/* ---- Item.u of class 13 (sound emitters) ---- */
typedef struct ItemEmitter {
    float radius;      /* +C4 [C] audible radius */
    int32_t sound;     /* +C8 [C] sound id */
    gaddr attach;      /* +CC [C] node the emitter follows, or 0 */
    int16_t prio;      /* +D0 [C] > 0: an ambience of this priority + 1 (no positional sound) */
    int16_t looping;   /* +D2 [C] the playing handle; zeroed when another emitter takes over */
    int16_t mode;      /* +D4 [C] passed to the sound start / the ambience selector */
} ItemEmitter;

static inline ItemGenerator *ItemGen(Item *it) { return (ItemGenerator *)it->u.raw; }
static inline ItemSpawner *ItemSpawn4(Item *it) { return (ItemSpawner *)it->u.raw; }
static inline ItemPickup *ItemPick(Item *it) { return (ItemPickup *)it->u.raw; }
static inline ItemTrigger *ItemTrig(Item *it) { return (ItemTrigger *)it->u.raw; }
static inline ItemPost *ItemPostOf(Item *it) { return (ItemPost *)it->u.raw; }
static inline ItemMover *ItemMov(Item *it) { return (ItemMover *)it->u.raw; }
static inline ItemEmitter *ItemEmit(Item *it) { return (ItemEmitter *)it->u.raw; }

/* Item bytes +B0..+B6 as this module uses them (Item.value_b0 / value_b3 / value_b5 / value_b6 in items.h) */
#define ITEM_STATE(it)      (*(int8_t *)&(it)->value_b0[0]) /* +B0 [C] animation / state shown */
#define ITEM_PREV_STATE(it) (*(int8_t *)&(it)->value_b0[1]) /* +B1 [C] state of the previous frame (classes 8, 9) */
#define ITEM_WANT(it)       (*(int8_t *)&(it)->value_b0[2]) /* +B2 [C] state wanted / reached */
#define ITEM_HIDDEN(it)     (*(int8_t *)&(it)->value_b5)    /* +B5 [C] 0 present, 1 removed by the player count, 2 waits off screen */
#define ITEM_PLAYERS(it)    ((it)->value_b6)                /* +B6 [C] class 5: players touching the trigger (low 4 bits) */
#define ITEM_BASE_POS(it)   ((float *)((uint8_t *)(it) + 0x48)) /* +48 [C] position of the item (CopyVec48) */
#define ITEM_FX_POS(it)     ((uint8_t *)(it) + 0x3C)          /* +3C [C] effect / missile origin */

/* ---- creature records (0x80220BB0, stride 0x368, 25 entries) ---- */
#define G_CREATURES 0x80220BB0u
#define CREATURE_SIZE 0x368u
#define CREATURE_SLOTS 25
#define CR_KIND        0x000u /* int32 [C] creature kind (27, 28: statues) */
#define CR_NODE        0x004u /* gaddr [C] node (+ matrix from +8: world_8004e644) */
#define CR_MATRIX      0x008u /* float[12] [C] */
#define CR_POS         0x02Cu /* float[3] [C] */
#define CR_STATE       0x09Cu /* int32 [C] 8 = arrives from the ground, 9 = burst */
#define CR_WAIT        0x1F0u /* int32 [C] 30 for a low-level creature placed by a class-4 item */
#define CR_ANGLES      0x224u /* float[3] [C] pitch, yaw, roll; yaw also at +0x230/+0x234 */
#define CR_YAW         0x230u /* float [C] */
#define CR_YAW_WANT    0x234u /* float [C] */
#define CR_YAW_BASE    0x23Cu /* float [C] set by the spawn */
#define CR_SPAWN_FLAG  0x2B0u /* int16 [C] */
#define CR_EMERGE      0x2B4u /* int16 [C] 0 / 1 / 2 how the creature appears */
#define CR_STEP_POS    0x2BCu /* float[3] [C] mode 12: target of the side step */
#define CR_HOME        0x2C8u /* float[3] [C] copy of the position at the spawn */
#define CR_SPAWN_MODE  0x2ECu /* int16 [C] generator mode */
#define CR_STEP        0x2F8u /* int32 [C] mode 12 placement result, mode 14 turn sign */
#define CR_TARGET      0x314u /* int32 [C] cleared when a class-4 item places the creature */
#define CR_CHAIN_PREV  0x318u /* int32 [C] mode 13 chain links */
#define CR_CHAIN_NEXT  0x31Cu
#define CR_HELD        0x320u /* int32 [C] */
#define CR_HELD_INDEX  0x324u /* int32 [C] -1 none */
#define CR_HELD_DIST   0x328u /* float [C] 100000 when released */
#define CREATURE(i) (G_CREATURES + (uint32_t)(i) * CREATURE_SIZE)

/* ---- player records (G_PLAYERS, stride 0x964) ---- */
#define PLAYER_SIZE 0x964u
#define PL_POS 0x34u          /* float[3] [C] */
#define PL_STATE 0xC8u        /* int32 [C] 1 in play, 6 waiting, 7 joining */
#define PL_TARGET 0x850u      /* gaddr [C] object the player stands on / targets */

/* ---- globals ---- */
#define G_PACE_SPEED 0x8021CCBCu       /* float [C]: smoothed game speed */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame (2 or 3) */
#define G_PAUSED 0x8021CBB4u           /* int32 [I]: g_paused */
#define G_DEBUG_CAMERA 0x8021CED0u     /* int32 [I]: g_camera_8021ced0; non-zero: the debug camera holds the players */
#define G_ATTRACT_STAGE 0x8021CBC0u    /* int32 [I]: below 14 the waiting-player check needs G_CHARACTER_SELECT */
#define G_CHARACTER_SELECT 0x8021CC08u /* int32 [I] */
#define G_ENEMY_CBD0 0x8021CBD0u       /* int32 [I]: g_enemy_8021cbd0; non-zero: a continuing player keeps the creatures around */
#define G_GAME_MODE 0x8021D494u        /* int32 [I]: 3 = experience of kinds other than -2 counts five times */
#define G_CAMERA_CEFC 0x8021CEFCu      /* int32 [C]: cleared when CEE0 is 0 and CF08 not positive */
#define G_FLOOR_DEFAULT_Y 0x8021CE60u   /* float [I]: level floor height; effects 25 below it are released */
#define G_CUR_CAMERA 0x8021CF04u       /* int32 [C]: camera whose target is used for distances (g_curCamera) */
#define G_CAMERA_FREEZE 0x8021CF40u    /* int32 [I]: non-zero stops camera smoothing */
#define G_CAMERA_FREEZE2 0x8021CEA4u   /* int32 [I]: likewise */
#define G_GAME_CAMERAS 0x8022C290u     /* GameCamera[6] */
#define G_GEN_RATE2 0x8021CDCCu        /* float [C]: twice the generator rate (GeneratorPaceUpdate) */
#define G_GEN_DELAY_MIN 0x8021CD74u    /* int16 [C]: fields between spawns at phase 0 (30 / rate) */
#define G_GEN_DELAY_MAX 0x8021CD80u    /* int16 [C]: at phase 1 (90 / rate) */
#define G_GEN_LIMITS 0x80154068u       /* int32[3] (data): creatures alive per generator level: 6, 4, 2 */
#define G_GEN_ONSCREEN_ONLY 0x8021CD4Cu /* int32 [C]: non-zero: only generators on screen spawn; cleared every frame */
#define G_SPAWN_LEVEL 0x8021D45Cu      /* int32 [C]: 0 no creatures, 1 no generators, 2 only special generators (G_GAME_MODE 3) */
#define G_SPAWN_D470 0x8021D470u       /* int32 [C]: with G_SPAWN_LEVEL 2 and G_GAME_MODE 3: enables the special generators */
#define G_PLACED_ENABLE 0x8021CE84u    /* int32 [C]: non-zero: class-4 items place their creature */
#define G_ITEMS_FROZEN 0x8021CC6Cu     /* int32 [C]: non-zero: class-8 items reset (also stops creature spawns) */
#define G_TRIGGER_MASK 0x8021CCA8u     /* int32 [C]: player mask that class-5 triggers with flag 0x400 must see */
#define G_CAMERA_FOCUS_ITEM 0x8021CDB4u /* int32 [C]: class-12 item (index) that holds the camera, -1 none */
#define G_LEVEL_EVENT_SEEN 0x8021CD88u /* int32 [C]: G_LEVEL_EVENT_COUNT at the end of the last update */
#define G_LEVEL38_TARGET 0x80229460u   /* float[3] [C]: point the class-10 subtype-0x33 decorations fly away from */
#define G_AMBIENT_PRIO 0x8021CD98u     /* int32 [C]: priority of the ambience chosen by class-13 emitters */
#define G_AMBIENT_MODE 0x8021CD54u     /* int32 [C]: its mode word */
#define G_PLAYER_POS0 0x8021E424u      /* float[3]: position of player 0 (G_PLAYERS + PL_POS) */
#define G_SPIN_STEPS 0x80128DF8u       /* float[8] (rodata): -4 -3 -2 -1 1 2 3 4 */
#define G_CREATURE_NAMES 0x8015336Cu   /* gaddr[] (data): creature kind names ("SCORPION" ...) */
#define G_SPAWN_REASONS 0x80154054u    /* gaddr[5] (data): spawn failure texts, indexed by ~result */
#define STR_BAD_ENEMYINFO 0x80128D80u  /* "Bad EnemyInfo: type %s subtype %d not loaded" */
#define STR_NOT_GENERATED 0x80128DB0u  /* "EnemyInfo didn't generate %s(ai=%d, reason=%s)" */
#define STR_MULTI_SOUNDS 0x80128DE0u   /* "Multiple active sounds" */

/* guest routines that are not decompiled */
#define FN_EU_DEBUG_PRINTF 0x800C4784u  /* DebugPrintf(fmt, ...) */
#define FN_EU_MISC_PER_FRAME 0x800148E8u /* GameMiscPerFrame() */
#define FN_EU_SPAWN 0x800268F8u        /* int enemy_800268f8(pos, kind, level, dir, float radius, ai, gaddr item, int silent): creature index or < 0 */
#define FN_EU_STEP_CHECK 0x80026CFCu   /* int enemy_80026cfc(int creature, const float *pos): 0 placed, -1 blocked */
#define FN_EU_EMIT_START 0x80047C74u   /* int16 EnemyUpdateAll_helper_7c74(int sound, pos, float volume, int mode) */
#define FN_EU_EMIT_STOP 0x80047DE0u    /* EnemyUpdateAll_helper_7de0(int sound) */
#define FN_EU_SOUND_SPAWN 0x8004A730u  /* game_sound_8004a730(pos) */
#define FN_EU_SOUND_POST 0x8004AA98u   /* EnemyUpdateAll_helper_aa98(pos) */
#define FN_EU_SOUND_TURN 0x8004AB9Cu   /* EnemyUpdateAll_helper_ab9c(int mode, pos) */
#define FN_EU_SOUND_DOOR 0x8004B4E0u   /* game_sound_8004b4e0(pos, int kind) */
#define FN_EU_SOUND_GATE_OPEN 0x8004B54Cu  /* game_sound_8004b54c(pos) */
#define FN_EU_SOUND_GATE_CLOSE 0x8004B590u /* game_sound_8004b590(pos) */
#define FN_EU_SOUND_LIFT 0x8004AC7Cu   /* int ElevatorSound(int mode, pos, int kind) */
#define FN_EU_MISSILE 0x8008B014u      /* missiles_8008b014(int kind, int owner, const float *pos) */
#define FN_EU_DEMO_RECORD 0x80092B0Cu  /* demo_record_80092b0c(int item, int player, const float *pos) */
#define FN_EU_POPUPS_RESET 0x80019C90u /* PickupPopupsReset() */

/* functions */
int32_t EnemyIsOnScreen(gaddr item);                                  /* 0x8003D6D4 */
float EnemyNearestPlayerDist(const float *pos);                       /* 0x8003D750 */
void GeneratorPaceUpdate(void);                                       /* 0x8003D8C8 */
int32_t GeneratorMaxAlive(const ItemGenerator *gen);                  /* 0x8003DA24 */
int32_t GeneratorTimerDue(gaddr item, const float *pos, int32_t max_alive, int32_t on_screen); /* 0x8003DAF8 */
void GeneratorNextDelay(gaddr item, int32_t max_alive);               /* 0x8003DBA4 */
void GeneratorSpawnSpecial(gaddr item, int32_t mode);                 /* 0x8003DC18 */
void GeneratorPlaceSideStep(ItemGenerator *gen, int32_t creature);    /* 0x8003DDA4 */
void GeneratorPlaceChained(ItemGenerator *gen, int32_t creature);     /* 0x8003E0AC */
void GeneratorPlaceFanned(ItemGenerator *gen, int32_t creature);      /* 0x8003E138 */
float NearestPlayerDistAll(const float *pos);                         /* 0x8003E228 */
gaddr ItemNearestTarget(const float *pos, float radius, int32_t type, float *near_marked, float *near_any); /* 0x8003E300 */
void ItemMarkNearestPost(const float *pos);                           /* 0x8003E4B8 */
void WorldObjectsUpdate(void);                                        /* 0x8003E518 */
void EnemyUpdateAll(void);                                            /* 0x8003EA7C */

#endif
