/* PlayerActionUpdate (0x80033D14 .. 0x800380E0, link-order module effects_tables): the per-frame action routine
 * of a player record.  Only caller: PlayerUpdate (0x80020B6C).  See player_action.c.
 *
 * One call per player per frame of play:
 *   1. the command of the frame (enemy_80031198: joystick, buttons, magic), the camera-relative stick heading and the
 *      wanted motion (knock-back velocity, stick, the special motions of actions 0x70/0x76 and command 0x12);
 *   2. the motion against the world: items, other players, walls, the floor, platforms, creatures and critters
 *      (the enemy_8003xxxx player group, still guest code), the push on other players, the "it" tag;
 *   3. the target in front (enemy_80032b18), the automatic attack / grab choice, rage gain and drain, the hold
 *      command (8 -> 9) and the boss-defeated command 0x11;
 *   4. the action request (+0x22C) from the command, the "stump" sequence of the boss levels (+0x7C4 states 1..4),
 *      PlayerActionAnimate (texmod), then the attack events of the animation (+0x88C: hits, missiles, magic, the
 *      rage blast, the shield effect), the new position and facing;
 *   5. grab / throw partners (+0x610 / +0x614) by character kind, and the DAMG entries of the attack actions.
 */
#ifndef GDL_PLAYER_ACTION_H
#define GDL_PLAYER_ACTION_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- player record fields used here (byte offsets; Player in game/player.h has some of them) ---- */
#define PA_NUM          0x000u /* int32 [C] player number */
#define PA_KIND         0x004u /* int32 [C] character kind (0..7): selects the grab / throw rule of the partner switch */
#define PA_NODE         0x00Cu /* gaddr [C] MBNode of the model */
#define PA_MATRIX       0x010u /* float[12] [C] rotation; +0x28/+0x30 the facing (x, z) */
#define PA_FACE_X       0x028u /* float [C] */
#define PA_FACE_Y       0x02Cu /* float [C] */
#define PA_FACE_Z       0x030u /* float [C] */
#define PA_POS          0x034u /* float[3] [C] position */
#define PA_CENTRE       0x044u /* float[3] [C] centre: help messages, sounds, magic and stump effects */
#define PA_TRACE_POS    0x050u /* float[3] [C] position used for the player / platform probes */
#define PA_ATREE        0x05Cu /* gaddr [C] AtreeNode: +0x50 height offset copied to its MBNode +0x64 */
#define PA_ANIM_FRAME   0x078u /* float [C] frame of the running animation */
#define PA_ANGLES       0x0A4u /* float[3] [C] MatFromAngles input; +0xA8 the facing angle */
#define PA_HEADING      0x0A8u /* float [C] */
#define PA_HELD_POS     0x0B0u /* float[3] [C] throw origin for kinds 4 and 7 (plus +0x7C8) */
#define PA_STATE_C8     0x0C8u /* int32 [C] 1: magic may be used */
#define PA_HIT_DAMAGE   0x0E4u /* float [C] damage of a hit */
#define PA_SPEED        0x0F0u /* float [C] walking speed */
#define PA_POWER_FLAGS  0x0F4u /* uint32 [C] power-up flags: hit mode; 0x100000/0x10000000/0x480000 pick attacks */
#define PA_FLAGS_F8     0x0F8u /* uint32 [C] 0x10000 step sound 3; 0x80000 grab; 0x200000 hold; 0x400000 shock */
#define PA_WEAPON       0x0FCu /* uint32 [C] weapon flags: 0x1 pole, 0x10/0x20/0x40/0x400/0x1000.. kinds */
#define PA_FLAGS_100    0x100u /* uint32 [C] bit 0 set by a grab */
#define PA_TIMER_1B6    0x1B6u /* int16 [C] stump and partner release timer */
#define PA_BOUNCE_TIME  0x1B8u /* int16 [C] frames before the next wall bounce turn */
#define PA_COMMAND      0x224u /* int32 [C] command of the frame (written before the stump override) */
#define PA_ACTION       0x228u /* int32 [C] running action */
#define PA_REQUEST      0x22Cu /* int32 [C] requested action */
#define PA_PARTNER      0x610u /* gaddr [C] grabbed / grabbing player record */
#define PA_PARTNER_NEW  0x614u /* gaddr [C] partner taken over at the start of a grab action (0x47/0x48) */
#define PA_FX_NODE      0x624u /* gaddr [C] node of shock / spark effects */
#define PA_STUMP_NODE   0x628u /* gaddr [C] parent of the stump light */
#define PA_SHIELD_NODE  0x62Cu /* gaddr [C] parent of the shield effect */
#define PA_GRAB_NODE    0x634u /* gaddr [C] node a grabbed partner is attached to */
#define PA_LIGHT_NODE   0x688u /* gaddr [C] node of the stump light effect */
#define PA_AURA         0x6A0u /* gaddr [C] non-zero: the 0x10000000 event throws a missile */
#define PA_POWER_TREE   0x6E8u /* gaddr [C] Atree of the power-up model */
#define PA_RAGE         0x75Cu /* float [C] rage 0..100 */
#define PA_MAGIC_COUNT  0x778u /* int32 [C] magic potions; kinds at +0x77C */
#define PA_MAGIC_KINDS  0x77Cu /* uint32[] [C] */
#define PA_LEVEL        0x7A0u /* int32 [C] experience level */
#define PA_STUMP        0x7C4u /* int32 [C] stump sequence 0 none, 2 start, 3 wait, 4 run (>= 2: walk only) */
#define PA_HELD_OFS     0x7C8u /* float[3] [C] attachment offset (WorldAttachFromNode) */
#define PA_DEMO_OFS     0x7D4u /* float[3] [C] attachment offset; demo record adds it */
#define PA_RADIUS       0x7E0u /* float [C] body radius */
#define PA_HEIGHT       0x7E4u /* float [C] body height */
#define PA_VEL          0x7E8u /* float[3] [C] carried velocity (x, z used) */
#define PA_PUSH         0x7F4u /* float[3] [C] push from other players (x, z) */
#define PA_KNOCK        0x800u /* float[3] [C] knock-back velocity, decays by 0.667 */
#define PA_PREV_POS     0x80Cu /* float[3] [C] position before this frame */
#define PA_MOVE         0x818u /* float[3] [C] wanted motion of this frame */
#define PA_GOAL         0x824u /* float [C] heading goal */
#define PA_STUN_UNTIL   0x828u /* float [C] game time until which command 1 becomes a stun (code 100) */
#define PA_HOLD_TIME    0x82Cu /* float [C] seconds in command 8 / 9 */
#define PA_TARGET_ITEM  0x838u /* gaddr [C] item aimed at */
#define PA_SAVED_83C    0x83Cu /* int32 [C] restored after the second item probe */
#define PA_FLOOR_Y      0x840u /* float [C] floor height */
#define PA_SURF_FLAGS   0x84Cu /* uint32 [C] flags of the surface (step sound kind bits 2..3) */
#define PA_SURFACE      0x850u /* gaddr [C] surface under the player */
#define PA_WALL         0x854u /* gaddr [C] wall touched this frame */
#define PA_FLOOR_Y2     0x858u /* float [C] second floor height (step sound 4 when above +0x840) */
#define PA_SURF_860     0x860u /* uint32 [C] 0x4000: target search while attached; 0x8000: floor rule */
#define PA_SURF_864     0x864u /* uint32 [C] 0x8000: no view limit, velocity kept; 0x18060: fast rise */
#define PA_CLASS        0x87Cu /* int32 [C] class of the shown action (texmod ActionClass) */
#define PA_ATTACK_AGAIN 0x884u /* int32 [C] combo in progress: no automatic hold */
#define PA_ATTACK_TIME  0x888u /* float [C] game time of the last attack event */
#define PA_EVENTS       0x88Cu /* uint32 [C] animation events (bits 0..7 hit, 8..15 missile, 16 spark, 17..18 magic,
                                * 24 shield, 25 rage blast, 28 throw missile, 29 shield 2) */
