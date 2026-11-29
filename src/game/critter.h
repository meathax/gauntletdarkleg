/* Module "critter" (0x80092FA4 .. 0x8009C044): critters, the big multi-part
 * creatures of the boss levels (the castle and desert bosses, their parts).
 *
 * A critter is a record of 0x288 bytes in the table G_CRITTERS
 * (G_CRITTERS_ON records in use).  A critter with parts is a chain: the main
 * record has parent 0 and links its parts through +0x224 (next); every part
 * has parent +0x228 = the main record.  Each record points at its type
 * record (0x118 bytes, built from a critter file by CritterHeaderParse);
 * the types are in G_CRITTER_TYPES (6 subtypes per type).  Hit zones
 * ("parts" of a record, 0x4C bytes each) are at +0x270.
 *
 * Offsets are named here as CRT_* (critter record), CTY_* (type record),
 * CZN_* (hit zone) and CZD_* (hit-zone definition); [C] means the code of
 * this module proves the meaning, [I] that it is inferred.
 */
#ifndef GDL_GAME_CRITTER_H
#define GDL_GAME_CRITTER_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- globals ---- */
#define G_CRITTERS      0x80236990u /* critter records [C], stride 0x288 */
#define CRITTER_SIZE    0x288u
#define G_CRITTER_TYPES 0x802373B0u /* gaddr[][6] [C] loaded type record by type and subtype (0x18 bytes per type) */
#define G_CRITTERS_ON   0x8021D15Cu /* int32 [C] records in use (the iterators run to it); same value as effects.h */
#define G_CRITTER_ITER  0x802041C0u /* int32 [C] next record of the query iterators (CritterQueryNext / ...Segment) */
#define G_CRITTER_FRAME 0x8021D134u /* int32 [C] critter update count (one per frame), compared with type file +0x1E */
#define G_CRITTER_PLAYERS 0x8021D150u /* int32 [C] players in play (state 1), counted every frame */
#define G_PLAYERS_CRT   0x8021E3F0u /* player records, stride 0x964 (+0xC8 state: 1 = in play) */
#define PLAYER_SIZE_CRT 0x964u
#define G_GAME_TIME_CRT 0x8021CF58u /* float seconds (gdl_game.h G_GAME_TIME) */

/* ---- critter record (0x288 bytes) ---- */
#define CRT_TYPE      0x000u /* gaddr [C] type record (0: free record) */
#define CRT_STATE     0x004u /* uint32 [C] 0, 1: not targetable; 3: main body that dies with its parts */
#define CRT_NODE      0x008u /* gaddr [C] MBNode */
#define CRT_MATRIX    0x00Cu /* float[12] [C] world matrix; position +0x30 */
#define CRT_POS       0x030u /* float[3] [C] */
#define CRT_BASE      0x040u /* float[3] [C] position, y raised by type +0xA8 */
#define CRT_CENTRE    0x04Cu /* float[3] [C] aim / hit centre: position, y raised by type +0xAC */
#define CRT_PART_NODES 0x098u /* gaddr [C] animation parts, 0xC4 bytes each, node at +0 */
#define CRT_MODEL     0x0A4u /* gaddr [C] MBNode of the model (flash, brightness, hide flag 0x40) */
#define CRT_SHADOW    0x0A8u /* gaddr [C] shadow object (+0x3C matrix, +0x60 position) or 0 */
#define CRT_FLASH_NODE 0x0C0u /* gaddr [C] node passed to FlashEffectStep (flag 0x10 held during the step) */
#define CRT_FLASH_STATE 0x0C4u /* FlashState [C] */
#define CRT_ATREE     0x058u /* Atree [C] animation tree of the record (AtreeSetFrame) */
#define CRT_FIGHT_SCALE 0x0F4u /* float [C] fight scale (CritterFightScale; attack health windows, idle below 0.8); +0xF8 its inverse */
#define CRT_YAW_WANT  0x0DCu /* float [C] wanted yaw */
#define CRT_YAW       0x0E0u /* float [C] yaw; the matrix is the rotation about y by it */
#define CRT_DAMAGE_SCALE 0x0FCu /* float [C] type +0xCC / health (CritterDamageScale) */
#define CRT_MOVE      0x100u /* int16 [C] current move, index into type +0x100 (0x80 each), -1 none */
#define CRT_NEXT_MOVE 0x102u /* int16 [C] move chosen this frame, -1 none */
#define CRT_GROUP     0x104u /* int16 [C] move group (type +0x104 table), -1 none */
#define CRT_GROUP_STEP 0x108u /* int16 [C] step in the group */
#define CRT_TARGET_COUNT 0x112u /* int16 [C] targets (at most 4) */
#define CRT_TARGETS   0x114u /* [C] target entries, 0x20 bytes each (critter_target.c): +0 player, +8 distance */
#define CRT_AIM_POS   0x194u /* float[3] [C] position of the first target (ranged attacks) */
#define CRT_MOVE_USED 0x1ACu /* gaddr [C] float per move: game time of its last use */
#define CRT_GROUP_USED 0x1B0u /* gaddr [C] float per move group: game time of its last use */
#define CRT_METER     0x220u /* int16 [C] boss health meter, -1 none */
#define CRT_PARTS_ALIVE 0x223u /* uint8 [C] parts with health > 0 (main record) */
#define CRT_PART_NEXT 0x224u /* gaddr [C] next part of the chain */
#define CRT_PARENT    0x228u /* gaddr [C] main record of a part, 0 for a main record */
#define CRT_HEALTH    0x23Cu /* float [C] > 0 alive */
#define CRT_HITREC    0x240u /* float [C] damage taken since the last pain reaction, then 4 more words of the hit
                              * record; all cleared 3 s after the last hit (+0x254) and by a pain reaction */
