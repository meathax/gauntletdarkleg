/* Module "enemy" (0x800255D8 .. 0x80033D14, link order): creature (enemy)
 * records and their AI helpers, plus a few player routines that the linker
 * placed here (they are called from the effects_tables module 0x80033D14).
 *
 * Creature records: G_CREATURES 0x80220BB0, stride 0x368 (enemy_update.h
 * CR_*, texmod.h CA_*).  The offsets used by this module are named EN_CR_*
 * below; game/enemy_update.h is not included so that this header stays
 * independent of the item headers.  Fields marked [C] are used by verified
 * code, [I] only stored or copied.
 *
 * Function names that end in a guess of their purpose are proposals; the
 * original master name is given in the comment of each function. */
#ifndef GDL_GAME_ENEMY_H
#define GDL_GAME_ENEMY_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- creature records ---- */
#define EN_CREATURES 0x80220BB0u     /* creature records, stride 0x368 (G_CREATURES) */
#define EN_CREATURE_SIZE 0x368u
#define EN_CREATURE(i) (EN_CREATURES + (uint32_t)(i) * EN_CREATURE_SIZE)
#define EN_CR_KIND 0x000u            /* int32 [C] creature kind (index of the per-kind tables) */
#define EN_CR_POS 0x02Cu             /* float[3] [C] position */
#define EN_CR_STATE 0x09Cu           /* int32 [C] 1 = active */
#define EN_CR_ACTION 0x0B4u          /* int32 [C] current action (texmod.h CA_ACTION); 1 = no movement, >= 0x1C no turning */
#define EN_CR_ACTION_NEXT 0x0B8u     /* int32 [C] requested action (CA_ACTION_NEXT) */
#define EN_CR_VEL_X 0x1F4u           /* float [C] velocity x accumulated by the walk helpers */
#define EN_CR_VEL_Z 0x1FCu           /* float [C] velocity z */
#define EN_CR_YAW 0x228u             /* float [C] current facing (CR_ANGLES + 4) */
#define EN_CR_YAW_WANT 0x230u        /* float [C] facing wanted (CR_YAW) */
#define EN_CR_PLAYER 0x250u          /* int16 [C] player the creature goes for, < 0 none */
#define EN_CR_F258 0x258u            /* float [C] the leader counts only while this is at most 50 */
#define EN_CR_EMERGE 0x2B4u          /* int16 [C] CR_EMERGE: non-zero while the creature appears */
#define EN_CR_H2B8 0x2B8u            /* int16 [C] non-zero: may be the leader */
#define EN_CR_DIR_SIN 0x2E0u         /* float [C] sin of EN_CR_DIR_YAW (cached) */
#define EN_CR_DIR_COS 0x2E4u         /* float [C] cos of EN_CR_DIR_YAW */
#define EN_CR_DIR_YAW 0x2E8u         /* float [C] yaw whose sin / cos are cached */
#define EN_CR_AI 0x2ECu              /* int16 [C] AI word (CR_SPAWN_MODE); 0x12 = leader kind */
#define EN_CR_TARGET_PLAYER 0x304u   /* int32 [C] second player index used for headings */
#define EN_CR_CHAIN_NEXT 0x31Cu      /* int32 [C] next creature of a chain (CR_CHAIN_NEXT), < 0 end */
#define EN_CR_HELD_INDEX 0x324u      /* int32 [C] item index (CR_HELD_INDEX) */
#define EN_CR_SLOT_ID 0x32Cu         /* int32 [C] id looked for in the player's attacker slots, -1 none */
#define EN_CR_SLOT 0x330u            /* int32 [C] slot where it was found */
#define EN_CR_SLOT_MAX 0x334u        /* int32 [C] highest slot seen (4 when lost) */
#define EN_CR_COOLDOWN 0x33Cu        /* int32 [C] fields of cooldown; set only when not positive */
#define EN_CR_TIMER_34C 0x34Cu       /* int32 [C] the facing is refreshed only while 0x350 >= this */
#define EN_CR_TIMER_350 0x350u       /* int32 [C] */

/* ---- player records (G_PLAYERS 0x8021E3F0, stride 0x964) ---- */
#define EN_PLAYERS 0x8021E3F0u
#define EN_PLAYER_SIZE 0x964u
#define EN_PLAYER(i) (EN_PLAYERS + (uint32_t)(i) * EN_PLAYER_SIZE)
#define EN_PL_POS 0x034u             /* float[3] [C] */
#define EN_PL_STATE 0x0C8u           /* int32 [C] 1 in play, 6 waiting */
#define EN_PL_FLAGS_1AE 0x1AEu       /* int16 [I] cleared with state 6 */
#define EN_PL_LEVEL 0x7A0u           /* int32 [C] Player.level */
#define EN_PL_PROBE_R 0x7E0u         /* float [C] radius of the ground probe */
#define EN_PL_PROBE_H 0x7E4u         /* float [C] height above the feet of the ground probe */
#define EN_PL_PUSH_X 0x7F4u          /* float [C] push accumulated along x */
#define EN_PL_PUSH_Z 0x7FCu          /* float [C] push along z */
#define EN_PL_VEL_Y 0x848u           /* float [C] vertical speed */
#define EN_PL_MOVE_FLAGS 0x84Cu      /* u32 [C] 8: vertical speed clamped to 0.5 .. 0.707 */
#define EN_PL_GROUND 0x850u          /* gaddr [C] Player.target: what the ground probe found */
#define EN_PL_ATTACKERS 0x910u       /* int32[5] [C] ids of the creatures attacking the player */
#define EN_PL_ANIM_FLAGS 0x8FEu      /* u16 [C] bit 0 set by the ground probe */