#define PA_TARGET_ANGLE 0x890u /* float [C] angle from the facing to the target */
#define PA_RAGE_HOLD    0x894u /* float [C] rage taken when the attack lands */
#define PA_GRAB_LOCK    0x8E8u /* int16 [C] non-zero: other players do not push this one */
#define PA_IT_TIME      0x8F0u /* uint16 [C] frames since the "it" tag; > 60 passes it on */
#define PA_MAGIC_FLAGS  0x8F2u /* uint16 [C] 1 magic pending, 2 / 4 button variants, 0x10 cancel */
#define PA_PENDING      0x8F6u /* int16 [C] pending command: 1 -> 10, 2 -> 16, 3 -> 21 */
#define PA_GRAB_SOUND   0x8F8u /* int16 [C] grab sound played */
#define PA_STEP_EVENTS  0x8FCu /* uint16 [C] footstep events (bit 0..1) */
#define PA_FLAGS_8FE    0x8FEu /* uint16 [C] 1 moved; 4 pushed; 8 walking allowed; 0x10 grabbed; 0x20 attached;
                                * 0x40 released; 0x80 holding; 0x700 camera stick; 0x800 boss rule off */
#define PA_SPEED_924    0x924u /* float [C] speed factor */
#define PA_TURN_928     0x928u /* float [C] turn rate factor */
#define PA_STICK_92C    0x92Cu /* float [C] stick factor */
#define PA_PREV_FRAME   0x934u /* float [C] animation frame of the previous call */
#define PA_VIEW_LIMIT   0x938u /* int32 [C] PlayerMoveViewLimit result (negated after a wall) */

