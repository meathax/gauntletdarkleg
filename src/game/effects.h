/* Module "effects" (0x800711BC .. 0x80074C70, link order): the effect
 * definition table, the 48 effect slots, their allocation, start, release and
 * the per-frame trail update.  The setters of the second half of the effect
 * API (0x80074C70 ..) are in module "collision" (collision_effects.c).
 *
 * The effect slot (Effect) is in src/include/gdl_structs.h, shared with the
 * setters of collision.h. */
#ifndef GDL_EFFECTS_H
#define GDL_EFFECTS_H
#include <stddef.h>
#include <stdint.h>
#include "gdl_game.h"
#include "gdl_structs.h"

/* ---- effect definition: table at 0x8022CF30, 0x92 entries of 0xC bytes ----
 * Entries 0x00..0x33 come from the built-in name table, 0x34..0x42 are the
 * level and legend effects of EffectsInit, 0x43.. are custom effects added by
 * EffectAddCustom. */
typedef struct EffectDef {
    gaddr tree;           /* +00 [C] atree set (AtreeMatch result); 0 = undefined */
    int32_t depth_bias;   /* +04 [C] MBNodeSetDepthBias of the effect node */
    int32_t transparency; /* +08 [C] MBNodeSetTransparency of the effect node */
} EffectDef;
GDL_OFFSET(EffectDef, depth_bias, 0x04); GDL_SIZE(EffectDef, 0x0C);

/* Built-in definition name table at 0x8012D8F8, 0x34 entries. */
typedef struct EffectDefName {
    char name[0x20];      /* +00 [C] atree name in the weapons file */
    int32_t depth_bias;   /* +20 [C] */
    int32_t transparency; /* +24 [C] */
} EffectDefName;
GDL_SIZE(EffectDefName, 0x28);

/* The effect slot (Effect, table at 0x8022D610, 48 slots of 0xD8 bytes) is in src/include/gdl_structs.h. */

#define EFFECT_SLOTS 0x30                 /* slots in the table */
#define EFFECT_DEFS 0x92                  /* definitions in the table */
#define EFFECT_DEF_CUSTOM 0x43            /* first custom definition */
#define EFFECT_CUSTOM_MAX 0x4F            /* custom definitions EffectAddCustom may add */
#define EFFECT_HAS_SCALE_NODE 0x00000020u /* [C] scale_node is valid */
#define EFFECT_SPIN           0x00004000u /* [I] set by EffectSetSpin */
#define EFFECT_KEEP_MATRIX    0x00020000u /* [C] EffectReset leaves the node rotation alone */
#define EFFECT_HAS_TRAIL      0x00040000u /* [C] set by EffectAddTrail */
#define EFFECT_ONE_SHOT       0x20000000u /* [C] the animation does not loop */
#define EFFECT_HAS_OWNER      0x40000000u /* [I] set by EffectSetOwner */
#define EFFECT_BUILD_IN_LAYER 0x00002000u /* [C] build flag: the node goes under G_MB_LAYER_0 instead of G_EFFECT_ROOT */