/* ---- globals ---- */
#define EN_CREATURE_COUNT 0x8021CD28u  /* int32 [C]: creature records in use (G_CREATURE_COUNT) */
#define G_ENEMY_LEADER 0x8021CD3Cu          /* int32 [C]: creature index of the leader, < 0 none */
#define EN_FIELDS 0x8021CC98u          /* int32 [C]: video fields of this logic frame (G_FIELDS_THIS_FRAME) */
#define EN_CHARACTER_SELECT 0x8021CC08u /* int32 [C]: G_CHARACTER_SELECT */
#define EN_PLAYERS_LOCKED 0x8021CC88u  /* int32 [C]: G_PLAYERS_LOCKED */
#define EN_END_DONE 0x8021CC84u        /* int32 [C]: G_END_DONE */
#define EN_GAME_STATE 0x8021CC00u      /* int32 [C]: game state (0x400F = play) */
#define EN_INV_DT 0x8021CF50u          /* float [C]: G_INV_DT */
#define EN_KIND_D16C 0x8021D16Cu       /* int32 [C]: G_LEVEL_STATE; a creature of this kind never walks */
#define EN_ITEMS 0x8021CDA8u           /* gaddr [C]: G_ITEMS, stride 0xD8 */
#define EN_ITEM_SIZE 0xD8u
#define EN_TURN_RATE 0x80153E1Cu       /* float[] (data) [C]: turn rate per field, by creature kind */
#define EN_WALK_SPEED 0x8015B5A8u      /* float[] (data) [C]: walking speed, by creature kind */

/* ---- functions ---- */
int32_t PlayersAverageLevel(void);                                   /* 0x80025C88 enemy_80025c88 */
float VecTurnDir8(const float *src, float *dst, uint32_t dir);       /* 0x800264A0 enemy_800264a0 */
int32_t EnemyAiForKind(uint32_t kind, int32_t mode, int32_t ai);     /* 0x8002681C enemy_8002681c */
void EnemyLeaderFind(void);                                          /* 0x80026DA8 EnemyDebugDraw_helper_6da8 */
void EnemyAttackSlotCheck(gaddr cr);                                 /* 0x80027A84 enemy_80027a84 */
int32_t EnemyNearLeader(int32_t index);                              /* 0x800284F8 enemy_800284f8 */
void EnemySetCooldown(int32_t index, int32_t fields);                /* 0x800291E0 enemy_800291e0 */
int32_t EnemySideOf(const float *a, const float *b);                 /* 0x80029238 enemy_80029238 */
float EnemyFacePlayer(gaddr cr);                                     /* 0x80029618 enemy_80029618 */
float EnemyHeadingToPlayer(gaddr cr, int32_t use);                   /* 0x80029698 enemy_80029698 */
float EnemyHeadingToPlayer2(gaddr cr, int32_t use);                  /* 0x80029700 enemy_80029700 */
float EnemyHeadingToMilestone(gaddr cr, int32_t milestone);          /* 0x80029768 enemy_80029768 */
float EnemyHeadingToItem(gaddr cr);                                  /* 0x800297A0 enemy_800297a0 */
int32_t ItemIsLivePickup(gaddr item);                                /* 0x800297E8 enemy_800297e8 */
void EnemyWalk(gaddr cr, int32_t run, float yaw);                    /* 0x8002982C enemy_8002982c */
float EnemyTurnToward(gaddr cr, float target);                       /* 0x80029904 enemy_80029904 */
float EnemyTurnToWant(gaddr cr);                                     /* 0x80029A94 enemy_80029a94 */
void EnemyMoveForward(gaddr cr, float scale);                        /* 0x80029D44 enemy_80029d44 */
int32_t EnemyChainHas(int32_t index, int32_t other);                 /* 0x8002F2D8 enemy_8002f2d8 */
int32_t PlayerGroundProbe(gaddr player);                             /* 0x8003168C enemy_8003168c */
int32_t ItemInFront(gaddr item, const float *pos, const float *dir); /* 0x800326F8 enemy_800326f8 */
int32_t PlayerLockCheck(gaddr player);                               /* 0x8003275C enemy_8003275c */
void PlayerVelocity30(gaddr player, int32_t unused, float *out);     /* 0x800337B8 code_800337b8 */
int32_t PlayerPushBack(gaddr player, int32_t unused, float *vel, const float *pos, const float *target); /* 0x8003384C enemy_8003384c */

/* ---- AI state of a creature (reset by EnemyAiReset by AI word) ---- */
#define EN_CR_AI_F2D8 0x2D8u         /* float [C] 3.159 at a reset */
#define EN_CR_AI_F2DC 0x2DCu         /* float [C] 200 at a reset */
#define EN_CR_AI_VEC 0x2BCu          /* float[3] [C] cleared by AI 12 (CR_STEP_POS) */
#define EN_CR_AI_FLAGS 0x310u        /* u32 [C] AI flags: 1, 5, 7 by AI word */
#define EN_CR_TURN 0x338u            /* int32 [C] turning direction / sweep (+-1, doubled and negated by the bounce helpers) */
#define EN_CR_BOUNCES 0x25Cu         /* int16 [C] bounces since the last reversal */
#define EN_CR_B2B2 0x2B2u            /* int16 [C] cleared at a reset */
#define EN_CR_AI_2FC 0x2FCu          /* int32 [C] random delay of some AI words */
#define EN_CR_AI_300 0x300u          /* int32 [C] */
#define EN_CR_AI_308 0x308u          /* int32 [C] 20 at a reset */
#define EN_CR_HELD 0x320u            /* int32 [C] CR_HELD */
#define EN_CR_HELD_DIST 0x328u       /* float [C] CR_HELD_DIST: 100000 when nothing is held */
#define EN_CR_AI_340 0x340u          /* int32 [C] */
#define EN_CR_AI_348 0x348u          /* int32 [C] */
#define EN_CR_LEVEL 0x354u           /* int32 [C] mean player level at the reset (PlayersAverageLevel) */
#define EN_CR_AI_358 0x358u          /* int32 [C] */
#define EN_TARGET_YAW 0x8015B64Cu    /* float [C]: heading to the target of the creature thinking now (AI 7 sets it); the blocked creatures turn to it */

void EnemyAiReset(int32_t index);                                    /* 0x80025D00 enemy_80025d00 */
void EnemyBounceBack(int32_t index, int32_t short_cd, int32_t long_cd); /* 0x8002B354 enemy_8002b354 */
void EnemyBounce(int32_t index, int32_t short_cd, int32_t long_cd);  /* 0x8002D4CC enemy_8002d4cc */
void EnemyBounce2(int32_t index, int32_t short_cd, int32_t long_cd); /* 0x8002D928 enemy_8002d928 (same code) */
void EnemyBounce3(int32_t index, int32_t short_cd, int32_t long_cd); /* 0x8002DD40 enemy_8002dd40 (same code) */
void EnemyBounceSweep(int32_t index);                                /* 0x8002EDD8 enemy_8002edd8 */

