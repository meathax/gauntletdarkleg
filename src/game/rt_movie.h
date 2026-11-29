/* Module rt_movie (0x8009C044 .. 0x8009D1C8): real-time (in-engine) cut scenes, and a few boss-fight helpers
 * that the linker placed after them.
 *
 * A real-time movie is a resource file ("movie.wad" of an animation file) with five chunks: ANIM (animation
 * trees to build and play), PROP (named nodes of those trees shown or hidden in a frame window), CAMS
 * (cameras taken from tree nodes), WRLD (a world loaded under the movie) and TEXM (texture flip-books).
 * RTMovieLoad reads it, RTMovieStart builds the trees and binds the nodes, RTMovieUpdate plays one step and
 * returns the movie time.  In this executable the movie player is debug code: the only loader call is in
 * GameInit's test branch and the only start / update / release calls are in the debug viewer
 * viewers_FrameAmbient_9ac8 (no caller); none of it runs in normal play (soak coverage, round 3).
 *
 * The boss helpers: the boss state reset of a level start, the boss locator (TransmitterAdd type 6), the
 * direction to the nearest boss part (player aiming), the spawn of two creatures by an effect in level 0x28, the boss-camera
 * hold flag, and two routines without callers.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use elsewhere or from the data. */
#ifndef GDL_GAME_RT_MOVIE_H
#define GDL_GAME_RT_MOVIE_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- chunk entries (the resource file is read in place; ResDirGet returns pointers into it) ---- */
typedef struct RTMovieAnimDef {   /* ANIM: one animation tree */
    char name[0x10];              /* +00 [C] atree set in the movie's animation file */
    uint16_t pad_10;              /* +10 */
    uint16_t flags;               /* +12 [C] 1: show the first frame before start, 2: hold the last frame after end */
    int16_t start;                /* +14 [C] first movie frame */
    int16_t end;                  /* +16 [C] last movie frame; negative: play on (looping) */
} RTMovieAnimDef;
GDL_OFFSET(RTMovieAnimDef, flags, 0x12); GDL_OFFSET(RTMovieAnimDef, end, 0x16); GDL_SIZE(RTMovieAnimDef, 0x18);

typedef struct RTMovieAtree {     /* one built tree, the array RTMovieAtreesBuild allocates */
    gaddr def;                    /* +00 [C] RTMovieAnimDef */
    Atree atree;                  /* +04 [C] the tree (atree.anim.frames: frames of sequence 0) */
    gaddr node;                   /* +4C [C] MBNode the tree root hangs under */
} RTMovieAtree;
GDL_OFFSET(RTMovieAtree, atree, 0x04); GDL_OFFSET(RTMovieAtree, node, 0x4C); GDL_SIZE(RTMovieAtree, 0x50);

typedef struct RTMovieProp {      /* PROP: a node of a tree, flagged in its window */
    char name[0x10];              /* +00 [C] node name */
    int16_t atree;                /* +10 [C] tree index; negative ends the list */
    uint16_t flags;               /* +12 [C] 1, 2, 4: node flags 3, 1, 0x200000 set in the window */
    int16_t start;                /* +14 [C] */
    int16_t end;                  /* +16 [C] negative: open */
    gaddr node;                   /* +18 [C] MBNode found by RTMoviePropsBind (0: the list ends) */
} RTMovieProp;
GDL_OFFSET(RTMovieProp, atree, 0x10); GDL_OFFSET(RTMovieProp, node, 0x18); GDL_SIZE(RTMovieProp, 0x1C);

