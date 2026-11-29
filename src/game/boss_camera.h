/* Module "boss_camera" (0x8009E820 .. 0x800A0C68, link order): the camera of
 * the boss levels.  The level record's word +0x5C points to a boss camera
 * parameter record (G_BCAM_REC); while it is set, BossCamUpdate (called from
 * the frame loop instead of the normal camera update) places the game camera
 * at a distance, yaw and pitch around a look-at point:
 *   - BossCamUpdateFixed (no follow flag 0x801570E4): look-at point from the
 *     boss HUD routine boss_hud_8009e614, clamped to the level box, yaw from
 *     the nearest transmitter, distance pushed out while players leave the
 *     view;
 *   - BossCamUpdateFollow: look-at point follows the boss (or an effect, or
 *     the character-select origin) plus an offset that is blended by the zoom,
 *     yaw from the players' directions (BossCamPlayersYaw) or the boss's
 *     facing, distance and pitch from the record;
 *   - the debug free camera (game flag 4) driven by the switches of ports 1-3.
 * The camera state is a block of globals at 0x80237D40 (G_BCAM_*): the
 * camera-to-world matrix the engine draws with, the look-at point, the smoothed
 * yaw / distance / pitch with their smoothing velocities.
 * Evidence: docs/symbols/evidence/dc_boss_camera/README.md. */
#ifndef GDL_GAME_BOSS_CAMERA_H
#define GDL_GAME_BOSS_CAMERA_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- the boss camera block (0x80237D40 .. 0x80237DFC) ---- */
#define G_BCAM_MATRIX 0x80237D40u    /* float[12] [C]: camera-to-world 3x4 of the game camera (= G_GAME_CAMERA_MATRIX) */
#define G_BCAM_EYE 0x80237D64u       /* float[3] [C]: eye position (translation row of the matrix) */
#define G_BCAM_POS 0x80237D94u       /* float[3] [C]: look-at point */
#define G_BCAM_FROM 0x80237DA0u      /* float[3] [C]: start of the current approach of the look-at point */
#define G_BCAM_APPROACH 0x80237DACu  /* float[3] [C]: smoothed unit direction of the approach */
#define G_BCAM_APPROACH_V 0x80237DB8u /* float[3] [C]: smoothing velocities of that direction */
#define G_BCAM_TRAVEL 0x80237DC4u    /* float [C]: distance moved along the approach (0 = no approach) */
#define G_BCAM_TRAVEL_V 0x80237DC8u  /* float [C]: its smoothing velocity */
#define G_BCAM_NEAR 0x80237DCCu      /* float [C]: distance below which the camera backs off (record +0x18 x 1.5, or +0x14) */
#define G_BCAM_DIR 0x80237DD0u       /* float[3] [C]: view direction (look-at to eye) */
#define G_BCAM_YAW 0x80237DDCu       /* float [C]: yaw, kept in (-pi, pi] */
#define G_BCAM_YAW_V 0x80237DE0u     /* float [C]: its smoothing velocity */
#define G_BCAM_DIST 0x80237DE4u      /* float [C]: eye distance from the look-at point */
#define G_BCAM_DIST_V 0x80237DE8u    /* float [C]: its smoothing velocity */
#define G_BCAM_ZOOM 0x80237DECu      /* float [C]: 0..1, where the distance lies between record +0x0C and +0x14 */
#define G_BCAM_EDGE 0x80237DF0u      /* float [C]: smallest frustum distance of the players (negative: one is outside) */
#define G_BCAM_PITCH 0x80237DF4u     /* float [C]: pitch, kept in (-pi, pi] */
#define G_BCAM_PITCH_V 0x80237DF8u   /* float [C]: its smoothing velocity */
#define G_BCAM_CLEAR 0x80237E00u     /* 0x54 bytes [I] cleared by BossCamReset */
#define BCAM_CLEAR_SIZE 0x54u
#define G_BCAM_716C 0x8015716Cu      /* u32 [I]: cleared by BossCamReset */
#define G_BCAM_UP 0x80158D3Cu        /* float[3] [C] (data): the direction rotated by -yaw and tilted by -pitch */

/* ---- the boss camera parameter record (level record +0x5C) ---- */
#define G_BCAM_REC 0x8021D178u       /* gaddr [C]: copy of G_LEVEL_INFO +0x5C taken by BossCamInit; 0 = no boss camera */
#define BCR_FLAGS 0x00u              /* u32 [C]: 1 boss +0x40 / +0x208, 2 no reverse view, 4 no facing test, 8 bounds centre,
                                      * 0x10 look-at from the bounds, 0x20 yaw from the bounds; 0x100 / 0x200 state:
                                      * zooming in / backing off (rewritten every frame) */