#define CRT_HITREC_T  0x254u /* float [C] time of the last hit (0: none) */
#define CRT_HIT_ID    0x258u /* int16[4] [C] recent hitters */
#define CRT_HIT_UNTIL 0x260u /* float[4] [C] game time until which the hitter is remembered */
#define CRT_ZONES     0x270u /* gaddr [C] hit zones, CZN_SIZE each, type +0xF4 of them */
#define CRT_ZONE_HIT  0x274u /* int16 [C] zone found by the last zone query, -1 none */
#define CRT_WHITE     0x278u /* int16 [C] white-flash frames left, -1 idle */
#define CRT_FADE      0x27Au /* int16 [C] brightness, fades by 16 a frame */
#define CRT_TINT_TEX  0x27Cu /* uint32 [C] override texture of the tint */
#define CRT_TINT      0x280u /* int16 [C] tint time left in video fields; blinks below 180 */

/* ---- type record (0x118 bytes) ---- */
#define CTY_FLAGS     0x088u /* uint32 [C] 2: the critter has hit zones; 0x80: a fight starts when it lands on a floor marked 0x10 */
#define CTY_HEIGHT    0x08Cu /* float [C] body height (segment queries) */
#define CTY_RADIUS    0x090u /* float [C] body radius */
#define CTY_FLOOR_DY  0x0A4u /* float [C] height above the floor */
#define CTY_BASE_DY   0x0A8u /* float [C] base point above the position */
#define CTY_CENTRE_DY 0x0ACu /* float [C] hit centre above the position */
#define CTY_TURN_MAX  0x0B0u /* float [C] largest change of the wanted yaw per frame */
#define CTY_DAMAGE_BASE 0x0CCu /* float [C] numerator of the damage scale */
#define CTY_XP        0x0D0u /* float [C] experience for the kill (a fifth to every player in play) */
#define CTY_DAMAGE_TOTAL 0x0D8u /* float [C] damage of the whole fight (CritterDamageFactor), <= 0: none */
#define CTY_MOVE_COUNT 0x0ECu /* int16 [C] moves */
#define CTY_GROUP_COUNT 0x0F0u /* int16 [C] move groups */
#define CTY_ZONE_COUNT 0x0F4u /* int16 [C] hit zones */
#define CTY_FILE      0x0FCu /* gaddr [C] critter file record: +0x18 int16 behaviour kind, +0x1E int16 frame of the
                              * last texture tick, +0x20 gaddr animation file */