/* ---- creature death / removal ---- */
#define EN_CR_DEATH_KIND 0x18          /* kind whose death plays the effect of EnemyDeathFx and kills attached effects */
#define EN_CR_FX_POS 0x048u            /* float[3] [C] effect position (sound / burst of AI 0x12) */
#define EN_CR_ATREE 0x054u             /* gaddr [C] animation tree root (AtreeFreeTree) */
#define EN_CR_NODE 0x004u              /* gaddr [C] MBNode (CR_NODE) */
#define EN_CR_NODE_1BC 0x1BCu          /* gaddr [C] extra node, removed at the delete */
#define EN_CR_NODE_1C0 0x1C0u          /* gaddr [C] extra node */
#define EN_CR_KILLER 0x1DEu            /* int16 [C] set by EnemyKill */
#define EN_CR_W1E4 0x1E4u              /* int32 [C] cleared at a kill / delete */
#define EN_CR_GENERATOR 0x26Cu         /* gaddr [C] generator item that spawned the creature, 0 none */
#define EN_CR_CHAIN_PREV 0x318u        /* int32 [C] CR_CHAIN_PREV */
#define EN_CR_MILESTONE 0x32Cu         /* int32 [C] milestone of the route (same word as EN_CR_SLOT_ID) */
#define EN_ROUTE 0x8015B650u           /* int32[128] [C]: milestone route (level_logic.h G_LL_ROUTE) */
#define EN_ROUTE_COUNT 0x8015B850u     /* int32 [C]: entries of the route */
#define EN_MILESTONES 0x80226C50u      /* Milestone[128] (items.h G_MILESTONES), 0x50 bytes, position at +0x28 */
#define STR_EN_NON_GENERATOR 0x80128350u /* "Enemy has non generator generator" */
#define STR_EN_NODE_KIDS 0x80128374u   /* "ENEMY OBJ NODE HAS KIDS AFTER ATREEDELETE" */
#define FN_EN_DEBUG_PRINTF 0x800C4784u /* DebugPrintf(fmt, ...) */
#define FN_EN_FATAL_ERROR 0x800C486Cu  /* FatalError(fmt, ...) */
#define FN_EN_BURST 0x800754B0u        /* collision_800754b0(const float *pos, float size): burst effect of a dying AI-0x12 creature */
#define FN_EN_BURST_SOUND 0x8004A9A4u  /* game_sound_8004a9a4(const float *pos) */
#define FN_EN_DEATH_FX 0x80075D0Cu     /* collision_80075d0c(const float *matrix): death effect of kind 0x18 */

int32_t EnemyTurnSide(gaddr cr);                                     /* 0x80029288 enemy_80029288 */
int32_t EnemyTurnSideMilestone(gaddr cr);                            /* 0x80029434 enemy_80029434 */
int32_t MilestoneRouteStep(int32_t milestone, int32_t step);         /* 0x80029AB0 enemy_80029ab0 */
void EnemyUnlink(int32_t index);                                     /* 0x80026E2C enemy_EnemyHasNon_6e2c */
void EnemyKill(gaddr cr, int32_t killer);                            /* 0x80026F84 enemy_80026f84 */
void EnemyDeathFx(gaddr cr);                                         /* 0x80027004 EnemyDelete_helper_7004 */
void EnemyDelete(int32_t index);                                     /* 0x80027118 EnemyDelete */

/* ---- AI dispatch ---- */
#define EN_CR_RADIUS 0x21Cu          /* float [C] radius; probes start this + 0.1 above the feet */
#define EN_CR_PLAYER_DIST 0x254u     /* float [C] distance to the player (AI 4: within 8 becomes AI 0) */
#define EN_CR_GOAL_PLAYER 0x260u     /* int32 [C] player to head for directly, < 0 none (texmod.h CA_WORD_260) */
#define EN_CR_W264 0x264u            /* int32 [C] AI 7: sweeps unless this is negative and +0x268 is 0 */
#define EN_CR_W268 0x268u            /* int32 [C] */
#define EN_CR_TARGET_FLAG 0x2BAu     /* int16 [C] non-zero: alive / has a target (AI 7 falls back to AI 5 / 6 without) */
#define EN_CR_AI_NEXT 0x2EEu         /* int16 [C] AI word set together with +0x2EC */
#define EN_CR_AI_PREV 0x2F0u         /* int16 [C] AI word of the last reset: a change runs EnemyAiReset */
#define EN_CR_YAW_LAST 0x234u        /* float [C] wanted yaw of the previous step (AI 7) */
#define EN_SWEEP_OFFSETS 0x80153FF8u /* float[] (data) [C]: AI 7 sweep offsets by bounce count */
void EnemyAiWander(int32_t index);                                   /* 0x8002E410 enemy_8002e410 */
void EnemyAiWallRight(int32_t index);                                /* 0x8002E108 enemy_8002e108 */
void EnemyAiWallLeft(int32_t index);                                 /* 0x8002DE00 enemy_8002de00 */
void EnemyAiChase(int32_t index);                                    /* 0x8002D9E8 enemy_8002d9e8 */
void EnemyAiBecomeDefault(int32_t index);                            /* 0x8002A5BC enemy_8002a5bc */
void EnemyAiAsDefault(int32_t index);                                /* 0x8002D58C enemy_8002d58c */
int32_t EnemyThink(int32_t index);                                   /* 0x8002EE98 enemy_8002ee98 */

#define EN_PL_HEADING 0x824u         /* float [C] heading set by PlayerFaceToward */
float EnemyFacingDot(int32_t i, int32_t j);                          /* 0x80030D50 enemy_80030d50 */
void PlayerFaceToward(gaddr player, gaddr other, float offset);      /* 0x80030E2C enemy_80030e2c */