#define BCR_ANGLE 0x04u              /* float [C]: half-angle of the facing cone (yaw offset) */
#define BCR_ANGLE_COS 0x08u          /* float [C]: cos(BCR_ANGLE), set by BossCamInit */
#define BCR_DIST_MIN 0x0Cu           /* float [C]: follow camera: closest distance */
#define BCR_DIST_MIN_FIXED 0x10u     /* float [C]: fixed camera: closest distance */
#define BCR_DIST_MAX 0x14u           /* float [C]: follow camera: half of the farthest distance */
#define BCR_DIST_NEAR 0x18u          /* float [C]: fixed camera: 2/3 of G_BCAM_NEAR (BCR_DIST_MAX when 0) */
#define BCR_PITCH_NEAR 0x1Cu         /* float [C]: pitch (negated) at zoom 0 */
#define BCR_PITCH_FAR 0x20u          /* float [C]: pitch (negated) at zoom 1 */
#define BCR_OFFSET_NEAR 0x24u        /* float[3] [C]: look-at offset at zoom 0 */
#define BCR_OFFSET_FAR 0x30u         /* float[3] [C]: look-at offset at zoom 1 (x >= 999998: copy of the near one) */
#define BCR_OFFSET_EFFECT 0x3Cu      /* float[3] [C]: offset added to a followed effect */
#define BCR_OFFSET_SELECT 0x48u      /* float[3] [C]: offset added to the character-select origin */

/* ---- the boss record (G_BOSS_FIGHT) ---- */
#define G_BOSS_FIGHT 0x8021D168u     /* gaddr [C]: boss record during a boss fight, 0 otherwise */
#define BOSS_KIND 0x000u             /* gaddr [C]: kind record; +0x8C its radius */
#define BOSS_KIND_RADIUS 0x8Cu
#define BOSS_POS 0x040u              /* float[3] [C]: position */
#define BOSS_FACING_X 0x1FCu         /* float [C]: facing direction, x */
#define BOSS_FACING_Z 0x204u         /* float [C]: facing direction, z */
#define BOSS_POS_ALT 0x208u          /* float[3] [C]: second position (body centre) */

/* ---- other globals ---- */
#define G_LEVEL_INFO 0x80154624u     /* gaddr [C]: current level record (+0x50 level box, +0x5C boss camera record) */
#define LEVEL_BOX 0x50u              /* gaddr [C]: box record, min at +0x0C, max at +0x18 */
#define LEVEL_BCAM 0x5Cu
#define G_BOSS_CAM_ACTIVE 0x80157168u /* u32 [C]: boss camera initialised (0 = BossCamUpdate initialises it, then 1; cleared by BossFightStart and before a level); non-zero also turns the screen-edge limiter off and lets the boss camera decide whether cameras update (was G_BOSS_CAM_ACTIVE / G_BOSS_CAM_ACTIVE) */
#define G_BOSS_FOLLOW 0x801570E4u    /* int32 [C]: set by BossFightStart; non-zero selects BossCamUpdateFollow, and MissileHitCreature counts a hit on a creature of the level only while it is 0 (was G_BOSS_FOLLOW / G_BOSS_FOLLOW) */
#define G_BCAM_HOLD 0x801570ECu      /* int32 [C]: non-zero keeps the look-at point where it is */
#define G_BCAM_TUNE 0x80157170u      /* float[10] [C] (data): smoothing constants, see BossCamSmoothAngles / BossCamTrack */
#define G_BCAM_EFFECT 0x8021D170u    /* int32 [C]: effect slot the camera follows, -1 = none */
#define G_BCAM_CF18 0x8021CF18u      /* int32 [I]: cleared every boss camera frame */
#define G_SELECT_ORIGIN 0x8022C1A0u  /* int32 [I]: non-zero (with G_WORLD_CE9C) puts the look-at point at +0x38 of this block */
#define G_GAME_STATE 0x8021CC00u     /* int32 [C] */
#define G_GAME_FLAGS 0x8021CCF0u     /* u32 [C]: 2 debug text, 4 free camera */
#define G_GAME_MODE 0x8021D494u      /* int32 [C]: debug text only when >= 2 */
#define G_TRANSMITTER_A 0x8021CD9Cu  /* gaddr [C]: the type-1 transmitter (+0x04 position, +0x10 pitch, +0x14 heading) */
#define G_WORLD_CE9C 0x8021CE9Cu     /* int32 [C]: non-zero doubles the follow camera's farthest distance */
#define G_DEBUG_CAMERA 0x8021CED0u   /* int32 [C] */
#define G_CUR_CAMERA 0x8021CF04u     /* int32 [C] */
#define G_CAMERA_CF20 0x8021CF20u    /* int32 [C] */
#define G_CAMERA_FREEZE 0x8021CF40u  /* int32 [C]: set by BossCamStartCalc, cleared once the distance has settled */
#define G_DT 0x8021CF5Cu             /* float [C]: seconds per logic frame */
#define G_MB_CUR_VIEW 0x8021D1F4u    /* gaddr [C]: MBView; +0x88 eye position */
#define G_PLAYER_SWITCHES 0x8021D6F0u /* u32[4] [C]: held switches per port; ports 1-3 drive the free camera */
#define G_GAME_CAMERA_0 0x8022C290u  /* GameCamera[0] */
#define G_EFFECTS 0x8022D610u        /* Effect[] [C], stride 0xD8: word 0 is the MBNode (+0x60 position) */
#define G_PLAYERS 0x8021E3F0u        /* player records */
#define PLAYER_STRIDE 0x964u
#define PL_POS 0x34u                 /* float[3] [C] */
#define PL_POS_RIDE 0xBCu            /* float[3] [C]: position used with PL_FLAGS 0x20 */
#define PL_STATE 0xC8u               /* int32 [C]: 1 = in play */
#define PL_CENTER 0x44u              /* float[3] [C] */
#define PL_CENTER_OFS 0x818u         /* float[3] [C]: added to PL_CENTER for the frustum test */
#define PL_RADIUS 0x7E4u             /* float [C] */
#define PL_FLAGS 0x8FEu              /* u16 [C] */