#define CTY_ANIM_SET  0x114u /* gaddr [C] animation set (+0x0C node definitions, +0x10 count); 0: not loaded */
#define CTY_MOVES     0x100u /* gaddr [C] moves, 0x80 each (+0x04 uint16 flags: 8 hides the model) */
#define CTY_GROUPS    0x104u /* gaddr [C] move groups, 0x44 bytes each: int16 move per step from +0x14 */
#define CZD_OFFSET    0x14u  /* float[3] [C] offset in the zone node */
#define G_CRT_ATTACKERS 0x80237AC0u /* float[4] [C] parts aiming at each player this frame (cleared by CritterFrameWordsClear) */
#define STR_CRT_NO_PSYS 0x80132D00u /* DebugPrintf format: no psys node (CritterPsysStart) */
#define STR_CRT_ONE_KILLFX 0x80132D20u /* DebugPrintf format: second killfx on one record */
#define FN_DEBUG_PRINTF_CRT 0x800C4784u /* DebugPrintf(fmt, ...) (shared model in the harness) */
#define G_STUMP_MODE_CRT 0x8021CE70u /* int32 (effects.h / player.h G_STUMP_MODE): 1, 2: kind 0x20 moves; 3: kind 0x22 */
#define G_CRT_FORCE_ON  0x80157098u /* int32 [I] debug: force the move kind in G_CRT_FORCE_KIND (used once) */
#define G_CRT_FORCE_KIND 0x8015709Cu /* int32 [I] -1 none */
#define G_CRT_PAIN_FACTOR 0x801570A4u /* float[] [C] pain factor by players in play (x 40 damage for a kind-0x22 move) */
#define G_CRT_PLAYER_SCALE 0x802375A0u /* float[] [C] per player, subtracted from type +0xCC (CritterDamageFactor) */
#define G_BOSS_DAMAGE_CRT 0x80237AB0u /* float[4] (player.h G_BOSS_DAMAGE): damage of each player in the boss fight */
#define G_CRT_GEN_COUNT 0x8021D14Cu /* int32 [C] special generators of the boss level: 0 not searched yet, -1 none */
#define G_CRT_GENS      0x80236950u /* int32[16] [C] their item indexes */
#define G_CRT_GEN_TIMERS 0x80237A70u /* float[16] [C] seconds until the generator is restored */
#define G_CRT_GEN_HIDE  0x8021D148u /* int32 [C] set when a type with a kind-6 animation part loads; hides the generators */
#define G_CRT_GEN_PICK  0x8021D138u /* int32 [C] random generator drawn when they are found */
#define G_DT_CRT        0x8021CF5Cu /* float seconds per logic frame (gdl_game.h G_DT) */
#define G_MAT_IDENTITY_CRT 0x80158D60u /* float[12] identity (mb_tree.h G_MB_IDENTITY_MATRIX) */
#define G_CRT_FIGHT_DELAY 0x8021D154u /* float [C] 0: a landing may start the boss fight; then game time + 2 */
#define G_FIELDS_CRT  0x8021CC98u /* uint16 video fields of this logic frame (boss_hud.h G_FIELDS_THIS_FRAME) */
#define G_EFFECT_TEX_WHITE_CRT 0x8021CF74u /* uint32 texture "AAAWHITE" (effects.h G_EFFECT_TEX_WHITE) */
#define G_COLL_PROBE_CRT 0x8022FEC0u /* CollProbeVertical default result: matrix, +0x28 floor y, +0x34 surface */

/* ---- hit zone (0x4C bytes) ---- */
#define CZN_SIZE      0x4Cu
#define CZN_DEF       0x00u  /* gaddr [C] definition */
#define CZN_ACTIVE    0x04u  /* gaddr [C] node the zone follows; 0: the zone is off (queries skip it) and follows the critter matrix */
#define CZN_MESH      0x08u  /* gaddr [C] MBNode that flashes when the zone is hit */
#define CZN_MATRIX    0x0Cu  /* float[12] [C] world matrix; position +0x30 */
#define CZN_FLASH     0x40u  /* int32 [C] flash frames left, -1 idle */
#define CZN_POS       0x30u  /* float[3] [C] world position */
#define CZN_HEALTH    0x44u  /* float [C] the zone is alive while +0x48 < +0x44 */
#define CZN_DAMAGE    0x48u  /* float [C] */
#define CZD_RADIUS    0x20u  /* float [C] */
#define CZD_REACH     0x24u  /* float [C] > 0: farthest distance the zone is aimed at */
#define CZD_AIM_WEIGHT 0x28u /* float [C] divides the aiming score */