typedef struct RTMovieCamera {    /* CAMS: a camera on a tree node */
    char name[0x10];              /* +00 [C] node name */
    int16_t atree;                /* +10 [C] tree index; negative ends the list */
    int16_t fov;                  /* +12 [C] field of view in degrees (0: unchanged) */
    int16_t start;                /* +14 [C] */
    int16_t end;                  /* +16 [C] negative: open */
    float pos[3];                 /* +18 [C] offset added to the node position */
    float angles[3];              /* +24 [C] offset added to the node angles */
    gaddr node;                   /* +30 [C] MBNode (0: the identity matrix) */
} RTMovieCamera;
GDL_OFFSET(RTMovieCamera, fov, 0x12); GDL_OFFSET(RTMovieCamera, pos, 0x18); GDL_OFFSET(RTMovieCamera, node, 0x30);
GDL_SIZE(RTMovieCamera, 0x34);

typedef struct RTMovieWorld {     /* WRLD: the world of the movie (only the first entry is used) */
    char name[0x10];              /* +00 [C] world, loaded as "levels/<name>" */
    int32_t world;                /* +10 [C] world number (world_80050b14) */
    gaddr anim_file;              /* +14 [C] the world's animation file (its texture animations run) */
} RTMovieWorld;
GDL_OFFSET(RTMovieWorld, world, 0x10); GDL_OFFSET(RTMovieWorld, anim_file, 0x14);

typedef struct RTMovieTex {       /* TEXM: a texture flip-book on a tree node, or on a texture record */
    char name[0x10];              /* +00 [C] node name */
    char first[0x10];             /* +10 [C] texture of frame 0 (the frames follow it) */
    char target[0x10];            /* +20 [C] texture replaced when there is no node */
    int16_t atree;                /* +30 [C] tree index; negative: skipped */
    uint16_t flags;               /* +32 [C] 1: frame 0 before start, 2: hold the last frame, 0x1000: loop */
    int16_t start;                /* +34 [C] */
    int16_t end;                  /* +36 [C] negative: open */
    int16_t count;                /* +38 [C] frames */
    uint16_t pad_3a;              /* +3A */
    int32_t base;                 /* +3C [C] texture id of frame 0 */
    int32_t target_id;            /* +40 [C] texture id of target (its low half is the override selector) */
    int32_t frame;                /* +44 [C] frame shown, -1: none */
    gaddr node;                   /* +48 [C] MBNode */
} RTMovieTex;
GDL_OFFSET(RTMovieTex, atree, 0x30); GDL_OFFSET(RTMovieTex, count, 0x38); GDL_OFFSET(RTMovieTex, base, 0x3C);
GDL_OFFSET(RTMovieTex, node, 0x48); GDL_SIZE(RTMovieTex, 0x4C);

typedef struct RTMovie {          /* 0x4C bytes; the default record is G_RTMOVIE */
    int32_t loaded;               /* +00 [C] set by the parser (critter_8009bf88) */
    int16_t passes;               /* +04 [C] times the movie reached its end */
    int16_t ended;                /* +06 [C] 1 in the step that reached the end */
    int32_t time;                 /* +08 [C] movie frame (time units added per step) */
    uint32_t dir[3];              /* +0C [C] ResDir reader of the resource file */
    int32_t model_set;            /* +18 [C] model set of the animation file (texture lookups) */
    gaddr anim_file;              /* +1C [C] animation file */
    int32_t anim_count;           /* +20 [C] ANIM */
    gaddr anims;                  /* +24 [C] RTMovieAnimDef[] */
    gaddr atrees;                 /* +28 [C] RTMovieAtree[] (RTMovieStart) */
    int32_t prop_count;           /* +2C [C] PROP */
    gaddr props;                  /* +30 [C] */
    int32_t camera_count;         /* +34 [C] CAMS */
    gaddr cameras;                /* +38 [C] */
    int32_t world_count;          /* +3C [C] WRLD */
    gaddr worlds;                 /* +40 [C] */
    int32_t tex_count;            /* +44 [C] TEXM */
    gaddr texs;                   /* +48 [C] */
} RTMovie;
GDL_OFFSET(RTMovie, time, 0x08); GDL_OFFSET(RTMovie, model_set, 0x18); GDL_OFFSET(RTMovie, atrees, 0x28);
GDL_OFFSET(RTMovie, texs, 0x48); GDL_SIZE(RTMovie, 0x4C);