#define EN_PL_INDEX 0x000u           /* int32 [C] player number */
#define EN_PL_NODE 0x00Cu            /* gaddr [C] player node (reparented to what it stands on) */
#define EN_PL_SPLASH 0x620u          /* gaddr [C] splash node */
#define EN_PL_FLOOR_Y 0x840u         /* float [C] floor height (Player.exit_base) */
#define EN_PL_WATER_Y 0x858u         /* float [C] water surface height */
#define EN_OBJ_NODE 0x28u            /* gaddr [C] node of an object the player stands on (player.h OBJ_NODE) */
#define EN_OBJ_FLAGS 0x10u           /* u32 [C] its flags: 0x1000 carries the player */
#define EN_PLAYERS_NODE 0x8021CD10u  /* gaddr [C]: G_PLAYERS_NODE, parent of a free player */
#define EN_TEX_SPLASH 0x8021CF94u    /* u32 [C]: texture "SPLASH" (effects.h G_EFFECT_TEX_SPLASH) */
int32_t PlayerStandOn(gaddr player, gaddr obj, float *vel);         /* 0x80031D64 enemy_80031d64 */
void PlayerSplashPlace(gaddr player, gaddr src);                     /* 0x80033C38 enemy_80033c38 */

#define EN_CR_HEIGHT 0x220u          /* float [C] height (with EN_CR_RADIUS the creature cylinder) */
int32_t EnemyCanStep(gaddr to, int32_t index);                       /* 0x80029C34 enemy_80029c34 */

#define EN_GAME_MODE 0x8021D494u       /* int32 [C]: G_GAME_MODE; > 0: a single blocking creature pushes the step aside */
int32_t EnemyCreatureBlock(int32_t index, gaddr from, gaddr to, gaddr out, float radius, float height, gaddr count); /* 0x8002F340 enemy_8002f340 */

#define EN_SEEK_OFFSETS 0x80154018u  /* float[9] (data) [C]: AI 0 sweep offsets, tried in turn */
void EnemyAiSeek(int32_t index);                                     /* 0x8002EAEC enemy_8002eaec */
int32_t EnemyChaseGoal(int32_t index);                               /* 0x8002CB04 enemy_8002cb04 */

void EnemyAiWanderLeft(int32_t index);                               /* 0x8002E7C4 enemy_8002e7c4 */

#define EN_CR_H2B6 0x2B6u            /* int16 [C] with F258 above 50: still thinks when non-zero */
#define EN_CR_PLAYER_NEW 0x252u      /* int16 [C] player chosen this frame; a change resets the attacker slot */
#define EN_BCAM_HOLD 0x801570ECu     /* int32 [C]: G_BCAM_HOLD (boss_camera.h); non-zero in a level deletes the creatures */
int32_t EnemyThinkStep(int32_t index);                               /* 0x80028434 EnemyDebugDraw_helper_8434 */

/* ---- round 2: player routines (enemy_player.c) ---- */
#define EN_PL_LINK 0x610u            /* int32 [C] Player.link: non-zero while linked to another player */
#define EN_PL_PARTNER 0x614u         /* gaddr [C] the partner found by PlayerPartnerAhead */
#define EN_PL_W634 0x634u            /* int32 [C] must be non-zero to act on a partner */
#define EN_PL_FLAGS_FC 0x0FCu        /* u32 [C] Player.flags_fc: 0x400 cannot act */
#define EN_PL_ACTION 0x228u          /* u32 [C] current action; 0x3D..0x49 and 0x50 on exclude a partner */
#define EN_PL_RAGE 0x75Cu            /* float [C] Player.rage */
#define EN_PL_EXIT_TAKEN 0x7C4u      /* int32 [C] 1 once the exit item is taken (item_effects.h PL_EXIT_TAKEN) */
#define EN_PADS 0x8021D720u          /* per-player control records (level_logic.h G_LL_MOVES), 0x1C bytes:
                                        +0 held, +4 new presses, +0x14 stick direction, +0x18 stick deflection */
#define EN_PAD_SIZE 0x1Cu
#define EN_CTRL_FLAGS 0x8021CCF0u    /* u32 [C]: G_GAME_FLAGS; 0x20 forces action 0x12 */
#define EN_CAM0_YAW 0x8022C310u      /* float [C]: yaw of camera 0 (G_CAMERAS + 0x80) */
float CreatureInCone(const float *pos, const float *dir, float cone, float range, float *out, int32_t *out_index,
                     uint32_t flags);                                /* 0x80030B0C enemy_80030b0c */
int32_t PlayerPartnerAhead(gaddr player, float range, float min_dot); /* 0x80030F68 enemy_80030f68 */
int32_t PlayerInputAction(gaddr player);                             /* 0x80031198 enemy_80031198 */

#define EN_PL_CENTRE 0x050u          /* float[3] [C] centre of the player cylinder (segment tests) */
#define EN_PL_CHARACTER 0x004u       /* int32 [C] character class (4: shots aimed higher) */
#define EN_DYING_BLOCK 0x8021CC6Cu   /* int32 [C]: non-zero: dying creatures (state 10) still block */
#define EN_WALL_HIT 0x8015B868u      /* float[3] [C]: hit point of the last player wall trace */
#define EN_WALL_NORMAL 0x8015B878u   /* float[3] [C]: its normal */
#define EN_WALL_OBJECT 0x8015B884u   /* gaddr [C]: the object hit (0 none) */
#define EN_WALL_COUNTS 0x8022C048u   /* gaddr [C]: byte table of wall contacts */
#define EN_WALL_COUNT_INDEX 0x8021CFC0u /* int32 [C]: index into it */
int32_t PlayerSegmentBlock(gaddr player, const float *from, const float *to, float *out, float radius, float height,
                           int32_t first);                           /* 0x800322BC enemy_800322bc */
int32_t CreatureSegmentBlock(gaddr unused, gaddr from, const float *to, gaddr out, float radius, float height); /* 0x80032004 enemy_80032004 */
float PlayerAimDir(gaddr player, const float *ref, float *dir, float range, float power, uint32_t flags, int32_t target,
                   int32_t aim);                                     /* 0x80033994 enemy_80033994 */
int32_t PlayerMoveAgainstWalls(gaddr player, const float *pos, float *vel, float radius); /* 0x800313F8 enemy_800313f8 */

