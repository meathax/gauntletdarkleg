/* Module texmod (0x8006F17C .. 0x800711BC): texture modifiers (free-running texture
 * animations and texture-coordinate scrolls of an animation file, and the "special"
 * texture cycles of the player models), the sequence table of an animation tree, and
 * the action-to-animation state machines of the players and the creatures.
 *
 * Despite the link-order name only the first half is about textures: 0x8006F820
 * (master name ActionDebugDraw) is the per-frame animation selection of a player
 * action; its debug text is only drawn with G_GAME_FLAGS bits 1 and 3.  0x80070AF8 is
 * the same for a creature (master name EnemyDebugDraw_helper_0af8). */
#ifndef GDL_GAME_TEXMOD_H
#define GDL_GAME_TEXMOD_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"
#include "game/anim.h" /* G_UV_SCROLL_SLOTS, G_GAME_TICK, Atree calls */

/* ---- globals ---- */
#define G_TEXMOD_SPECIAL_COUNT 0x80201118u     /* int32 [C]: special texmods in use (at most 5; reset by AnimResetCounters_eb5c) */
#define G_TEXMOD_SPECIALS 0x80201120u          /* AnimTexAnim[5] [C]: special texture cycles; tex_target < 0 = free slot */
#define TEXMOD_SPECIAL_MAX 5
#define G_TEXMOD_SCROLL_COUNT 0x802012D8u     /* int32 [C]: UV scroll slots handed out (at most 20) */
#define TEXMOD_SCROLL_MAX 0x14
/* G_UV_SCROLL_SLOTS (anim.h) 0x8023FE60: 16 bytes per slot, scale u at +0, offset u at +4, scale v at +8, offset v at +0xC */
#define G_GAME_FLAGS_TM 0x8021CCF0u            /* u32 [C]: G_GAME_FLAGS; bits 1 and 3 together show the player action debug lines */
#define G_PACE_INDEX_TM 0x8021CC60u            /* int32 [C]: G_PACE_INDEX (player.h), row of the pace tables */
#define G_PACE_SPEED_TM 0x8021CCBCu            /* float [C]: G_PACE_SPEED (player.h, enemy_update.h): smoothed game speed */
#define G_ACTION_NAMES 0x8012C848u             /* gaddr[0x7C] [C]: player action names ("READY" ...),
                                                * also the name list of AnimSeqTableBuild for the player trees */
#define G_CREATURE_ACTION_PRIO 0x8015500Cu     /* int32[] [C]: priority of a creature action request (EnemyActionRequest) */
#define G_CR_REST_SLOW_A 0x801550B8u           /* float[] [C]: per pace row: below this speed a creature rests 120 fields after an attack */
#define G_CR_REST_FAST_A 0x8015508Cu           /* float[] [C]: below this speed (and not below the one above) it rests 60 fields */
#define G_CR_REST_SLOW_B 0x80155110u           /* float[] [C]: the same pair for the creature actions 0x18..0x1A */
#define G_CR_REST_FAST_B 0x801550E4u

/* strings */
#define STR_TEXMOD_NO_TEX 0x8012C7E8u     /* "TEXMOD with 0 texidx, tex:%s srx:%s" */
#define STR_TEXMOD_MAX_SCROLL 0x8012C80Cu /* "> Max %d scrolling textures" */
#define STR_TEXMOD_MAX_SPECIAL 0x8012C828u /* "> Max %d Special Texmods" */
#define STR_ACTION_LINE 0x8012D0C4u       /* "ACTION:%s NEXT:%s D:%s INT:%d RPT:%d DIDT:%d" */
#define STR_ACTION_SEQ_LINE 0x8012D0F4u   /* "  SEQ:%s  frame:%.1f/%d      " */

/* guest routines that stay original code */
#define FN_TM_DEBUG_PRINTF 0x800C4784u    /* DebugPrintf(fmt, ...) */
#define FN_TM_DEBUG_LINE 0x800C41B8u      /* game_services_800c41b8(column, line, fmt, ...): debug text line */
#define FN_TM_CREATURE_FX 0x80075CACu     /* int collision_80075cac(int a, int kind): starts a creature attack effect, returns its id */

/* ---- texture-animation entry (AnimTexAnim, 0x58 bytes): the two names in its pad ---- */
#define TA_NAME 0x04u     /* char[0x20] [C] texture that is replaced */
#define TA_SRC_NAME 0x24u /* char[0x20] [C] source texture (tex_base -1) */

/* ---- player record (G_PLAYERS, 0x964 bytes): fields of the action state machine ----
 * The Player struct of player.h cannot be included next to anim.h (macro conflicts), so the
 * offsets are named here. */