/* ---- globals not named in the included headers ---- */
#define G_PA_OPT_D468       0x8021D468u /* int32 [I] non-zero: magic without potions */
#define G_PA_GAME_TIME      0x8021CF58u /* float [C] game time in seconds (= G_GAME_TIME) */
#define G_PA_INV_DT         0x8021CF50u /* float [C] 1 / G_DT (= G_INV_DT) */
#define G_PA_SLOW_FACTOR    0x8021CC04u /* float [C] creature speed factor (< 1: slow motion) */
#define G_PA_PLAYERS_N      0x8021CC14u /* int32 [C] players in game (= G_PLAYERS_IN_GAME_N) */
#define G_PA_BOSS_DEFEATED  0x801570E8u /* int32 [C] (= G_BOSS_DEFEATED) */
#define G_PA_CAM_HEADING    0x8022C310u /* float [C] camera heading added to the stick heading */
#define G_PA_STICK_P0       0x8021D738u /* float [C] stick strength of player 0 (G_LL_MOVES[0] + 0x18), read for
                                         * every player by the hit-probe test (original quirk) */
#define G_PA_WALL_SURF      0x8015B884u /* gaddr [C] wall surface of the last enemy_800313f8 */
#define G_PA_WALL_POINT     0x8015B868u /* float[3] [C] contact point of that wall */
#define G_PA_WALL_NORMAL    0x8015B878u /* float[3] [C] its normal (x at +0, z at +8) */
#define G_PA_FLOOR_SURF     0x8021CD44u /* gaddr [C] second floor surface of enemy_8003170c */
#define G_PA_FLOOR_Y2       0x8021CD40u /* float [C] its height */
#define G_PA_FLOOR_POINT    0x80226C04u /* float[3] [C] floor contact point */
#define G_PA_FLOOR_PROBE    0x80226BE0u /* probe record passed to enemy_80031e48 */
#define G_PA_PLATFORM_Y     0x8022FEE8u /* float [C] platform height of enemy_800328bc (result 2) */
#define G_PA_STUMP_LIGHT    0x8021CE54u /* int32 [C] effect id of the stump light, -1 none */

/* ---- strings ---- */
#define STR_PA_CHIMKEY_PART 0x801285E8u /* "CHIMKEY_PART" */
#define STR_PA_PARTICLE1_A  0x801285F8u /* "PARTICLE1_A" */
#define STR_PA_POJOBODY1    0x80128604u /* "POJOBODY1_HE#1" */