/* ---- globals ---- */
#define G_EFFECTS 0x8022D610u          /* Effect[48]: slot table */
#define G_EFFECT_DEFS 0x8022CF30u      /* EffectDef[0x92] */
#define G_EFFECT_COUNT 0x8021CF88u     /* int32: slots in use (high-water mark) */
#define G_EFFECT_CUSTOM_COUNT 0x8021CF9Cu /* int32: custom definitions added */
#define G_EFFECT_ROOT 0x8021CF80u      /* gaddr: MBNode parent of the effect nodes (type 0xB) */
#define G_EFFECT_TEX_WHITE 0x8021CF74u /* int32 [I]: texture "AAAWHITE" */
#define G_EFFECT_TEX_SILVER 0x8021CF98u /* int32 [I]: texture "CHROMESILVER" */
#define G_EFFECT_TEX_GOLD 0x8021CF90u  /* int32 [I]: texture "CHROMEGOLD" */
#define G_EFFECT_TEX_SPLASH 0x8021CF94u /* int32 [I]: texture "SPLASH" */
#define G_EFFECT_TEXMOD_LIGHT 0x8021CF84u /* int32 [I]: texmod "DEATHLIGHT" */
#define G_EFFECT_TEXMOD_DEATH 0x8022FE90u /* int32[5] [I]: texmods "DEATHBLOOD"/"DEATHMAGIC", FIRE, ELEC, LIGHT, ACID */
#define G_EFFECT_TEXMOD_GOLEM 0x8021CF78u /* int32 [I]: texmod "DEATHGOLEM" or 0 */
#define G_EFFECT_TEXMOD_ALT 0x8021CF8Cu   /* int32 [I]: texmod "DEATHALT" or -1 */
#define G_NO_BLOOD 0x8021CC70u          /* int32: non-zero selects the non-blood hit effects and DEATHMAGIC */
#define G_EFFECT_NAMES 0x8012D8F8u      /* EffectDefName[0x34] */
#define G_LEVEL_FILES 0x80226590u       /* gaddr[0x29] [I]: atree file of each level-file slot (0x18: legend file) */
#define G_LEVEL_FILE_GENFX 0x80226680u  /* int32[0x29] [I]: set when the slot supplied a GENFX effect */
#define G_LEVEL_FILE_KIND 0x80226B30u   /* int32[0x29] [I]: 4 = no SUICIDEEXP from this slot */
#define G_WEAPONS_TREE 0x8021CD90u      /* gaddr: "weapons" atree file (built-in effects) */
#define G_POWERUPS_TREE 0x8021CD48u     /* gaddr: "powerups" */
#define G_ITEMS_TREE_COMMON 0x8021CD7Cu /* gaddr */
#define G_ITEMS_TREE_LEVEL 0x8021CD78u  /* gaddr */
#define G_LEVEL_STATE 0x8021D16Cu       /* int32: current level; negative while loading the common items */
#define G_STUMP_MODE 0x8021CE70u        /* int32 [I]: non-zero on level 31 turns custom effect STUMPL into STUMPLQ */
#define G_WEAPONS_TEXMOD 0x8021CD50u    /* int32 */
#define G_POWERUPS_TEXMOD 0x8021CDB0u   /* int32 */
#define G_ANIM_TIME 0x8021CF4Cu         /* float: animation clock, seconds */
#define G_MB_FLUSH_SORT_NODE 0x8021D184u /* gaddr */
#define G_MB_LAYER_0 0x8021D198u        /* gaddr */
#define G_MAT3_IDENTITY 0x80158D60u     /* float[9] */
#define G_COLL_PROBE_RESULT 0x8022FEC0u /* CollProbeVertical result: matrix first */
#define G_GAME_CAMERA_0 0x8022C290u     /* GameCamera[0] */
#define G_PLAYER_STATE 0x8021DA98u      /* player records, stride 0x964, indexed by Effect.param_a8 (= player + 1) */
/* EffectsUpdate */
#define G_PAUSED 0x8021CBB4u            /* int32: game paused */
#define G_HELP_PAUSE 0x8021D0C4u     /* int32 [I]: non-zero stops the effect update (19 readers) */
#define G_FLOOR_DEFAULT_Y 0x8021CE60u   /* float [I]: level floor height; effects 25 below it are released */
#define G_LOOK_UP 0x8022C2ACu           /* float[3] [I]: up vector of MatLookAlong for effects that face their motion */
#define G_PLAYER_BASE 0x8021DA8Cu       /* player records minus one stride: + 0x964 * (player + 1) = G_PLAYERS + 0x964 * player */
#define G_PLAYERS 0x8021E3F0u    /* player records, stride 0x964 (also in frame_misc.h): +0x00 gaddr, +0x50 position, +0xC8 state (1 = in play), +0x7E0 float radius, +0x874 float hit-again time */
#define G_CRITTERS_ON 0x8021D15Cu       /* int32 [C]: critter records in use (critter.h) */
#define G_STUMP_EFFECT 0x8021CE80u      /* int32 [I]: effect id started on the stump (level 0x20) */
#define G_ITEM_TYPES 0x8022C054u        /* gaddr [I]: item type table, 0x50 bytes per entry, first word the class (4 = ...) */
#define G_WORLD_HIT_SOUND 0x8022FF74u   /* int32 [I]: CollTraceAll hit a surface with its own hit sound */
#define G_WORLD_HIT_NORMAL 0x8022FF0Cu  /* float[3] [I]: normal of the last CollTraceAll hit */
#define T_PARTICLE_COLOURS 0x8012D8E0u  /* uint32[6]: ARGB colours red, green, blue, yellow, magenta, cyan */
#define STR_SEETHROUGH 0x8012E398u      /* "SEETHROUGH" */
#define STR_PBOSSQEYEBALL 0x8012E3A4u   /* "PBOSSQEYEBALL" */
#define STR_BOSSGEN_FX 0x8012E3B4u      /* "BOSSGEN" (a second copy of the string; items.h has STR_BOSSGEN 0x80128A1C) */