#define PA_KIND 0x004u        /* int32 [C] player kind: 2, 3 no weapon node toggle; 4, 6, 7 change the move factors */
#define PA_ATREE 0x05Cu       /* Atree [C] animation tree (anim.frame +0x78, anim.speed +0x88, anim.looping +0x94, anim.status +0x96) */
#define PA_FLAGS_F4 0x0F4u    /* u32 [C] 0x20000000: throws (class 6) play at half speed */
#define PA_FLAGS_F8 0x0F8u    /* u32 [C] 0x620000: shield up (READY becomes SHIELD_READY, walk/run SHIELD_RUN) */
#define PA_FLAGS_FC 0x0FCu    /* u32 [C] 0x10000: actions at 3/4 speed */
#define PA_ACTION 0x228u      /* int32 [C] current action (index of G_ACTION_NAMES) */
#define PA_ACTION_NEXT 0x22Cu /* int32 [C] requested action */
#define PA_SEQS 0x230u        /* {int32 seq, int32 frames}[0x7C] [C] animation sequence of each action (AnimSeqTableBuild), -1 none */
#define PA_WEAPON_NODE 0x638u /* gaddr [C] MBNode whose flag 2 the throws clear and set */
#define PA_THROWS 0x7C4u      /* int32 [C] boss stump / finish sequence state (dc_player_action); kind 6: ATTPWRATHROW sets 0x1000 only from 2 on */
#define PA_FLAGS_860 0x860u   /* u32 [C] 0x8000: falls and get-ups (0x69 and above) at double speed */
#define PA_ACTION_CLASS 0x87Cu /* int32 [C] ActionClass of the action shown (player.h action_class: rage grows below 7) */
#define PA_ATTACKING 0x880u   /* int32 [C] 1 while an attack animation of the chain runs */
#define PA_ATTACK_AGAIN 0x884u /* int32 [C] the attack was requested again while one ran (next combo step) */
#define PA_ACT_EVENTS 0x88Cu  /* u32 [C] bits set when an action ends: 1 attack, 2 quick, 4 slow/step, 8 low kick, 0x10 power ... */
#define PA_TARGET_ANGLE 0x890u /* float [C] angle to the target: picks the left / right / turn-around attack */
#define PA_MOVE_EVENTS 0x8FCu /* u16 [C] 1 walk/run/shove step ended, 2 second walk/run step ended */
#define PA_ANIM_FLAGS 0x8FEu  /* u16 [C] 0xD0: animation at normal speed; 0x100 defend, 0x200 other defends, 0x400 shove, 0x800 victory, 2 down */
#define PA_MOVE_SCALE 0x924u  /* float [C] movement factor of the current action */
#define PA_TURN_SCALE 0x928u  /* float [C] turning factor of the current action */
#define PA_CAN_ACT 0x92Cu     /* float [C] 1 or 0 */
#define PA_CAN_STEER 0x930u   /* float [C] 1 or 0 */
#define PA_ACTION_TIME 0x934u /* float [C] set to -1 when an action ends */

/* ---- creature record (G_CREATURES, 0x368 bytes; enemy_update.h CR_*) ---- */
#define CA_NODE 0x004u       /* gaddr [C] MBNode of the creature (CR_NODE) */
#define CA_ATREE 0x054u       /* Atree [C] (anim.looping at +0x8C) */
#define CA_ACTION 0x0B4u      /* int32 [C] current action */
#define CA_ACTION_NEXT 0x0B8u /* int32 [C] requested action (EnemyActionRequest) */
#define CA_SEQS 0x0BCu        /* {int32 seq, int32 frames}[] [C] animation sequence of each action, -1 none */
#define CA_WORD_260 0x260u    /* int32 [C] read by actions 0x13 / 0x15 (the frames word of entry 0x34 of the table) */
#define CA_EVENTS 0x2ACu      /* u32 [C] 1, 2, 0x10: attack ended */
#define CA_REST 0x35Cu        /* int32 [C] fields of rest after an attack; while positive attacks are not requested */