/* ---- globals ---- */
#define G_RTMOVIE 0x80237AD0u          /* RTMovie [C]: the record used when a caller passes 0 */
#define G_RTM_TEX_NONE 0x802041C4u     /* int32 [C]: texture "xlu" (a flip-book before its window) */
#define G_RTM_TEX_DEBUG 0x802041C8u    /* int32 [C]: texture "aaawhite" (every flip-book while G_GAME_FLAGS bit 1) */
#define G_RTM_WORLD_TREE 0x8022C06Cu   /* gaddr [C]: animation file of the world (world_80050b14 loads it here) */
#define G_RTM_CAM_ROT 0x801570CCu      /* float[3] [C]: free-camera angles, else added to the movie camera's */
#define G_RTM_CAM_POS 0x801570D8u      /* float[3] [C]: free-camera position, else added */
#define G_MOVIE_CAMERA 0x8021CC4Cu     /* int32 [C] (game_main.h): a movie owns the camera */
#define G_GAME_FLAGS 0x8021CCF0u       /* u32 [C]: bit 1 debug white textures, bit 2 free camera */
#define G_MAT3_IDENTITY 0x80158D60u    /* float[12] [C]: identity 3x4 */

/* boss helpers */
#define G_BOSS_FIGHT 0x8021D168u       /* gaddr [C]: boss record during a boss fight (CritterCreate), 0 otherwise */
#define G_BOSS_SPAWN_POS 0x80237B20u   /* float[3] [C]: position of the boss locator */
#define G_BOSS_FOLLOW 0x801570E4u      /* int32 [C]: set by BossFightStart; non-zero selects BossCamUpdateFollow, and MissileHitCreature counts a hit on a creature of the level only while it is 0 */
#define G_BOSS_DEFEATED 0x801570E8u    /* int32 [C] (boss_hud.h) */
#define G_BCAM_HOLD 0x801570ECu        /* int32 [C] (boss_camera.h): keep the look-at point */
#define G_BCAM_EFFECT 0x8021D170u      /* int32 [C] (boss_camera.h): effect the camera follows, -1 none */
#define G_BOSS_LOOT_COUNT 0x8021D160u  /* int32 [C] (boss_hud.h) */
#define G_HM_BG 0x802041E0u            /* gaddr[3][2] [C] (boss_hud.h) */
#define G_HM_FG 0x802041F8u            /* gaddr[3][2] [C] (boss_hud.h) */
#define G_LEVEL_STATE 0x8021D16Cu      /* int32 [C]: current level */
#define G_CREATURES 0x80220BB0u        /* creature records, stride 0x368 [C] */
#define G_RTM_SPAWN_ANGLES 0x801570F0u /* float[2] [C]: +pi/4, -pi/4 (initialised data) */

/* ---- strings ---- */
#define STR_RTM_WAD 0x80132EDCu        /* "movie.wad" */
#define STR_RTM_XLU 0x80132EE8u        /* "xlu" */
#define STR_RTM_WHITE 0x80132EECu      /* "aaawhite" */
#define STR_RTM_NO_ATREE 0x80132EF8u   /* "RTMovie can not find anim atree %s" */
#define STR_RTM_CAM_OBJECT 0x80132F1Cu /* "BLU_ARROWL1" */
#define STR_RTM_WORLDS 0x80132F28u     /* "MOVIE has > 1 world, only using first" */
#define STR_RTM_LEVELS 0x80132F50u     /* "levels/%s" */
#define STR_RTM_CAM_POS 0x80132F5Cu    /* "CAM POS: %.2f %.2f %.2f PYR: %.2f %.2f %.2f  " */