/* ---- queries (critter_query.c) ---- */
float   CritterAimScore(gaddr crit, gaddr pos, gaddr facing, gaddr dir_out);         /* 0x800993BC */
gaddr   CritterAimNearest(gaddr pos, gaddr facing, gaddr dir_out, gaddr dist_out);  /* 0x8009960C */
void    CritterHitRemember(gaddr crit, int32_t id, float seconds);                  /* 0x800997CC */
int32_t CritterHitRecent(gaddr crit, int32_t id);                                   /* 0x80099888 */
int32_t CritterHitRecentChain(gaddr crit, int32_t id);                              /* 0x800998D4 */
void    CritterQueryReset(void);                                                    /* 0x80099950 */
int32_t CritterBodyInReach(gaddr crit, gaddr pos, float reach, gaddr facing, float cos_min, gaddr dir_out); /* 0x8009995C */
int32_t CritterZoneInReach(gaddr crit, gaddr pos, float reach, gaddr facing, float cos_min, gaddr dir_out); /* 0x80099A38 */
gaddr   CritterQueryNext(gaddr pos, float reach, gaddr facing, float cos_min, gaddr dir_out, int32_t id, float seconds); /* 0x80099BB4 */
int32_t CritterBodySegmentHit(gaddr crit, gaddr a, gaddr b, gaddr out, float radius, float len_xz2, float len_y2); /* 0x80099D48 */
int32_t CritterZoneSegmentHit(gaddr crit, gaddr a, gaddr b, gaddr out, float radius, float len_xz2, float len_y2); /* 0x80099DE0 */
gaddr   CritterQuerySegment(gaddr a, gaddr b, gaddr out, float radius, int32_t id, float seconds); /* 0x80099F48 */
void    CritterCountPlayers(void);                                                  /* 0x8009A114 */
int32_t CritterUpdateAll(void);                                                     /* 0x80098E1C */
void    CritterHitRecordExpire(gaddr crit);                                         /* 0x800988B8 */
void    CritterPartFollow(gaddr main, gaddr part);                                  /* 0x80098908 */

/* ---- per-frame update (critter_update.c) ---- */
int32_t CritterUpdateOne(gaddr crit);                                               /* 0x800989B8 */
void    CritterZonesFollow(gaddr crit);                                             /* 0x800941E4 */
void    CritterFlashUpdate(gaddr crit);                                             /* 0x800943F0 */
void    CritterDie(gaddr crit);                                                     /* 0x80097E7C */
void    CritterXpReward(int32_t player, float xp);                                  /* 0x8009AF8C */

/* ---- boss behaviour helpers (critter_behave.c) ---- */
void    CritterFrameWordsClear(void);                                               /* 0x8009A14C */
void    CritterDamageScale(gaddr crit);                                             /* 0x8009B774 */
float   CritterTargetFarthest(gaddr crit);                                          /* 0x8009AE64 */
void    CritterFightBegin(gaddr crit);                                              /* 0x80097E28 */
void    CritterMoveClear(gaddr crit);                                               /* 0x80096C24 */
int32_t CritterMoveFind(gaddr crit, int32_t kind, int32_t mode);                    /* 0x800963FC */
void    CritterMoveIdle(gaddr crit);                                                /* 0x800973E4 */
void    CritterPartGroupMove(gaddr main, gaddr part);                               /* 0x800975DC */
void    CritterPartPoseFromMain(gaddr main, gaddr part);                            /* 0x80096A44 */
void    CritterMoveChoose(gaddr crit);                                              /* 0x80096C38 */
void    CritterPartMoveChoose(gaddr part);                                          /* 0x80096E58 */
void    CritterAttackChoose(gaddr crit);                                            /* 0x80096F6C */
void    CritterRangedChoose(gaddr crit);                                            /* 0x80097298 */
void    CritterMoveCycle(gaddr crit);                                               /* 0x80097448 */
void    CritterFightScale(gaddr crit);                                              /* 0x8009B7B4 */
void    CritterGeneratorsTick(void);                                                /* 0x80097F18 */
void    CritterTargetsBalance(gaddr crit);                                          /* 0x8009A874 */
void    CritterFlatDir(gaddr v, gaddr out_x, gaddr out_z);                          /* 0x80097AEC */
void    CritterTurn(gaddr crit, gaddr move);                                        /* 0x8009791C */
void    CritterAttackNode(gaddr crit, gaddr move);                                  /* 0x80097824 */