/* hit effect tables (int32[5], indexed by element 0..4 = normal, fire, electric, lightning, acid;
 * the original indexes them with any value 0..15) */
#define T_EFFECT_SPARK 0x8012E118u
#define T_EFFECT_HIT 0x8012E12Cu
#define T_EFFECT_DIE 0x8012E140u
#define T_EFFECT_BLOOD_HIT 0x8012E154u
#define T_EFFECT_BLOOD_DIE 0x8012E168u
#define T_EFFECT_TREE_HIT 0x8012E17Cu
#define T_EFFECT_TREE_DIE 0x8012E190u

/* ---- functions ---- */
static inline Effect *EffectAt(int32_t id) { return GPTR(Effect, G_EFFECTS + (uint32_t)id * 0xD8u); }
static inline EffectDef *EffectDefAt(int32_t index) { return GPTR(EffectDef, G_EFFECT_DEFS + (uint32_t)index * 0xCu); }

int32_t EffectAddCustom(gaddr file, gaddr name, int32_t depth_bias, int32_t transparency);       /* 0x800711BC */
void EffectDefClear(int32_t index);                                                              /* 0x800713CC */
int32_t EffectFind(int32_t index, gaddr file, gaddr name, int32_t depth_bias, int32_t transparency, int32_t report); /* 0x800713EC */
void EffectsInit(void);                                                                          /* 0x800714D4 */
void EffectReset(int32_t id);                                                                    /* 0x80071B58 */
void EffectFree(uint32_t id);                                                                    /* 0x80071C1C */
int32_t EffectKillAttached(int32_t id, gaddr node, int32_t owner, int32_t mode);                 /* 0x80071D6C */
void EffectsKillAttached(gaddr node, int32_t mode, int32_t owner);                               /* 0x80071E60 */
void EffectSetDef(int32_t id, int32_t def, uint32_t flags);                                      /* 0x80071EFC */
void EffectSnapToFloor(int32_t id, gaddr matrix);                                                /* 0x80072028 */
gaddr EffectNode(int32_t id);                                                                    /* 0x800720E0 */
int32_t EffectAlloc(void);                                                                       /* 0x80072108 */
void EffectTrailUpdate(Effect *e, const float *origin);                                          /* 0x800721E4 */
int32_t EffectHitFlag(gaddr target, uint32_t flags);                                             /* 0x80072454 */
void EffectsUpdate(void);                                                                        /* 0x800724C4 */
int32_t EffectCreate(gaddr tree, gaddr pos, float duration, uint32_t flags, uint32_t build_flags); /* 0x80074530 */
int32_t EffectStart(uint32_t type, gaddr pos, float duration, uint32_t flags, uint32_t build_flags); /* 0x800746F0 */
void EffectSetScale(int32_t id, float sx, float sy, float sz);                                   /* 0x800747D8 */
int32_t EffectStartHit(gaddr pos, uint32_t element, int32_t dying, int32_t target_kind, float scale); /* 0x80074864 */
int32_t EffectStartHitPlain(gaddr pos, uint32_t element, int32_t dying);                         /* 0x800749EC */
int32_t EffectStartHitBlood(gaddr pos, uint32_t element, int32_t dying);                         /* 0x80074A4C */
int32_t EffectStartSpark(gaddr pos, uint32_t element);                                           /* 0x80074AE4 */
void EffectSetParent(int32_t id, gaddr parent);                                                  /* 0x80074B48 */
void EffectSetTransform(int32_t id, gaddr rotation, gaddr pos);                                  /* 0x80074BA8 */
void EffectSetSoundUser(int32_t id, int32_t sound, uint32_t user_b8, uint32_t user_bc);          /* 0x80074C38 */

#endif