int32_t CreaturePlayerHit(int32_t index, int32_t all, gaddr from, gaddr to, float radius, float height); /* 0x8002F114 enemy_8002f114 */
#define EN_CR_MATRIX 0x008u          /* float[9] [C] rotation, rebuilt from the angles after each move */
#define EN_CR_STUN 0x1F0u            /* int32 [C] fields of stun: no velocity while positive */
#define EN_CR_BLOCK_TIMER 0x1ECu     /* int32 [C] counted down by the move */
#define EN_CR_ATTACH 0x210u          /* [C] attachment offset (WorldAttachPointA) */
#define EN_CR_ANGLES 0x224u          /* float[3] [C] angles (yaw at +0x228) */
#define EN_CR_ACCEL 0x240u           /* float[3] [C] acceleration per second added to the velocity */
#define EN_CR_MOVING 0x25Eu          /* int16 [C] 1 while the horizontal speed is above 0.001 */
#define EN_DT 0x8021CF5Cu            /* float [C]: seconds of this frame */
#define FN_EN_SLIDE 0x8002F9ECu      /* enemy_8002f9ec(cr, old, vel, float radius): wall slide of a pushed step (not decompiled) */
void EnemyMove(int32_t index);                                       /* 0x80030314 enemy_80030314 */
#define EN_PAUSED 0x8021CBB4u        /* u32 [C]: G_PAUSED */
#define EN_HELP_PAUSE 0x8021D0C4u    /* u32 [C]: G_HELP_PAUSE */
#define EN_FILE_SLOTS 0x8015B588u    /* int32[6] [C]: creature file slots of the level (level_logic.h G_LL_ENEMY_SLOTS) */
#define EN_FILE_SLOT_COUNT 0x8015B5A0u /* int32 [C]: slots in use (level_logic.h G_LL_ENEMY_15B5A0) */
#define EN_LEVEL_FILES 0x80226590u   /* gaddr[41] [C]: animation file by slot (effects.h G_LEVEL_FILES) */
void EnemyFilesTexAnimsTick(void);                                   /* 0x800279E0 GameStateUpdate_helper_79e0 */

/* ---- round 3: the remaining AI behaviours (enemy_ai.c) ---- */
#define EN_PL_F8C0 0x8C0u            /* float [C] player size class: a melee reach of 20 + 10 x this when it is at most 3 */
#define EN_CR_HITS 0x1EAu            /* int16 [C] attacks / hits counted by texmod: past 1 or 2 the stronger attack 0x10 */
#define EN_CR_HIT_PLAYER 0x2A8u      /* int16 [C] player struck by a charge (AI 31) */
#define EN_CR_YAW_LAST2 0x238u       /* float [C] wanted yaw noted when a bounce starts a cooldown (flee, face) */
#define EN_CR_STAGE 0x2F2u           /* int16 [C] AI 12 stage: 0 placed at the emerge point, 1 waiting, 2 done */
#define EN_CR_GEN_BITS 0x2F8u        /* u16 [C] bits the creature sets in its generator item's flags (+0xCE) */
#define EN_PACE_INDEX 0x8021CC60u    /* int32 [C]: G_PACE_INDEX (player.h) */
#define EN_STRIKE_PACE 0x80153F6Cu   /* int32[] (data) [C]: AI 30 strike interval by G_PACE_INDEX */
#define EN_FLEE_OFFSETS 0x80153E94u  /* float[8] (data) [C]: extra turn of a fleeing creature by bounce */
#define EN_SPAWN_LEVEL 0x8021D45Cu   /* int32 [C]: G_SPAWN_LEVEL (enemy_update.h) */
void EnemyAiMelee(int32_t index);                                    /* 0x8002A410 enemy_8002a410: AI 28 */
void EnemyAiMeleeDelay(int32_t index);                               /* 0x8002AA54 enemy_8002aa54: AI 23 */
void EnemyAiMeleeNow(int32_t index);                                 /* 0x8002BB0C enemy_8002bb0c: AI 17 */
void EnemyAiCharge(int32_t index);                                   /* 0x80029DE4 enemy_80029de4: AI 31 */
void EnemyAiSeekStrike(int32_t index);                               /* 0x80029F58 enemy_80029f58: AI 30 */
void EnemyAiFleeLeader(int32_t index);                               /* 0x8002A8B4 enemy_8002a8b4: AI 24 */
void EnemyAiFleePlayer(int32_t index);                               /* 0x8002ADB4 enemy_8002adb4: AI 21 */
void EnemyAiBackAway(int32_t index);                                 /* 0x8002E5DC enemy_8002e5dc: AI 3 */
void EnemyAiFacePlayer(int32_t index);                               /* 0x8002E990 enemy_8002e990: AI 1 */
void EnemyAiEmerge(int32_t index);                                   /* 0x8002C88C enemy_8002c88c: AI 12 */
void EnemyAiSpin(int32_t index);                                     /* 0x8002C9E0 enemy_8002c9e0: AI 11 */
#define EN_CR_AI_MODE 0x2F8u         /* int32 [C] AI 16 / 26 / 29: 0 attack, 1 back off, 2 close in; AI 22: milestone (same word as EN_CR_GEN_BITS) */
void EnemyAiMeleeKeep(int32_t index);                                /* 0x8002A0BC enemy_8002a0bc: AI 29 */
void EnemyAiStrikeBack(int32_t index);                               /* 0x8002A600 enemy_8002a600: AI 26 */
void EnemyAiStrikeRetreat(int32_t index);                            /* 0x8002BC50 enemy_8002bc50: AI 16 */
void EnemyAiFollowRoute(int32_t index);                              /* 0x8002ABBC enemy_8002abbc: AI 22 */
#define EN_RUN_OFFSETS 0x80153F98u   /* float[] (data) [C]: AI 20 sweep offsets by bounce count */
#define EN_COLLECT_OFFSETS 0x80153FD8u /* float[] (data) [C]: AI 8 sweep offsets */
#define EN_ROUTE_OFFSETS 0x80153FB8u /* float[] (data) [C]: AI 10 sweep offsets */
#define EN_CR_FRAME 0x070u           /* float [C] animation frame of the creature (AI 19 sounds) */
#define EN_CR_AWAKE 0x076u           /* int16 [C] AI 19: 0 while waiting, 1 once triggered */
#define EN_CR_FUSE_POS 0x03Cu        /* float[3] [C] position of the fuse sound (AI 18) */
#define EN_CR_OBJECT 0x314u          /* gaddr [C] object an AI-19 creature waits by (an item) */
#define EN_CR_CHAIN_TIME 0x344u      /* int32 [C] AI 13: fields spent 15 units or more behind the creature before it */
#define EN_CR_FRAME_LAST 0x360u      /* float [C] animation frame of the previous step (AI 19) */
#define EN_LOOKOUTS 0x8022AB90u      /* lookout records, 0x54 bytes: +0x28 position, +0x50 next lookout (< 0 unused) (G_LOOKOUTS) */
#define EN_LOOKOUT_COUNT 0x8021CD8Cu /* int32 [C]: lookouts in use */
#define FN_EN_SOUND_WAKE 0x8004A730u /* game_sound_8004a730(const float *pos): an AI-19 creature wakes */
#define FN_EN_SOUND_STEP 0x8004A4CCu /* game_sound_8004a4cc(creature): AI 19 step */
#define FN_EN_SOUND_STRIKE 0x8004A75Cu /* game_sound_8004a75c(const float *pos): AI 19 strike */
#define FN_EN_SOUND_FUSE 0x8004A788u /* game_sound_8004a788(const float *pos): AI 18 fuse lit */
#define FN_EN_DAMAGE 0x80027220u     /* enemy_80027220(creature, float amount, int attacker, int mode, pos, push, int): damage (not decompiled) */
#define STR_EN_SELF_PREV 0x8012850Cu /* "E%02X==PREV" */
#define STR_EN_SELF_NEXT 0x80128518u /* "E%02X==NEXT" */
#define STR_EN_SAME_NEIGHBOURS 0x80128524u /* "E%02X: prev==next (%02X)" */
void EnemyAiRunAway(int32_t index);                                  /* 0x8002AF58 enemy_8002af58: AI 20 */
void EnemyAiCollect(int32_t index);                                  /* 0x8002D5A8 enemy_8002d5a8: AI 8 */
void EnemyAiAmbush(int32_t index);                                   /* 0x8002B46C enemy_8002b46c: AI 19 */
void EnemyAiFuse(int32_t index);                                     /* 0x8002B7DC enemy_8002b7dc: AI 18 */
void EnemyAiPatrol(int32_t index);                                   /* 0x8002BEFC enemy_8002befc: AI 15 */
void EnemyAiCircle(int32_t index);                                   /* 0x8002C248 enemy_8002c248: AI 14 */
void EnemyListCheck(int32_t index);                                  /* 0x8002C5FC EnemyListCheck: AI 13 (follow the chain) */
#define EN_CR_ROUTE_STEP 0x2F4u      /* int16 [C] AI 10: steps taken along the route (MilestoneRouteStep) */
void EnemyAiRoute(int32_t index);                                    /* 0x8002CBB4 enemy_8002cbb4: AI 10 */
void EnemyMilestoneReached(gaddr cr);                                /* 0x80027B14 enemy_80027b14 */
#define EN_FILE_KINDS 0x80226B30u    /* int32[41] [C]: file kind by creature file slot (level_logic.h G_LL_LEVEL_FILE_KIND) */
#define EN_FILE_TYPES 0x802264E0u    /* int32[41] [C]: creature type by file slot (level_logic.h G_LL_ENEMY_FILE_TYPE) */
void EnemyFileKindFlip(int32_t slot);                                /* 0x80025914 LoadGauntWorld_helper_5914 */
void EnemyFilesAddScrolls(void);                                     /* 0x80025948 enemy_80025948 */
gaddr PlayerCritterHit(gaddr player, gaddr from, gaddr to, gaddr out, float radius); /* 0x80032208 enemy_80032208 */