/* ---- targets and attacks (critter_target.c) ---- */
int32_t CritterMovePrefer(gaddr a, gaddr b);                                        /* 0x800964DC */
float   CritterTargetScore(gaddr crit, gaddr attack, int32_t i);                    /* 0x8009AA6C */
int32_t CritterTargetFind(gaddr crit, gaddr attack, int32_t any);                   /* 0x8009ABE0 */
int32_t CritterTargetPos(gaddr crit, gaddr out);                                    /* 0x8009AD0C */
float   CritterDamageFactor(gaddr crit, int32_t player);                            /* 0x8009A174 */
float   CritterAttackScorePoint(gaddr crit, gaddr attack, gaddr pos, gaddr out);    /* 0x8009A214 */
void    CritterTargetInsert(gaddr crit, gaddr entry);                               /* 0x8009A430 */

/* ---- accessors (critter_types.c) ---- */
int32_t CritterNodeIndex(gaddr type, gaddr name, int32_t name_size);                /* 0x80093348 */
gaddr   CritterPartNode(gaddr crit, int32_t i, gaddr dflt);                         /* 0x8009337C */
gaddr   CritterTypeLookup(int32_t type, int32_t subtype);                           /* 0x80093A1C */
void    CritterNop(void);                                                           /* 0x80093D74 */

/* ---- per-frame helpers of the boss behaviour (critter_drive.c, round 2) ---- */
void    CritterTargetsUpdate(gaddr crit);                                           /* 0x8009A564 */
void    CritterMoveStep(gaddr crit, gaddr move);                                    /* 0x80097B6C */
void    CritterDebugInfo(gaddr crit, gaddr angle_out, gaddr dist_out, gaddr str);   /* 0x8009804C */
int32_t CritterUpdate(gaddr crit);                                                  /* 0x80098158: behaviour kind 4, 0 when removed */

/* ---- move animation (critter_anim.c, round 2) ---- */
#define G_GAME_MODE_CRT 0x8021D494u /* int32 (boss_camera.h G_GAME_MODE): 2 = model viewer */
int32_t CritterNextMove(gaddr crit);                                                /* 0x800965AC */
void    CritterMoveStart(gaddr crit, int32_t move);                                 /* 0x80096600 */
void    CritterAnimate(gaddr crit);                                                 /* 0x800967C8 */
int32_t CritterMoveEvents(gaddr crit, gaddr move, int32_t frame);                   /* 0x80096AB0 */
void    CritterMoveEffects(gaddr crit, gaddr move, int32_t frame);                  /* 0x8009763C */

/* ---- head look (critter_look.c, round 2) ---- */
void    CritterLookNode(gaddr node, gaddr target, gaddr yaw, float yaw_limit, float yaw_offset, gaddr pitch,
                        float pitch_limit, float pitch_offset);                     /* 0x8009B8E8 */
void    CritterLookUpdate(gaddr crit, gaddr move);                                  /* 0x8009BC3C */

/* ---- removal (critter_free.c, round 2) ---- */
void    CritterExtraTreeFree(gaddr tree);                                           /* 0x80093E20 */
void    CritterFree(gaddr crit);                                                    /* 0x80094630 */
void    CritterNodesRemove(gaddr crit, gaddr node, int32_t mode);                   /* 0x80094274 */
void    CritterZoneNodesRemove(gaddr crit, gaddr zone);                             /* 0x800943C4 */