/* ---- original routines called through the bridge ---- */
#define FN_RTM_ATREE_FILE_LOAD 0x8004E708u /* int world_Anim_e708(name, gaddr *file, int, int): model set */
#define FN_RTM_FILE_LOAD 0x800C5228u   /* gaddr FileLoad(name, ext) */
#define FN_RTM_PARSE 0x8009BF88u       /* void critter_8009bf88(RTMovie *, gaddr data): ResDir chunks */
#define FN_RTM_ALLOC 0x800C54A0u       /* gaddr game_services_800c54a0(size): game heap */
#define FN_RTM_ATREE_BUILD 0x8006D7A0u /* gaddr AtreeBuild(set, Atree *, name, flags) */
#define FN_RTM_DEBUG_PRINTF 0x800C4784u /* DebugPrintf(fmt, ...) */
#define FN_RTM_SPRINTF 0x8011BA20u     /* sprintf */
#define FN_RTM_WORLD_LOAD 0x80050B14u  /* int world_80050b14(name, 1, -1) */
#define FN_RTM_WORLD_NODES 0x8004DD6Cu /* world_8004dd6c(parent) */
#define FN_RTM_WORLD_START 0x8004DBE8u /* world_8004dbe8(void) */
#define FN_RTM_DEBUG_TEXT 0x800C3F74u  /* game_services_800c3f74(column, line, fmt, ...) */
#define FN_RTM_CRITTER_CREATE 0x80094F14u /* gaddr CritterCreate(type, subtype, const float *matrix) */
#define FN_RTM_SPAWN 0x800268F8u       /* int enemy_800268f8(pos, kind, level, dir, float, int, int, int) */

/* ---- functions ---- */
int32_t RTMovieLoad(gaddr movie, gaddr name);                                        /* 0x8009C044 */
gaddr RTMovieAtreesBuild(gaddr defs, int32_t count, gaddr file, gaddr parent);       /* 0x8009C0F4 */
void RTMoviePropsBind(gaddr props, int32_t count, gaddr atrees);                     /* 0x8009C21C */
int32_t RTMovieCamerasBind(gaddr cams, int32_t count, gaddr atrees);                 /* 0x8009C2A0 */
void RTMovieWorldLoad(gaddr worlds, int32_t count, gaddr parent);                    /* 0x8009C354 */
void RTMovieTexturesBind(gaddr texs, int32_t count, int32_t model_set, gaddr atrees); /* 0x8009C3E4 */
void RTMovieStart(gaddr movie, gaddr parent);                                        /* 0x8009C4C4 */
void RTMovieCameraRelease(void);                                                     /* 0x8009C574 */
int32_t RTMovieAtreesUpdate(int32_t time, gaddr defs, int32_t count, gaddr atrees);  /* 0x8009C580 */
int32_t RTMoviePropsUpdate(int32_t time, gaddr props, int32_t count);                /* 0x8009C720 */
int32_t RTMovieCamerasUpdate(int32_t time, gaddr cams, int32_t count);               /* 0x8009C848 */
void RTMovieWorldUpdate(int32_t time, gaddr worlds, int32_t count);                  /* 0x8009CB80 */
int32_t RTMovieTexturesUpdate(int32_t time, gaddr texs, int32_t count);              /* 0x8009CBAC */
float RTMovieUpdate(gaddr movie, int32_t step);                                      /* 0x8009CD4C */
void BossStateReset(void);                                                           /* 0x8009CE58 */
void BossLocatorAdd(gaddr matrix);                                                   /* 0x8009CEE0 */
gaddr BossFightRecordPos(void);                                                      /* 0x8009CF54 */
float BossAimDirection(gaddr pos, gaddr facing, gaddr out);                          /* 0x8009CF74 */
void BossSpawnGuards(gaddr matrix);                                                  /* 0x8009D004 */
void LaunchVelocity(float *out, const float *dist, const float *accel, float t);     /* 0x8009D164 */
void BossCamHoldSet(void);                                                           /* 0x8009D1B8 */

#endif
