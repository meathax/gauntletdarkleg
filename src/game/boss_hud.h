/* Module "boss_hud" (0x8009D1C8 .. 0x8009E820, link order).  The boss fight
 * support that is not the boss camera itself:
 *   - start and end of a boss fight (BossFightStart, BossDefeated: passport
 *     stamps, hero counts, the boss key effect, the health meters hidden);
 *   - the boss health meters: up to three meters of one or two segments
 *     (background and foreground blits "<name>_METER_BG<n>" / "_FG<n>"),
 *     whose foreground width follows the shown health (HealthMeter*);
 *   - the boss loot: coins and boss icons thrown out of a dead boss as
 *     items with a velocity, bouncing on the floor (BossLoot*, BossIconsDrop);
 *   - helpers of the boss camera (module boss_camera): a damped approach of
 *     one value to a target, the choice of the nearest transmitter, the
 *     players' centre or bounding box (BossCam*, Players*).
 * Evidence: docs/symbols/evidence/dc_boss_hud/README.md. */
#ifndef GDL_GAME_BOSS_HUD_H
#define GDL_GAME_BOSS_HUD_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- globals of this module ---- */
#define G_HM_COUNT 0x802041D0u      /* int32 [C]: health meters in use (at most 3) */
#define G_HM_X 0x802041D4u          /* int32 [C]: x of the meter added last (foreground blits use it) */
#define G_HM_NEXT_X 0x802041D8u     /* int32 [C]: x of the next meter (previous x + width) */
#define G_HM_BG 0x802041E0u         /* gaddr[3][2] [C]: background blits per meter and segment */
#define G_HM_FG 0x802041F8u         /* gaddr[3][2] [C]: foreground (bar) blits per meter and segment */
#define G_HM_SEGMENTS 0x80204210u   /* int32[4] [C]: segments of each meter (1 or 2) */
#define G_HM_SHOWN 0x80204220u      /* float[4] [C]: health shown, moves 3 per field towards the real one */
#define G_HM_MAX 0x80204230u        /* float[4] [C]: full health */
#define G_HM_PAD_A 0x80204240u      /* int32[4] [C]: texels of the bar texture before the bar (segment 1) */
#define G_HM_PAD_B 0x80204250u      /* int32[4] [C]: texels after the bar (segment 2) */
#define G_BOSS_DEFEATED 0x801570E8u /* int32 [C]: set when the boss dies */
#define G_BOSS_KEY_FX 0x8021D170u   /* int32 [C]: effect id of the boss key */
#define G_BOSS_LOOT_COUNT 0x8021D160u /* int32 [C]: entries of G_BOSS_LOOT in use (at most 32) */
#define G_BOSS_LOOT 0x80237B30u     /* BossLoot[32] [C]: { gaddr item; float velocity[3]; } */
#define BOSS_LOOT_STRIDE 0x10u
#define G_BOSS_ICONS 0x801570F8u    /* data: 4 entries of 0x1C: char name[16], int32 +0x10, int32 +0x14, float +0x18 */
#define G_BOSS_CAM_CEB8 0x8021CEB8u /* float [C]: 1.0 after BossCamBlockReset */
#define G_BOSS_CAM_CF18 0x8021CF18u /* float [C]: 1.0 after BossCamBlockReset */
#define G_BOSS_CAM_TRANSMITTER 0x80157198u /* int32 [C]: 0-based transmitter the boss camera uses (-1 none) */
#define BOSS_TRANSMITTER_TABLE 0x80229480u /* transmitter 1 (G_TRANSMITTERS + 0x1C), stride 0x1C: +0 int16 type, +4 x, +0xC z */