/* ---- guest routines called through the bridge ---- */
#define FN_DEBUG_TEXT_4310 0x800C4310u       /* game_services_800c4310(0x1800, column, row, fmt, ...): debug text line */
#define FN_FATAL_ERROR 0x800C486Cu      /* FatalError(fmt) */
#define FN_SPRINTF_BC 0x8011BA20u       /* sprintf */
#define FN_MATRIX_FROM_DIR 0x80061134u  /* frame_misc_80061134(const float dir[3], float m[12]) */
#define STR_BCAM_NO_BOSS 0x8013308Cu    /* "BossCamStartCalc called with no boss" */
#define STR_BCAM_YAW1 0x80132FFCu       /* "YAW1: %.2f VEC1: %.2f %.2f %.2f " */
#define STR_BCAM_YAW2 0x80133020u       /* "YAW2: %.2f VEC2: %.2f %.2f %.2f " */
#define STR_BCAM_ATN 0x80133044u        /* " ATN:%.2f %.2f %.2f" */
#define STR_BCAM_REF 0x80133058u        /* " REF:%.2f %.2f %.2f" */
#define STR_BCAM_DY 0x8013306Cu         /* "BCAM DY:%.2f DD:%.2f DP:%.2f " */
#define STR_BCAM_FOLLOW 0x801330B4u     /* follow camera line (yaw, distance, pitch) */
#define STR_BCAM_STATE 0x801330D4u      /* "BCAM Y:%.0f P:%.0f D:%.2f(%.2f) ..." */

float BossCamPlayersYaw(float *out, const float *at, uint32_t with_boss);              /* 0x8009E820 */
void BossCamBoundsCenter(float *out, const float *lo, const float *hi, float t, int32_t bounds); /* 0x8009EBFC */
float BossCamPlayersEdge(const float *cam_matrix);                                     /* 0x8009ED9C */
float BossCamEdge(const float *cam_matrix, const float *pos, float radius);            /* 0x8009EE60 */
void BossCamInit(void);                                                                /* 0x8009EEC0 */
void BossCamFreeFly(void);                                                             /* 0x8009EFB8 */
void BossCamFromView(void);                                                            /* 0x8009F2C4 */
void BossCamTrack(const float *target);                                                /* 0x8009F354 */
void BossCamSmoothAngles(float yaw, float dist, float pitch);                          /* 0x8009F6A4 */
void BossCamStartCalc(void);                                                           /* 0x8009F81C */
void BossCamMenuStep(void);                                                            /* 0x8009F928 */
void BossCamUpdateFixed(void);                                                         /* 0x8009F970 */
void BossCamUpdateFollow(void);                                                        /* 0x8009FD10 */
int32_t BossCamUpdate(void);                                                           /* 0x800A0898 */
void BossCamReset(void);                                                               /* 0x800A0C38 */

#endif