/* ---- round 4 (agent dc_enemy_w1) ---- */
#define EN_FILE_PICK 0x8022C130u       /* int32[5] [C]: creature file types to use instead of types 3, 4 and 5 (-1 none) */
#define STR_EN_NO_ENEMY 0x80128100u    /* "No enemy loaded: %s (type=%d subtype=%d)" */
#define STR_EN_FMT_TYPE_WORLD 0x8012812Cu /* "monsters/%s/%s" */
#define STR_EN_FMT_AUX 0x8012813Cu     /* "monsters/%saux" */
#define STR_EN_FMT_SUBTYPE 0x8012814Cu /* "monsters/%s%d" */
#define STR_EN_FMT_TYPE 0x8012815Cu    /* "monsters/%s" */
#define STR_EN_MAX_ETYPES 0x80128168u  /* "%d > MAX:%d ETYPES
" */
int32_t EnemyTypeLookup(int32_t type, int32_t subtype);              /* 0x800255D8 enemy_800255d8 */
void EnemyFileDir(gaddr out, int32_t type, int32_t subtype);        /* 0x800256A4 enemy_800256a4 */
void EnemyFileLoad(int32_t type, int32_t subtype);                   /* 0x80025780 enemy_80025780 */
void EnemyFileReserve(int32_t type, int32_t subtype);                /* 0x80025850 enemy_80025850 */
void EnemyFireMissile(gaddr cr, gaddr target, gaddr pos);              /* 0x80027BF4 enemy_80027bf4 */
#define EN_PL_POST_TIMER 0x8E8u        /* u16 [C] fields spent waiting on an attract post */
#define EN_PL_DAMAGE 0x0E4u            /* float [C] the player's hit damage */
#define EN_PLAYER_COUNT 0x8021CBD0u    /* int32 [C]: players in the game (>= 2: help message of the post) */
#define EN_HELP_SUPPRESS 0x8021CEA4u   /* int32 [C]: non-zero keeps the post help message away */
#define EN_HIT_WORD 0x8021CC68u        /* int32 [C]: set to 1 when a player hit a class-3 / class-10 item */
void PlayerPostTimer(gaddr player);                                  /* 0x800327A0 enemy_800327a0 */
void PlayerHitItem(gaddr player, gaddr item, float damage, uint32_t element); /* 0x800331B8 enemy_800331b8 */
#define EN_CWALL_OBJ 0x8015B854u       /* gaddr [C]: world object hit by the last creature wall trace (0 none) */
#define EN_CWALL_PT 0x8015B858u        /* float[3] [C]: its hit point */
#define EN_CWALL_NORMAL 0x8022FF0Cu    /* float[3] [C]: its normal (left by CollTrace) */
#define EN_PL_W224 0x224u              /* u32 [C] player word: hazards act while it is below 0x14 */
#define EN_PL_HAZARD_TIME 0x878u       /* float [C] clock value before which the player takes no new hazard damage */
#define EN_HAZARD_CLOCK 0x8021CF58u    /* float [C]: the clock the hazard time is compared with */
#define FN_EN_PLAYER_DAMAGE 0x8001EC5Cu /* PlayerDamage(index, float amount, sound, flags, push) */
#define FN_EN_HURT_SOUND 0x8004BCF4u   /* GameSound8004BCF4(pos): hurt by a trap */
void CreatureHazardHit(gaddr cr, gaddr obj, gaddr at, gaddr from);  /* 0x8002F8A8 enemy_8002f8a8 */
int32_t CreatureWallSlide(gaddr cr, gaddr pos, gaddr vel, float radius); /* 0x8002F9EC enemy_8002f9ec */
void PlayerHazardHit(gaddr player, gaddr obj, gaddr at, gaddr from); /* 0x80033600 enemy_80033600 */
#define EN_PROBE_Y 0x8022FEE8u         /* float [C]: floor height found by the last CollProbeVertical (default result) */
int32_t EnemySpawnCheck(gaddr from, gaddr delta, int32_t index);     /* 0x80026618 enemy_80026618 */
int32_t EnemySideStepCheck(int32_t index, gaddr pos);                /* 0x80026CFC enemy_80026cfc */
int32_t PlayerGroundAlign(gaddr m, gaddr player, gaddr vel);         /* 0x80031E48 enemy_80031e48 */
#define EN_PL_HELD 0x838u              /* gaddr [C] Player.held: the item found by PlayerItemSearch / stood on */
int32_t PlayerItemSearch(gaddr player, gaddr from, gaddr to, gaddr out_pos, float radius, int32_t stop, gaddr out_item); /* 0x80032554 enemy_80032554 */
#define EN_SLOT_FULL 0x8021CD4Cu       /* int32 [C]: set when no creature slot was free */
int32_t EnemySlotFind(uint32_t kind, int32_t force);                 /* 0x8002634C enemy_8002634c */
#define EN_PL_MSG_POS 0x044u           /* float[3] [C] the position the help messages are shown at */
#define EN_PL_HIT_COUNT 0x8C4u         /* int32 [C] creature hits counted for the help message */
void PlayerHitCreature(gaddr player, gaddr cr, float damage, uint32_t element, uint32_t a5, int32_t a6); /* 0x80033058 enemy_80033058 */
#define EN_CR_DAMAGE_TOTAL 0x27Cu      /* float [C] damage taken since the last reaction */
#define EN_CR_DAMAGE_FLAGS 0x280u      /* u32 [C] flags of the damage taken (element bits) */
#define EN_CR_PUSH 0x284u              /* float[3] [C] push of the damage taken */
#define EN_CR_FLASH 0x1C4u             /* FlashState [C] hit flash of the creature */
#define EN_FLASH_BASE 0x8021CF74u      /* int32 [C]: base word of the hit flash */
void EnemyHitReact(gaddr cr);                                        /* 0x80028170 enemy_80028170 */
#define EN_KIND_HALF_HEIGHT 0x80153444u /* float[] (data) [C]: height by creature kind (the record gets half) */
#define EN_KIND_RADIUS 0x801534BCu     /* float[] (data) [C]: radius by kind */
#define EN_KIND_RECIP 0x80153624u      /* float[] (data) [C]: divisor of the reciprocal +0xA0 */
#define EN_KIND_A8 0x80153714u         /* float[] (data) [C]: value copied to +0xA8 */
#define EN_KIND_AC 0x80153D2Cu         /* int32[] (data) [C]: word copied to +0xAC */
#define EN_KIND_B0 0x80153DA4u         /* int32[] (data) [C]: word copied to +0xB0 */
#define EN_KIND_AI 0x80153CB4u         /* u16 at kind * 4 (data) [C]: the kind's own AI word */
void EnemyRecordInit(int32_t index, float band_arg, int32_t ai);     /* 0x80025EE4 enemy_80025ee4 */
#define EN_PL_FADE 0x8D8u              /* int32 [C] transporter fade counter (fields times 2; 60 at the start) */
#define EN_PL_WAIT 0x8D4u              /* int32 [C] wait before the next transport */
#define EN_PL_DEST 0x8DCu              /* float[3] [C] destination of the transport */
#define FN_EN_TRANSPORT_SOUND 0x8004BC1Cu /* GameSound8004BC1C(pos): transport sound */
int32_t PlayerTransportStep(gaddr player, gaddr pos, gaddr out, float radius); /* 0x800328BC enemy_800328bc */
#define EN_PL_HIT_AMOUNT 0x85Cu        /* float [C] damage taken (paid / cleared by PlayerHitReact) */
#define EN_PL_HIT_FLAGS 0x860u         /* u32 [C] flags of the damage taken */
#define EN_PL_HIT_PREV 0x864u          /* u32 [C] the flags of the previous field */
#define EN_PL_HIT_PUSH 0x868u          /* float[3] [C] push of the damage taken */
#define EN_PL_MOTION 0x800u            /* float[3] [C] motion pushed by hits */
#define EN_PL_FLASH 0x734u             /* FlashState [C] hit flash of the player */
int32_t PlayerHitReact(gaddr player, gaddr out_yaw, float yaw);      /* 0x800332A8 enemy_800332a8 */
#define EN_CR_ATTACK 0x2ACu            /* u32 [C] attack bits raised by the creature's animation (0..3 melee / ranged, 4 ranged at the end) */
#define EN_CR_STRENGTH 0x0A4u          /* float [C] the creature's hit strength (EnemyTypeValue) */
#define EN_CR_HIT_COUNT 0x2AAu         /* u16 [C] players hit so far */
#define EN_GAME_CLOCK 0x8021CC04u      /* float [C]: game clock (below 1: the first second) */
void EnemyAttackResolve(gaddr cr);                                   /* 0x80027CD0 enemy_80027cd0 */
void EnemyRecordSetup(int32_t index, gaddr pos, int32_t kind, int32_t mode, int32_t ai); /* 0x80026154 enemy_80026154 */
int32_t EnemySpawn(gaddr pos, int32_t kind, int32_t mode, gaddr dir, float scale, int32_t ai, gaddr generator, int32_t force); /* 0x800268F8 enemy_800268f8 */
#define EN_DAMAGE_MODE 0x8021D460u     /* int32 [C]: G_PLAYER_DAMAGE_MODE; 3: creatures take 10000 per hit */
int32_t EnemyDamage(gaddr cr, float amount, int32_t attacker, uint32_t flags, gaddr from, gaddr push, int32_t sound); /* 0x80027220 enemy_80027220 */