/* ---- globals of other modules (same names and values as in their headers) ---- */
#ifndef G_DT
#define G_DT 0x8021CF5Cu            /* float: seconds per logic frame */
#endif
#ifndef G_INV_DT
#define G_INV_DT 0x8021CF50u        /* float: 1 / G_DT */
#endif
#ifndef G_LEVEL_STATE
#define G_LEVEL_STATE 0x8021D16Cu   /* int32: current level (0x26..0x28: the last bosses) */
#endif
#ifndef G_LEVEL_MODE
#define G_LEVEL_MODE 0x8021CE90u    /* int32: current level number */
#endif
#ifndef G_BOSS_FIGHT
#define G_BOSS_FIGHT 0x8021D168u    /* gaddr: boss camera record during a boss fight */
#endif
#ifndef G_PLAYERS
#define G_PLAYERS 0x8021E3F0u /* player records, stride 0x964 */
#endif
#ifndef G_ITEMS_TREE_LEVEL
#define G_ITEMS_TREE_LEVEL 0x8021CD78u /* gaddr: atree file "items/level%s" */
#endif
#ifndef G_WORLD_CE9C
#define G_WORLD_CE9C 0x8021CE9Cu    /* int32: non-zero: players take no damage */
#endif
#ifndef G_FIELDS_THIS_FRAME
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame */
#endif
#ifndef G_CAMERA_CF20
#define G_CAMERA_CF20 0x8021CF20u   /* int32: cleared before the normal camera update */
#endif
#ifndef G_AMBIENT_PRIO
#define G_AMBIENT_PRIO 0x8021CD98u  /* int32: priority of the ambience */
#endif
#ifndef G_AMBIENT_MODE
#define G_AMBIENT_MODE 0x8021CD54u  /* int32: its mode word */
#endif
#ifndef G_BOSS_FOLLOW
#define G_BOSS_FOLLOW 0x801570E4u /* int32 [C]: set by BossFightStart; non-zero selects BossCamUpdateFollow, and MissileHitCreature counts a hit on a creature of the level only while it is 0 (was G_BOSS_FOLLOW / G_BOSS_FOLLOW) */
#endif
#ifndef G_FLOOR_DEFAULT_Y
#define G_FLOOR_DEFAULT_Y 0x8021CE60u /* float: level floor height */
#endif
#ifndef G_PLAYERS_IN_GAME_N
#define G_PLAYERS_IN_GAME_N 0x8021CC14u /* int32: players in a state of the game */
#endif
#ifndef G_BOSS_CAM_ACTIVE
#define G_BOSS_CAM_ACTIVE 0x80157168u /* u32 [C]: boss camera initialised (0 = BossCamUpdate initialises it, then 1; cleared by BossFightStart and before a level); non-zero also turns the screen-edge limiter off and lets the boss camera decide whether cameras update (was G_BOSS_CAM_ACTIVE / G_BOSS_CAM_ACTIVE) */
#endif
#ifndef G_TRANSMITTER_COUNT
#define G_TRANSMITTER_COUNT 0x8021CDC8u
#endif
#ifndef G_LOCATOR7_POS_A
#define G_LOCATOR7_POS_A 0x80220A60u /* float[3] */
#endif
#ifndef G_GAME_CAMERA_MATRIX
#define G_GAME_CAMERA_MATRIX 0x80237D40u /* game camera record (camera-to-world 3x4 first); BossCamBlockReset clears 0xBC bytes */
#endif
#ifndef G_MB_IDENTITY_MATRIX
#define G_MB_IDENTITY_MATRIX 0x80158D60u /* float[12]: identity 3x4 */
#endif

/* ---- player record fields read here ---- */
#define BH_PL_POS 0x34u        /* float[3] position */
#define BH_PL_POS_ALT 0xBCu    /* float[3] position used while +0x8FE has 0x20 */
#define BH_PL_STATE 0xC8u      /* int32: 1 in play, 10/11 continue */
#define BH_PL_FLAGS_8FE 0x8FEu /* u16: 0x20 = use +0xBC */

/* ---- routines that stay original code ---- */
#define FN_DEBUG_PRINTF 0x800C4784u  /* DebugPrintf(fmt, ...) */
#define FN_BH_SPRINTF 0x8011BA20u    /* sprintf */
#define FN_PASSPORT_STAMP 0x80064470u     /* passport_80064470(player record, bits) */
#define FN_BOSS_KEY_SOUND 0x80049820u     /* game_sound_80049820(pos): the boss key sound of the level */

void BossDefeated(void);                                                        /* 0x8009D1C8 */
void BossFightStart(gaddr critter, int32_t ambience);                           /* 0x8009D410 */
void HealthMetersReset(void);                                                   /* 0x8009D470 */
int32_t HealthMeterAdd(gaddr name, int32_t segments, int32_t width, int32_t pad_a, int32_t pad_b,
                       int32_t with_background, float health);                  /* 0x8009D48C */
void HealthMeterUpdate(int32_t meter, float health);                            /* 0x8009D6C8 */
int32_t BossLootAdd(int32_t type, int32_t subtype, gaddr name, int32_t c8, int32_t c4, float cc,
                    const float *pos, const float *velocity);                   /* 0x8009D9D4 */
void BossLootUpdate(void);                                                      /* 0x8009DAF4 */
void BossLootDrop(gaddr pos, gaddr velocity, float spread);                     /* 0x8009DD08 */
void BossIconsDrop(gaddr pos, gaddr velocity, float spread);                    /* 0x8009DFE8 */
float BossCamApproach(float value, float target, float *speed, float min_speed, float max_speed,
                      float accel, int32_t wrap, float rest);                   /* 0x8009E0C4 */
float BossCamApproachSym(float value, float target, float *speed, float max_speed, float accel,
                         int32_t wrap, float rest);                             /* 0x8009E238 */
void BossCamBlockReset(void);                                                        /* 0x8009E278 */
gaddr BossCamPickTransmitter(const float *pos);                                 /* 0x8009E2C0 */
float PlayersOffsetSum(float *out, const float *pos);                           /* 0x8009E440 */
void BossCamBlendTarget(float *out, const float *pos, float lag);               /* 0x8009E53C (no list entry) */
float PlayersBounds(float *out, float *min, float *max, int32_t box);           /* 0x8009E614 */

#endif