/* ---- original routines still called as guest code ---- */
#define FN_PA_INPUT          0x80031198u /* enemy_80031198(player): command of the frame */
#define FN_PA_WALLS          0x800313F8u /* enemy_800313f8(player, pos, move, radius): wall hit (G_PA_WALL_*) */
#define FN_PA_FLOOR          0x8003170Cu /* enemy_8003170c(player, pos, move, radius, height, wall): floor result */
#define FN_PA_SLIDE          0x80031E48u /* enemy_80031e48(probe, player, move): non-zero stops the item probe */
#define FN_PA_CREATURES      0x80032004u /* enemy_80032004(player, from, to, out, radius, height): creature or -1 */
#define FN_PA_CRITTERS       0x80032208u /* enemy_80032208(player, from, to, out, radius, height): critter or 0 */
#define FN_PA_PLAYERS        0x800322BCu /* enemy_800322bc(player, from, to, out, radius, height, mode): player or -1 */
#define FN_PA_ITEMS          0x80032554u /* enemy_80032554(player, from, to, out, radius, mode, item_out): hit */
#define FN_PA_AFTER_MOVE     0x800327A0u /* enemy_800327a0(player) */
#define FN_PA_PLATFORMS      0x800328BCu /* enemy_800328bc(player, pos, move, radius, height): 0, 1 or 2 */
#define FN_PA_TARGET         0x80032B18u /* enemy_80032b18(player, from, dir, out, creature_out, item_out): distance */
#define FN_PA_HIT_CREATURE   0x80033058u /* enemy_80033058(player, creature, damage, mode, at, flag) */
#define FN_PA_HIT_ITEM       0x800331B8u /* enemy_800331b8(player, item, damage, mode) */
#define FN_PA_CHOOSE         0x800332A8u /* enemy_800332a8(player, heading_out, facing): move code */
#define FN_PA_TOUCH          0x80033600u /* enemy_80033600(player, surface, pos, point) */
#define FN_PA_AIM            0x80033994u /* enemy_80033994(player, dir, out, dist, rise, flags, creature, item): speed */
#define FN_PA_CREATURE_HIT   0x80027220u /* enemy_80027220(creature, damage, attacker, mode, at, push, flag) */
#define FN_PA_CRITTER_HIT    0x80098EB4u /* critter_80098eb4(critter, damage, attacker, mode, at, push, flag) */
#define FN_PA_EFFECT_AT      0x80075050u /* collision_80075050(kind, pos): effect id */
#define FN_PA_THROW          0x80075078u /* collision_80075078(kind, player, pos, vel, size, damage, gravity) */
#define FN_PA_SPARK          0x80075860u /* collision_80075860(pos): effect id */
#define FN_PA_FLASH_AT       0x80075A18u /* collision_80075a18(pos, player, other): effect id */
#define FN_PA_DEMO_RECORD    0x80092694u /* demo_record_80092694(player, pos) */
#define FN_PA_PSYS_CREATE    0x800BCBD0u /* mb_psys_800bcbd0(matrix, parent, 0, 1): particle system or 0 */
#define FN_PA_PSYS_RATES     0x800BC36Cu /* mb_psys_800bc36c(psys, a, b) */
#define FN_PA_PSYS_PARM      0x800BC748u /* MBPsysSetPParm(psys, index, a, b, c, d) */
#define FN_PA_PSYS_TEXTURE   0x800BC870u /* mb_psys_800bc870(psys, texture) */
#define FN_PA_PSYS_SPEEDS    0x800BC52Cu /* mb_psys_800bc52c(psys, a, b, c, d) */
#define FN_PA_PSYS_LIFE      0x800BC1ECu /* mb_psys_800bc1ec(psys, life, b) */
#define FN_PA_PSYS_SCALE     0x800BC5ECu /* mb_psys_800bc5ec(psys, scale) */
/* sounds (game_sound_*): player number argument unless noted */
#define FN_PA_SND_GRAB_HIT   0x80047C34u /* (pos) */
#define FN_PA_SND_SHOT       0x80049374u
#define FN_PA_SND_SHIELD2    0x800494D0u /* (player, 0, 0) */
#define FN_PA_SND_SHIELD     0x800495F0u
#define FN_PA_SND_SHIELD_A   0x80049690u
#define FN_PA_SND_SHIELD_B   0x800496E0u
#define FN_PA_SND_SHOT_8000  0x80049730u
#define FN_PA_SND_SHOT_4000  0x80049780u
#define FN_PA_SND_MAGIC      0x800497D0u
#define FN_PA_SND_GRAB       0x80049A48u
#define FN_PA_SND_STEP       0x80049BD0u /* (player, foot, surface kind) */
#define FN_PA_SND_IT         0x8004A82Cu /* (pos) */
#define FN_PA_SND_RAGE       0x8004B1E4u
#define FN_PA_SND_STUMP      0x8004BB4Cu /* (phase, pos) */

void PlayerActionUpdate(gaddr player); /* 0x80033D14 */

#endif