/* ---- attack-effect helpers (critter_effects.c, round 2) ---- */
int32_t CritterEffectWord18(int32_t id);                                            /* 0x80095078 */
void    CritterFlashStart(gaddr crit, gaddr def);                                   /* 0x800952A4 */
int32_t CritterEventFx(gaddr crit, int32_t idx, int32_t local, gaddr off);              /* 0x80095864 (+ fragment 0x80095F44) */
void    CritterEventRun(gaddr crit, int32_t idx, int32_t phase, int32_t fx);        /* 0x80095FA4 */
int32_t CritterPlayerPick(gaddr crit, gaddr def, int32_t apply);                    /* 0x8009B04C */
void    CritterConeAttack(gaddr crit, gaddr def);                                   /* 0x8009B30C */
int32_t CritterHurt(gaddr crit, float damage, int32_t player, uint32_t flags, gaddr pos, gaddr push); /* 0x80098EB4 */
int32_t CritterKillfx(gaddr crit, int32_t fx, gaddr pos, int32_t a3, int32_t player);   /* 0x800954B8 */
void    CritterPsysStart(gaddr crit, gaddr def, int32_t player);                    /* 0x800950AC */

/* ---- loading chain (critter_load.c, round 2) ---- */
void    CritterStreamAdvance(gaddr stream);                                         /* 0x80093BCC (no Ghidra function) */
void    CritterNop2(void);                                                          /* 0x80093D7C (no Ghidra function) */
void    CritterFileLoad(uint32_t dir, uint32_t name);                               /* 0x80093D08 */
void    CritterFileLoadAndInit(uint32_t dir, uint32_t name);                        /* 0x80093D4C */
void    CritterClearAd0(void);                                                      /* 0x8009BF60 */
gaddr   CritterInstAlloc(void);                                                     /* 0x80094E74 */
gaddr   CritterAnimInstAlloc(void);                                                 /* 0x80093D84 */

/* ======== round 3 (agent dc_critter3) ======== */
#define FN_FATAL_ERROR_CRT 0x800C486Cu /* FatalError(fmt, ...) (shared model in the harness) */

/* ---- critter header (critter_parse.c): the chunks of a critter file, at G_CRT_HEADER or any header record ---- */
#define CHD_PARSED     0x00u /* int32 [C] 1 once the directory is bound */
#define CHD_DIR        0x04u /* ResDir [C] (12 bytes) */
#define CHD_TYPE_COUNT 0x10u /* int32 [C] TYPE chunk: type records (CTY_SIZE each) */
#define CHD_TYPE_PTR   0x14u
#define CHD_DESC_COUNT 0x18u /* int32 [C] DESC chunk: node descriptions (0x24 bytes; +0x1A int16 loaded animation) */
#define CHD_DESC_PTR   0x1Cu
#define CHD_ADDA_COUNT 0x20u /* int32 [C] ADDA chunk: animations added to a type (0x28 bytes; +0 int16 type, +0x24 next) */
#define CHD_ADDA_PTR   0x24u
#define CHD_MOVE_COUNT 0x28u /* MOVE chunk: moves (0x80 bytes) */
#define CHD_MOVE_PTR   0x2Cu
#define CHD_PTRN_COUNT 0x30u /* PTRN chunk: move groups (0x44 bytes) */
#define CHD_PTRN_PTR   0x34u
#define CHD_NODE_COUNT 0x38u /* NODE chunk: hit zone definitions (0x48 bytes) */
#define CHD_NODE_PTR   0x3Cu
#define CHD_DAMG_COUNT 0x40u /* DAMG chunk */
#define CHD_DAMG_PTR   0x44u
#define CHD_SFXX_COUNT 0x48u /* SFXX chunk: effects (0x48 bytes) */
#define CHD_SFXX_PTR   0x4Cu
#define CTY_SIZE       0x118u
#define CTY_ADDA_HEAD  0x110u /* gaddr [C] first ADDA entry of the type (CritterHeaderParse chains them), +0x24 next */
#define CHK_TYPE 0x54595045u /* 'TYPE' */
#define CHK_DESC 0x44455343u /* 'DESC' */
#define CHK_ADDA 0x41444441u /* 'ADDA' */
#define CHK_MOVE 0x4D4F5645u /* 'MOVE' */
#define CHK_PTRN 0x5054524Eu /* 'PTRN' */
#define CHK_NODE 0x4E4F4445u /* 'NODE' */
#define CHK_DAMG 0x44414D47u /* 'DAMG' */
#define CHK_SFXX 0x53465858u /* 'SFXX' */
#define CHK_ANIM 0x414E494Du /* 'ANIM' (real-time movie) */
#define CHK_PROP 0x50524F50u /* 'PROP' */
#define CHK_CAMS 0x43414D53u /* 'CAMS' */
#define CHK_WRLD 0x57524C44u /* 'WRLD' */
#define CHK_TEXM 0x5445584Du /* 'TEXM' */
#define STR_CRT_NO_TYPES 0x80132AC0u /* "Critter Header has no types" */
#define STR_CRT_ADDA_BAD 0x80132ADCu /* "CRITTER: AddAnim has addto idx %d > max %d" */
void CritterHeaderParse(gaddr header, gaddr file);                                  /* 0x80092FA4 */
void RTMovieParse(gaddr movie, gaddr data);                                         /* 0x8009BF88 */