/* ---- round 5 (agent dc_enemy_w1, wave 1 round 2): the model builder ---- */
#define EN_COMMON_FILE 0x8021CD7Cu     /* gaddr [C]: the common item animation file (effects.h G_ITEMS_TREE_COMMON) */
#define EN_ROOT_NODE 0x8021CD30u       /* gaddr [C]: the root node creature models hang under */
#define STR_EN_COMMON_SET 0x80127ED4u  /* set name of the common item file used for kind 0x1C */
#define STR_EN_MODEL_KIDS 0x801281ACu  /* FatalError text: the old creature node still has children */
#define EN_EXTRA_OBJECT_NAMES 0x8012817Cu /* gaddr[3] (data) [C]: object names of the extra node by spawn mode 1, 2, 3 and up */
#define STR_EN_SEQ_NAMES 0x8012CF60u   /* sequence name list of the creature trees (AnimSeqTableBuild) */
void EnemyModelBuild(gaddr cr, int32_t kind, int32_t mode);          /* 0x800259E8 enemy_800259e8 */
int32_t CreatureFloorStep(gaddr cr, gaddr pos, gaddr vel, float radius, int32_t mode, float height); /* 0x8002FB18 enemy_8002fb18 */
int32_t CreatureFloorsWalls(int32_t index, float speed);             /* 0x8002FF04 enemy_8002ff04 */
float PlayerTargetFront(gaddr player, gaddr from, gaddr dir, gaddr out, gaddr creature_out, gaddr item_out); /* 0x80032B18 enemy_80032b18 */
int32_t PlayerFloorStep(gaddr player, gaddr pos, gaddr vel, float radius, float height, int32_t wall_mode); /* 0x8003170C enemy_8003170c */
void CreatureContact(int32_t index);                                 /* 0x8002F64C enemy_DeathArc_f64c */