/* player actions (G_ACTION_NAMES); numbers that appear in the state machine */
enum {
    ACT_READY = 0x00, ACT_DEFEND1 = 0x01, ACT_DEFEND2 = 0x02, ACT_DEFENDR = 0x03, ACT_SHOVE = 0x08,
    ACT_WALK1 = 0x09, ACT_WALK2 = 0x0A, ACT_RUN1 = 0x0B, ACT_RUN2 = 0x0C, ACT_SHIELD_READY = 0x0D,
    ACT_SHIELD_RUN = 0x0E, ACT_HITREACT = 0x13, ACT_DEATHGRABS = 0x14, ACT_DEATHGRAB = 0x15,
    ACT_DEATHGRABR = 0x16, ACT_ATTSTART = 0x17, ACT_ATTSLOW1 = 0x18, ACT_ATTSLOW1R = 0x19,
    ACT_ATTQUICK1 = 0x1A, ACT_ATTQUICK2 = 0x1B, ACT_ATTQUICK3 = 0x1C, ACT_ATTQUICK2R = 0x1D,
    ACT_ATTQUICK3R = 0x1E, ACT_ATTQ3RIGHT = 0x1F, ACT_ATTQ2RIGHT = 0x20, ACT_ATTQ3LEFT = 0x23,
    ACT_ATTQ2LEFT = 0x24, ACT_ATTQ2180 = 0x27, ACT_ATTQ3180 = 0x28, ACT_ATTQ2180L = 0x2B,
    ACT_ATTQ3180L = 0x2C, ACT_ATTSTEP1 = 0x2F, ACT_ATTSTEP2 = 0x30, ACT_ATTSTEP3 = 0x31,
    ACT_ATTSTEP2R = 0x32, ACT_ATTSTEP3R = 0x33, ACT_ATTQ3TOSTEP1 = 0x34, ACT_ATTWALK2 = 0x36,
    ACT_ATTLOW1 = 0x38, ACT_ATTLOW2 = 0x39, ACT_ATTLOWR = 0x3A, ACT_ATTLOWK = 0x3B, ACT_ATTLOWKR = 0x3C,
    ACT_ATTPWRALOW = 0x3D, ACT_ATTPWRALOWR = 0x3E, ACT_ATTPWRACLOSE = 0x3F, ACT_ATTPWRACLOSER = 0x40,
    ACT_ATTPWRAMED = 0x41, ACT_ATTPWRAMEDR = 0x42, ACT_ATTPWRATHROW = 0x43, ACT_ATTPWRATHROWR = 0x44,
    ACT_ATTPWRB = 0x45, ACT_ATTPWRC = 0x46, ACT_COMBOACT1 = 0x47, ACT_COMBOACT2 = 0x48, ACT_COMBOACT3 = 0x49,
    ACT_THROW1S = 0x4A, ACT_THROW2S = 0x4B, ACT_THROW1 = 0x4C, ACT_THROW2 = 0x4D, ACT_THROW1R = 0x4E,
    ACT_THROW2R = 0x4F, ACT_SSHOT1 = 0x50, ACT_SSHOT2 = 0x51, ACT_SSHOTR = 0x52, ACT_ATTBREATHE = 0x53,
    ACT_ATTBREATHER = 0x54, ACT_ATTCHOP = 0x55, ACT_ATTCHOPR = 0x56, ACT_ATTFIREL = 0x57, ACT_ATTFIRELR = 0x58,
    ACT_ATTFIRER = 0x59, ACT_ATTFIRERR = 0x5A, ACT_MAGICS = 0x5C, ACT_MAGICR = 0x5D, ACT_THROWPOTIONS = 0x5E,
    ACT_THROWPOTIONR = 0x5F, ACT_STUN2 = 0x60, ACT_VICTORY = 0x61, ACT_START = 0x62, ACT_DEATH = 0x64,
    ACT_PICK = 0x65, ACT_STUN1 = 0x66, ACT_WEBREACT = 0x67, ACT_HITREACT2 = 0x68, ACT_HITREACT3 = 0x69,
    ACT_FALLDOWN = 0x6A, ACT_GETUP = 0x6B, ACT_FALLFRNT = 0x6C, ACT_GETUP2 = 0x6D, ACT_FLYUP = 0x6E,
    ACT_COMBOWAR1 = 0x6F, ACT_COMBODWF2 = 0x76, ACT_GRABBED = 0x7B
};

/* ---- functions ---- */
void TexmodAddScroll(gaddr file, int32_t model);                                   /* 0x8006F17C */
int32_t TexmodFind(gaddr file, gaddr name, gaddr out);                             /* 0x8006F384 texmod_8006f384 */
int32_t TexmodAddSpecial(int32_t model, gaddr name, int32_t src_model, gaddr src_name, int32_t count,
                         int32_t period);                                          /* 0x8006F438 */
void TexmodSpecialFree(int32_t slot);                                              /* 0x8006F574 PlayerUnload_helper_f574 */
void TexmodSpecialsTick(void);                                                     /* 0x8006F5B8 texmod_8006f5b8 */
void EnemyActionRequest(gaddr creature, uint32_t action);                          /* 0x8006F694 texmod_8006f694 */
void AnimSeqTableBuild(gaddr atree, gaddr out, gaddr names);                       /* 0x8006F700 texmod_8006f700 */
int32_t ActionClass(uint32_t action);                                              /* 0x8006F794 ActionDebugDraw_helper_f794 */
void PlayerActionAnimate(gaddr player);                                            /* 0x8006F820 ActionDebugDraw */
uint32_t EnemyActionAnimate(gaddr creature);                                       /* 0x80070AF8 EnemyDebugDraw_helper_0af8 */

#endif