/* ======== wave 1 (agent dc_critter) ======== */
#define G_CRT_HEADER_ADDR 0x802374C0u /* the global critter header (CHD_*) */
#define G_CRT_LOAD_REC    0x802041B8u /* gaddr [C] file record whose animation file is being loaded (CritterLoadStart) */
#define G_CRT_LOAD_STREAM 0x802041BCu /* gaddr [C] its FileStreamStart record (+0x14: state, -1 once finished) */

/* ---- loading chain (critter_bind.c) ---- */
void    CritterSfxBind(gaddr hdr, int32_t idx, gaddr anim_file);                    /* 0x800931D4 */
void    CritterDamgBind(gaddr hdr, int32_t idx, gaddr anim_file);                   /* 0x800932AC */
void    CritterTypeBind(gaddr type);                                                /* 0x800933B0 */
void    CritterTypesBind(gaddr hdr);                                                /* 0x800935B8 */
int32_t CritterFindDesc(gaddr hdr, gaddr name);                                     /* 0x80093624 */
gaddr   CritterMatch(gaddr hdr, gaddr name, int32_t subtype);                       /* 0x800936C4 */
void    CritterPath(gaddr buf, gaddr rec);                                          /* 0x80093770 */
void    CritterAnimBind(gaddr type);                                                /* 0x800937E4 */
void    CritterTypeInit(gaddr hdr, gaddr type, int32_t load);                       /* 0x80093914 */
void    CritterTypesInit(gaddr hdr, int32_t load);                                  /* 0x80093A44 */
int32_t CritterLoadStart(gaddr hdr);                                                /* 0x80093AD8 */
int32_t CritterLoadPoll(int32_t limit);                                             /* 0x80093BF4 */

/* ---- creation (critter_create.c) ---- */
void    CritterMeterAdd(gaddr crit);                                                /* 0x800949DC */
void    CritterShadowAdd(gaddr crit, int32_t kind);                                 /* 0x80094928 */
void    CritterPartCopy(gaddr crit, gaddr main);                                    /* 0x80094D34 */
void    CritterAnimsAdd(gaddr crit, gaddr matrix);                                  /* 0x80093E6C */
void    CritterZonesInit(gaddr crit);                                               /* 0x80093FBC */
void    CritterRecordInit(gaddr crit, gaddr type);                                  /* 0x80094740 */
void    CritterNodesInit(gaddr crit, gaddr src, int32_t shadow_kind);               /* 0x80094A48 */
gaddr   CritterCreate(int32_t type, int32_t subtype, gaddr src);                    /* 0x80094F14 */

/* ---- effects and players (critter_player.c) ---- */
int32_t CritterEffectStart(gaddr crit, gaddr sfx, gaddr pos, int32_t attach, uint32_t flags); /* 0x800952EC */
void    CritterHitPlayer(gaddr player, gaddr crit, gaddr def, uint32_t flags, uint32_t extra, uint32_t unused, int32_t apply); /* 0x8009AEB8 */
int32_t CritterGrabPlayer(gaddr crit, gaddr def);                                   /* 0x8009B588 */
int32_t CritterGrabRelease(gaddr crit, gaddr def);                                  /* 0x8009B654 */
int32_t CritterGeneratorFind(int32_t player);                                       /* 0x8009BD9C */

#endif