/* ---- round 7 (agent dc_enemy_w1, wave 1 round 4): the per-frame creature update ---- */
void EnemyFrameUpdate(void);                                         /* 0x800285F8 EnemyDebugDraw */
#define EN_BOSS_CREATURE 0x8021D164u   /* int32 [C]: G_BOSS_CREATURE, creature number of the boss, -1 none */
#define EN_DEBUG_CAMERA 0x8021CED0u    /* int32 [C]: G_DEBUG_CAMERA, non-zero: the debug camera holds the players, the update only poses the creatures */
#define EN_CAMERA_FREEZE 0x8021CF40u   /* int32 [C]: G_CAMERA_FREEZE, the debug-camera variant of the update runs only while it is set */
#define EN_PACE_SPEED 0x8021CCBCu      /* float [C]: G_PACE_SPEED, smoothed game speed */
#define EN_VISIBLE_COUNT 0x8021CD38u   /* int32 [C]: creatures whose sphere is in view (G_LL_CREATURE_CD38) */
#define EN_ITEMS_FROZEN 0x8021CC6Cu    /* int32 [C]: G_ITEMS_FROZEN, the creatures only animate */
#define EN_DEBUG_CREATURE 0x8021D028u  /* int32 [C]: G_OPT_D028, creature shown in the debug text */
#define EN_SPAWN_D470 0x8021D470u      /* int32 [C]: G_SPAWN_D470, non-zero shows the creature count text */
#define EN_STRUCK_FLAG 0x8015B560u     /* int32 [C]: set by the creature step when a struck creature still stands */
#define EN_KIND_RECIP_TABLE 0x80153624u /* float[41] (data) [C]: per-kind speed table, scaled into EN_WALK_SPEED */
#define EN_PL_CLOCK_1C8 0x1C8u         /* float [C] player clock (seconds) */
#define EN_PL_CLOCK_758 0x758u         /* float [C] player clock it is measured against */
#define EN_PL_FRAMES_89C 0x89Cu        /* int32 [C] frames of the player's target move */
#define EN_PL_SPEED_900 0x900u         /* int32 [C] cleared with the speed */
#define EN_PL_SPEED_904 0x904u         /* float [C] player speed: seconds to the target x 60 / max(frames, 60) */
#define EN_CR_TREE 0x054u              /* gaddr [C] animation tree (same word as EN_CR_ATREE) */
#define EN_CR_ANIM_AGE 0x078u          /* float [C] advanced by the frame time while the creatures only animate */
#define EN_CR_SPHERE_POS 0x03Cu        /* float[3] [C] position tested against the view */
#define EN_CR_SEEN_NEAR 0x2B6u         /* int16 [C] sphere of the radius in view */
#define EN_CR_SEEN_FAR 0x2B8u          /* int16 [C] sphere of the radius times (pace + 1) in view */
#define EN_CR_ATTACH_B 0x204u          /* [C] second attachment offset (WorldAttachPoints) */
#define EN_CR_AGE_350 0x350u           /* int32 [C] fields since the last reset, wrapped at +0x34C */
#define EN_CR_AGE_LIMIT 0x34Cu         /* int32 [C] */
#define EN_CR_TIMER_35C 0x35Cu         /* int32 [C] counted down by the fields while positive */
#define EN_CR_ACTION_SAME 0x364u       /* int32 [C] -1 while the action is the requested one, else 0 */
#define EN_CR_ACCEL_Y 0x244u           /* float [C] vertical part of the table at +0x240 (the gravity step) */
#define EN_CR_NODE_POS 0x060u          /* float[3] [C] (in the extra node) position the extra node is moved to */

#endif
