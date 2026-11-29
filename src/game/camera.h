/* Module "camera" (0x80054254 .. 0x80060194, link order): the game cameras.
 *
 * Six camera records of 0x140 bytes at G_GAME_CAMERAS (GameCamera in
 * gdl_structs.h; the offsets used here are the CAM_* below).  The per-frame
 * driver (CameraUpdateAll, module frame_misc) runs CameraFollowApply for each
 * active camera, which picks the camera behaviour by mode / sub-mode and then
 * integrates its velocities (CameraIntegrate).
 *
 * Around them:
 *   - the tracked-object list (15 entries of 0x34 bytes at G_CAM_TRACKED):
 *     the objects the gameplay camera keeps on screen (players, bosses);
 *   - a short history of look-at points that is averaged (CameraTargetHistory*);
 *   - two decaying sideways / backwards offsets of the eye (CameraSideOffset*,
 *     CameraBackOffset*);
 *   - small vector helpers (heading / pitch from one point to another, move a
 *     point toward another).
 * Evidence: docs/symbols/evidence/dc_camera/README.md. */
#ifndef GDL_GAME_CAMERA_H
#define GDL_GAME_CAMERA_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- camera records ---- */
#define G_GAME_CAMERAS 0x8022C290u     /* GameCamera[6], stride 0x140 */
#define CAM_STRIDE 0x140u
#define CAM_ACTIVE 0x000u              /* u32 [C]: 0 = camera unused (CameraIntegrate does nothing) */
#define CAM_ROT 0x004u                 /* float[9] [C]: rotation; CameraIntegrate rebuilds it from CAM_ANGLES in sub-mode 0 (modes other than 4, 5) */
#define CAM_RENDER_POS 0x028u          /* float[3] [C]: position the view is drawn from */
#define CAM_EYE 0x04Cu                 /* float[3] [C]: integrated eye position */
#define CAM_VEL_A 0x064u               /* float[3] [C]: camera-space step added to the eye each frame */
#define CAM_VEL_B 0x070u               /* float[3] [C]: camera-space step added to the look-at point each frame */
#define CAM_ANGLES 0x07Cu              /* float[3] [C]: pitch, yaw, roll */
#define CAM_ANGLE_OFS 0x088u           /* float[3] [C]: offsets added to the angles by CameraUpdateAngles */
#define CAM_DIST 0x094u                /* float [C]: eye distance from the look-at point (set by CameraTrackRecenter) */
#define CAM_RADIUS 0x0B4u              /* float [I]: sideways shift of CameraFromOffsets */
#define CAM_MODE 0x0BCu                /* int32 [C]: mode (3 in gameplay) */
#define CAM_MODE_PREV 0x0C0u           /* int32 [C]: mode before the last change (CameraSetModes) */
#define CAM_SUBMODE 0x0C8u             /* int32 [C]: sub-mode */
#define CAM_SUBMODE_PREV 0x0CCu        /* int32 [C]: sub-mode before the last change */
#define CAM_TARGET 0x0F8u              /* float[3] [C]: look-at point (= G_CAMERA_EYES for camera 0) */
#define CAM_TARGET_VEL 0x110u          /* float[3] [I]: cleared by CameraTrackRecenter */
#define CAM_TARGET_PREV 0x104u         /* float[3] [C]: look-at point before CameraFocusPoint */
#define CAM_FOCUS_REC 0x0E8u           /* gaddr [C]: record whose centre (+0x38) sub-modes 3, 5..9 look at */
#define CAM_FOCUS_TIME 0x0A8u          /* int32 [C]: fields spent looking at the tracked box (focus item after 180) */

/* ---- tracked objects ---- */
#define G_CAM_TRACKED 0x8022CA20u      /* CamTracked[15], stride 0x34 */
#define CAM_TRACKED_MAX 15
#define TRK_STRIDE 0x34u
#define TRK_ACTIVE 0x00u               /* u32 [C]: 0 = free slot, else in use (CameraTrackSetActive stores any value) */
#define TRK_NODE 0x04u                 /* gaddr [C]: the object (pointer to its node word) */
#define TRK_14 0x14u                   /* float [I]: read by CameraTrackGet14; screen x of the object (CameraZoomGoal) */
#define TRK_SCREEN_X 0x14u
#define TRK_SCREEN_BOTTOM 0x18u        /* float [I]: largest screen y of the object */
#define TRK_SCREEN_TOP 0x20u           /* float [I]: smallest screen y of the object */
#define TRK_1C 0x1Cu                   /* float [I]: read by CameraTrackGet1C */
#define G_CAM_TRACKED_COUNT 0x8021CF00u /* int32 [C]: number of used slots */

/* ---- look-at history ---- */
#define G_CAM_TARGET_HIST 0x8022C210u  /* float[7][3] [C]: recent look-at points (CameraTargetHistoryPush) */
#define G_CAM_TARGET_HIST_N 0x8021CEA8u /* int32 [C]: entries in the history (0..6) */
#define CAM_TARGET_HIST_MAX 6

/* ---- other globals ---- */
#define G_CAM_CED8 0x8021CED8u         /* int32 [I]: set to 2 (recentre) or 3 (new tracked object) */
#define G_TRANSMITTER_CT 0x8021CEC8u         /* int32 [I]: set to -1 by CameraTrackRecenter (= G_TRANSMITTER_CT of player.h) */
#define G_CAM_SIDE_OFS 0x8021CF3Cu     /* float [C]: sideways eye offset, decays to 0 */
#define G_CAM_BACK_OFS 0x8021CEF4u     /* float [C]: backwards eye offset, decays to 0 */
#define G_CAM_OFS_USED 0x8021CEB4u     /* int32 [C]: set to 1 when an offset was applied */
#define G_CAMERA_FREEZE 0x8021CF40u    /* int32 [C]: non-zero: camera turns at the fast rate (CameraTurnToward) */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32 [C]: video fields of this logic frame */
#define G_PAUSED 0x8021CBB4u           /* int32 [C] */
#define G_HELP_PAUSE 0x8021D0C4u    /* int32 [C]: non-zero stops the effect update (help message / menu) */
#define G_CAM_FIXED_TARGET 0x8022CA10u /* float[3] [C]: render position of camera 0 in mode 3 with the integrate flag */
#define G_CAM_OVERLAY_BLIT 0x8019253Cu /* gaddr [C]: blit freed by CameraOverlayClear */
#define G_CAM_EDGE_ENABLE 0x80154D0Cu  /* u32 [C] (data): non-zero lets CameraEdgeNotify record */
#define G_CAM_EDGE_KIND 0x8021CEFCu    /* int32 [C]: kind of the last edge event */
#define G_CAM_EDGE_HIT 0x8021CEE0u     /* int32 [C]: set to 1 by an edge event */
#define G_CAM_EDGE_MAX 0x8021CF08u     /* int32 [C]: largest edge amount since cleared */
#define G_CAM_EDGE_T 0x8021CEC4u       /* float [C]: edge blend 0..1 (0.6 / 0.9 thresholds) */
#define G_CAM_ZOOM_GOAL 0x801925BCu    /* float [C]: distance goal set by CameraSetZoomGoal */
#define G_CAM_ZOOM_RATE 0x801925B8u    /* float [C]: its rate */
#define G_CAM_MOVED 0x8019251Cu        /* int32 [C]: set to 1 when the debug controls move the camera */
#define G_CAM_DBG_SPEED 0x80192520u    /* float [C]: debug camera roll speed, 0..1 */
#define G_GAME_STATE 0x8021CC00u       /* int32 [C] */
#define G_PLAYER_SWITCHES 0x8021D6F0u  /* u32[4] [C]: held switches per port */
#define G_LOCATOR7_POS_A 0x80220A60u   /* float[3] [C] */
#define G_LEVEL_MODE 0x8021CE90u       /* int32 [C]: negative: cameras look at the origin */
#define G_PLAYERS_IN_GAME 0x8021CC44u  /* u32 [C]: bit n = player n present */
#define G_CAMERA_CEE8 0x8021CEE8u      /* int32 [C]: 0 restarts the focus-item timer */
#define G_CAMERA_FOCUS_ITEM 0x8021CDB4u /* int32 [C]: object (index) the camera looks at after 180 fields, -1 none */
#define G_GAME_FLAGS 0x8021CCF0u       /* u32 [C]: 4 = camera tracks player 0 only */
#define G_STEP_LOCK 0x80157BCCu        /* u32 [C]: non-zero: camera tracks player 0 only */
#define G_TRANSMITTER_ALL 0x8021CEF0u  /* int32 [C]: selects the push of the tracked box along the view */
#define G_CAM_CLAMPED 0x80192568u      /* int32 [C]: 1 when CameraFocusPoint clamped the point */
#define G_CAM_CLAMP_STATE 0x80192564u  /* int32 [C]: 0 clamp, 1 clamp until it no longer moves the point, 2+ no clamp */
#define G_CAM_CLAMP_LO 0x8022C270u     /* float[3] [C]: box the look-at point is clamped into */
#define G_CAM_CLAMP_HI 0x8022C280u     /* float[3] [C] */
#define G_WORLD_BOUNDS 0x8022BFF0u     /* level header: word 0 non-zero once loaded; +0x2C / +0x34 depth, +0x38 / +0x40 reference x / z */
#define G_CAM_PITCH_GOAL 0x8021CF2Cu   /* float [C]: pitch the camera moves to with G_TRANSMITTER_ALL */
#define G_CAM_PITCH_CUR 0x80192538u    /* float [C]: current pitch of that motion */
#define G_CAM_DIRECTION 0x8021CF1Cu    /* int32 [C]: scroll direction 0..3 of the level */
#define G_CAM_DIRECTION_YAW 0x8012B6D0u /* float[4] [C] (data): base yaw of each direction */
#define G_DEBUG_CAMERA 0x8021CED0u     /* int32 [C]: non-zero: the base yaw is G_CAM_DEBUG_YAW */
#define G_CAM_DEBUG_YAW 0x8021CEE4u    /* float [C] */
#define G_CAMERA_FREEZE2 0x8021CEA4u   /* int32 [C]: non-zero stops the orbit camera */
#define G_CUR_CAMERA 0x8021CF04u       /* int32 [C]: camera drawn */
#define G_DT 0x8021CF5Cu               /* float [C]: seconds per logic frame */
#define G_CAM_EYE_OFS 0x801925D0u      /* float[3] [C]: eye offset of CameraFromOffsets */
#define G_CAM_AT_OFS 0x801925E0u       /* float[3] [C]: look-at offset of CameraFromOffsets */
#define G_CAM_D16C 0x8021D16Cu         /* int32 [I]: not negative: zoom bands raised by 0.3 */
#define G_CAM_DIST_MIN 0x8021CEBCu     /* float [C]: nearest eye distance (also the distance with one tracked object) */
#define G_CAM_DIST_MAX 0x8021CF44u     /* float [C]: farthest eye distance without a focus item */
#define G_CAM_FAST_ZOOM 0x8021CEB0u    /* int32 [C]: zoom out by 3 and without the 2-unit step limit */
#define G_CAM_ZOOM_STATE 0x80192528u   /* int32 [C]: 0 idle, -1 zooming in, 1 zooming out */
#define G_SCREEN_LEFT 0x8021CECCu      /* int32 [I]: play area on screen (CameraZoomGoal subtracts a 60 border) */
#define G_SCREEN_RIGHT 0x8021CF38u     /* int32 [I] */
#define G_SCREEN_TOP 0x8021CF14u       /* int32 [I] */
#define G_SCREEN_BOTTOM 0x8021CF28u    /* int32 [I] */
#define G_LEVEL_INFO 0x80154624u       /* gaddr [C]: current level record */
#define G_SCREEN_WIDTH 0x8021D1F0u     /* int32 [C]: display width */
#define G_SCREEN_HEIGHT 0x8021D1F8u    /* int32 [C]: display height */
#define LEVEL_BOX 0x50u                /* gaddr [C]: level box record (+0x36 int16 tested by CameraZoomStep) */
/* camera shake (CameraShakeStart / CameraShake) */
#define G_SHAKE_KIND 0x801925ECu       /* int32 [C]: 0 moves the second point, 1 the first, 2 both */
#define G_SHAKE_ON 0x801925F0u         /* int32 [C] */
#define G_SHAKE_PRIO 0x801925F4u       /* int32 [C]: a new shake needs at least this priority */
#define G_SHAKE_DELAY 0x801925F8u      /* int32 [C]: fields before the shake moves anything */
#define G_SHAKE_FRAMES 0x801925FCu     /* int32 [C]: fields left; also the phase of the shake */
#define G_SHAKE_AMOUNT 0x80192600u     /* float [C]: radius of the shake */

/* ---- debug camera cursors (camera_focus.c) ---- */
#define CAM_CUR_PLAYER 0x0D0u          /* int32 [C]: player the debug camera looks at */
#define CAM_CUR_CREATURE 0x0D4u        /* int32 [C] */
#define CAM_CUR_OBJECT 0x0D8u          /* int32 [C] */
#define CAM_CUR_MILESTONE 0x0DCu       /* int32 [C] */
#define CAM_CUR_LOOKOUT 0x0E0u         /* int32 [C] */
#define CAM_CUR_TRANSMITTER 0x0E4u     /* int32 [C]: never written by the transmitter walkers */
#define CAM_DBG_POINT_A 0x11Cu         /* float[3] [C]: set to a transmitter position */
#define CAM_DBG_POINT_B 0x128u         /* float[3] [C]: likewise */

/* ---- game records the cameras look at ---- */
#define G_PLAYERS 0x8021E3F0u          /* player records */
#define PLAYER_STRIDE 0x964u
#define PL_POS_PTR 0x00Cu              /* gaddr [C]: the player's node word (its address is the camera focus) */
#define PL_STATE 0xC8u                 /* int32 [C]: 1 / 6 = may be looked at */
#define G_CREATURES 0x80220BB0u        /* creature records */
#define CREATURE_STRIDE 0x368u
#define CREATURE_COUNT 25
#define CR_POS_PTR 0x004u              /* gaddr [C]: the creature's node word */
#define CR_STATE 0x09Cu                /* int32 [C]: 1 / 8 = may be looked at */
#define G_ITEMS 0x8021CDA8u          /* gaddr [C]: object records, stride 0xD8 */
#define G_OBJECT_COUNT 0x8021CDA0u     /* int32 [C] */
#define OBJECT_STRIDE 0xD8u
#define OBJ_DEF 0x00u                  /* gaddr [C]: definition; its word 0 is the type */
#define CAM_OBJ_NODE 0x04u                 /* gaddr [C]: node, 0 = none */
#define OBJ_SLOT 0xACu                 /* int16 [C]: -1 = free */
#define OBJ_POS 0x2Cu                  /* float[3] [C]: position */
#define G_MILESTONES 0x80226C50u       /* Milestone[], stride 0x50 */
#define G_MILESTONE_COUNT 0x8021CDC4u  /* int32 [C] */
#define MILESTONE_STRIDE 0x50u
#define G_LOOKOUTS 0x8022AB90u         /* Lookout[], stride 0x54 */
#define G_LOOKOUT_COUNT 0x8021CD8Cu    /* int32 [C] */
#define LOOKOUT_STRIDE 0x54u
#define G_TRANSMITTER_1 0x80229480u     /* transmitter record 1 (items.h G_TRANSMITTER_1 + 0x1C), stride 0x1C: int16 type, float[3] position at +4 */
#define G_TRANSMITTER_COUNT 0x8021CDC8u /* int32 [C] */
#define TRANSMITTER_STRIDE 0x1Cu
#define G_LOCATOR_DEBUG 0x8021D034u    /* int32 [C]: transmitter type the debug camera follows */

/* ---- guest routines called through the bridge ---- */
#define FN_CAMERA_PLACE_EYE 0x80057028u /* camera_DxDyHorzoff_7028(int cam, const float target[3]): eye placement of a frame */
#define FN_MATRIX_FROM_DIR 0x80061134u  /* frame_misc_80061134(const float dir[3], float m[9]) */

/* ---- C functions of the module ---- */
void CameraOverlayClear(void);                                             /* 0x80054B28 */
void VecMoveToward(const float *from, float *to, float dist);              /* 0x80054B64 */
uint32_t CameraSetModes(int32_t cam, int32_t mode, int32_t submode);       /* 0x80054C04 */
void CameraIntegrate(int32_t cam, int32_t to_render);                      /* 0x80054C54 */
void CameraCopy(gaddr src, gaddr dst);                                     /* 0x80054DD8 */
void CameraCopyIndex(int32_t src, int32_t dst);                            /* 0x80054FF8 */
float PitchTo(const float *to, const float *from);                         /* 0x8005656C */
float HeadingTo(const float *to, const float *from);                       /* 0x8005660C */
void CameraAimAt(int32_t cam, const float *target);                        /* 0x800566D8 */
void CameraFocusPoint(int32_t cam, float *out);                            /* 0x80055F80 */
void CameraTrackRecenter(int32_t cam, int32_t reset);                      /* 0x80056740 */
void CameraTrackClear(void);                                               /* 0x80056844 */
void CameraTrackAdd(gaddr node);                                           /* 0x80056888 */
void CameraTrackRemove(gaddr node);                                        /* 0x800569C4 */
void CameraTrackSetActive(gaddr node, uint32_t active);                    /* 0x80056970 */
float CameraTrackGet14(gaddr node);                                        /* 0x80056A5C */
float CameraTrackGet1C(gaddr node);                                        /* 0x80056AB8 */
float CameraSideOffsetDecay(float step);                                   /* 0x80056B14 */
void CameraSideOffsetApply(float yaw, float *eye);                         /* 0x80056B80 */
float CameraBackOffsetDecay(float step);                                   /* 0x80056C88 */
void CameraBackOffsetApply(float yaw, float *eye);                         /* 0x80056CF4 */
void CameraUpdateAngles(int32_t cam, int32_t reset);                       /* 0x80058688 */
void CameraOrbitView(int32_t cam);                                         /* 0x80059D54 */
float CameraZoomGoal(int32_t cam);                                         /* 0x80057890 */
int32_t CameraZoomStep(int32_t cam);                                       /* 0x80057D3C */
float CameraFitExtent(int32_t cam, const float *pos);                      /* 0x80056DF0 */
void CameraPlace(int32_t cam, const float *target);                        /* 0x800577E0 */
void CameraBackOff(int32_t cam);                                           /* 0x8005B510 */
void CameraFromOffsets(void);                                              /* 0x8005B9C0 */
void CameraTargetHistoryAverage(float *out);                               /* 0x800588C4 */
void CameraTargetHistoryPush(float *point);                                /* 0x80058990 */
float CameraTurnToward1(float cur, float target);                          /* 0x8005B5C0 */
float CameraYawToward(gaddr cam_record, float target);                     /* 0x8005BB04 */
void CameraEdgeNotify(int32_t amount, int32_t kind);                       /* 0x8005D790 */
void CameraSetZoomGoal(float near, float far);                             /* 0x8005E328 */
int32_t CameraNearestType9(void);                                          /* 0x8005CD24 */
void CameraShakeStart(int32_t kind, int32_t delay, int32_t frames, float amount, int32_t prio); /* 0x8005CE4C */
void CameraShake(float *a, float *b);                                      /* 0x8005CEAC */
void CameraDebugWalk(int32_t cam);                                         /* 0x80059550 */
void CameraDebugPan(int32_t cam);                                          /* 0x800596F8 */
void CameraDebugZoom(int32_t cam);                                         /* 0x8005BEB0 */
void CameraDebugRoll(int32_t cam);                                         /* 0x8005C0D0 */
float CameraTurnToward(float cur, float target);                           /* 0x8005F74C */

gaddr CameraFocusFirst(void);                                              /* 0x80058A58 */
gaddr CameraFocusPlayerNext(int32_t cam);                                  /* 0x80058B38 */
gaddr CameraFocusPlayerPrev(int32_t cam);                                  /* 0x80058BC4 */
gaddr CameraFocusCreatureNext(int32_t cam);                                /* 0x80058C58 */
gaddr CameraFocusCreaturePrev(int32_t cam);                                /* 0x80058CE0 */
gaddr CameraFocusObjectNext(int32_t cam);                                  /* 0x80058D70 */
gaddr CameraFocusObjectPrev(int32_t cam);                                  /* 0x80058E28 */
gaddr CameraFocusMilestoneNext(int32_t cam);                               /* 0x80058EDC */
gaddr CameraFocusMilestonePrev(int32_t cam);                               /* 0x80058F34 */
gaddr CameraFocusLookoutNext(int32_t cam);                                 /* 0x80058F8C */
gaddr CameraFocusLookoutPrev(int32_t cam);                                 /* 0x80058FEC */
void CameraFocusTransmitterNext(int32_t cam);                              /* 0x8005904C */
void CameraFocusTransmitterPrev(int32_t cam);                              /* 0x800590F8 */

/* ---- round 2 (agent dc_camera2): viewport, wall avoidance, title overlay, debug helpers ---- */
#define CAM_EYE_PREV 0x058u            /* float[3] [C]: eye before CameraAvoidWalls */
#define CAM_WALL_TIME 0x09Cu           /* int32 [C]: fields the view of the tracked objects was blocked (max 180; counts down when clear) */
#define CAM_EYE_LIMIT_Y 0x138u         /* float [I]: CameraViewportShrink lowers the eye while it is above this */
#define G_CAM_VP_FULL 0x80192610u      /* int32[4] [C]: full play area: left, right, top (larger y), bottom */
#define G_CAM_VP 0x80192620u           /* int32[4] [C]: viewport set by CameraApplyViewportRect, same layout */
#define G_CAM_VP_BORDER 0x80192630u    /* int32 [C]: border argument of MBSetViewport */
#define G_BOSS_CAM_CF18 0x8021CF18u    /* float [C]: horizontal viewport scale (boss_hud.h) */
#define G_BOSS_CAM_CEB8 0x8021CEB8u    /* float [C]: vertical viewport scale (boss_hud.h) */
#define G_CHARACTER_SELECT 0x8021CC08u /* int32 [C] (game_main.h) */
#define G_ATTRACT_STAGE 0x8021CBC0u    /* int32 [C] (game_main.h) */
#define G_WORLD_CE58 0x8021CE58u       /* int32 [C] (game_main.h): non-zero: no 0xC3 title message */
#define G_COMBO_BLOCK 0x8021D02Cu      /* int32 [C] (missiles.h): non-zero: no destination debug line */
#define G_GAME_FLAGS_RAW 0x8021CCE4u   /* u32 [C]: bit 0 set again when a camera hold ends with game flag 1 */
#define G_TRANSMITTER_C1 0x8021CEDCu   /* int32 [C]: transmitter index; CameraDebugDestination runs while C2 differs */
#define G_TRANSMITTER_C2 0x8021CEACu   /* int32 [C]: transmitter the destination line points at */
#define G_TRANSMITTER_POS 0x80229484u  /* float[3] [C]: position of transmitter record 1 (G_TRANSMITTER_1 + 4), stride 0x1C */
#define G_CAM_DEST_PITCH 0x80192598u   /* float [C]: pitch from the eye to transmitter C2 */
#define G_CAM_DEST_HEADING 0x8019259Cu /* float [C]: heading from the eye to transmitter C2 */
#define G_CAM_HOLD_KIND 0x8021CF24u    /* int32 [C]: kind of camera hold; 1 waits for the players (+0x224 == 1), -1 none */
#define G_CAM_CF0C 0x8021CF0Cu         /* int32 [I]: set to -1 when a camera hold ends */
#define PL_HOLD_READY 0x224u           /* int32 [I]: player record word that must be 1 to end a hold of kind 1 */
#define PL_7C0 0x7C0u                  /* int32 [I]: player record word; 0 lets the 0xC3 title message show */
#define G_CAM_TURN_HOLD 0x80192524u    /* int32 [C]: > 0: no new wall scan (set to 360 by a quarter turn, 0 by a half turn) */
#define G_CAM_WALL_HIT 0x80192548u     /* int32[4] (+1 word written by the scan) [C]: wall test per scroll direction */
#define G_CAM_TURN_DIR 0x8019252Cu     /* int32 [C]: +1 / -1, the step of the last direction change */
#define G_CAM_PITCH_DIR 0x80192534u    /* int32 [C]: > 0: a blocked view raises the pitch, else lowers it */
#define G_CAM_TITLE_TIME 0x80192604u   /* int32 [C]: level-title overlay time (91 at the start, 0 = remove) */
#define G_CAM_TITLE_SCALE 0x80192540u  /* float [C]: level-title text scale, 0.025 .. 2 */
#define G_CAM_TITLE_C3 0x8019260Cu     /* u32 [C]: 1 = the 0xC3 title message is shown */
#define STR_CAM_DEST 0x8012BCF8u       /* "DEST P=%4.1f, Y=%4.1f" */
#define STR_CAM_COL 0x8012BCA0u        /* "CAM COL: %s" */
#define STR_CAM_COL_POS 0x8012BCACu    /* "(%3.2f,%3.2f,%3.2f)   " */
#define STR_CAM_COL_BLANK1 0x8012BCC4u /* 11 blanks */
#define STR_CAM_COL_BLANK2 0x8012BCD0u /* 26 blanks */
#define STR_TEXTSCROLL 0x8012BCECu     /* "TEXTSCROLL" (blit name) */
#define FN_CAM_DEBUG_TEXT 0x800C41B8u  /* DebugTextLine(col, row, fmt, ...) */
#define FN_CAM_DEBUG_TEXT_COLOUR 0x800C3F58u /* game_services_800c3f58(colour): -1 = default */
#define FN_CAM_TITLE_SOUND_C1 0x8004B404u /* game_sound_8004b404(void): sound of title message 0xC1 */
#define FN_CAM_TITLE_SOUND_C2 0x80048D30u /* game_sound_80048d30(void): of 0xC2 */
#define FN_CAM_TITLE_SOUND_C3 0x8004B448u /* game_sound_8004b448(void): of 0xC3 */

#define G_CAM_LAST_C1 0x8021CEECu      /* int32 [C]: transmitter pair remembered by CameraTransmitterBlend (camera 0, split 0.5) */
#define G_CAM_LAST_C2 0x8021CED4u      /* int32 [C] */
#define G_CAM_TX_TIMER 0x801925C4u     /* int32 [C]: fields before the current transmitter may switch back (120 at a switch) */
#define G_CAM_TX_PREV 0x801925C0u      /* int32 [I]: transmitter compared with the pair before a switch back */
#define G_TRANSMITTER_RATIO 0x8021CF30u /* float [C] (player.h): position of the look-at point between C1 (0) and C2 (1) */
#define G_CAM_PITCH_MIN 0x8021CF10u    /* float [C]: least pitch goal with two or more tracked objects */
#define G_PACE_FIXED 0x8021D4A0u       /* int32 [C] (game_main.h): fixed player count of the pace */
#define G_CAM_YAW_HIST 0x80192558u     /* float[3] [C]: yaw at the start of the last three CameraYawFollow frames (word 0 is also
                                        * written by CameraAvoidWalls' scan as G_CAM_WALL_HIT[4]) */

#define CAM_FOLLOW_NODE 0x0C4u         /* gaddr [C]: node followed by CameraPlayerView (player 0's node word) */
#define CAM_VIEW_STATE 0x098u          /* int32 [C]: state of the following cameras (CameraPlayerView: 0, 1, 2, -1) */

#define G_CAM_IDLE_TIME 0x80192608u    /* int32 [C]: fields camera 0 was left alone; 90 restarts it (CameraGameplayFollow) */
#define G_CAM_ZOOM_RATE_PREV 0x801925B4u /* float [C]: G_CAM_ZOOM_RATE of the previous frame */
#define G_PLAYER_SWITCHES_RAW 0x8021D790u /* u32[] [C] (input/moves.h): latched switches per player */
#define PL_HOLD_STATE 0x8C8u           /* int32 [I]: player record word set to 4 when a camera hold ends */
#define PL_SCREEN_POINT 0x044u         /* float[3] [C]: point of a player tested against the screen border */

#define CAM_WALK_MILESTONE 0x0A0u      /* int32 [C]: milestone CameraMilestoneWalk heads for */
#define CAM_WALK_HEADING 0x0B0u        /* float [C]: heading of CameraMilestoneWalk; yaw goal of CameraOffsetsEdit */
#define G_CAM_WALK_END 0x8021D044u     /* int32 [C]: fields since the last milestone was reached */
#define G_PLAYER_REPEAT 0x8021D6E0u    /* u32[] [C] (input/moves.h): switches that repeat (edges), per port */
#define STR_CAM_EYE_OFS 0x8012BD10u    /* "CAM  OFFSET XZ=%4.1f, Y=%4.1f (2P)" */
#define STR_CAM_AT_OFS 0x8012BD34u     /* "ATTN OFFSET XZ=%4.1f, Y=%4.1f (3P)" */

#define PL_8EE 0x8EEu                  /* int16 [I]: player record field cleared when the level-title hold ends */

#define G_ATR_DEMO_MARKERS 0x8021D03Cu /* int32 [C] (attract.h): non-zero in game state 0x8008: camera 0 walks the milestones */
#define FN_CAM_ORBIT_PATH 0x8005AB98u  /* camera_8005ab98(int cam): scripted path camera of game state 0x8008 (guest code) */

#define G_CAMERA_CF20 0x8021CF20u      /* int32 [C] (boss_camera.h): non-zero: the level has its own camera mode (CameraSelectMode) */
#define G_CREATURE_COUNT 0x8021CD28u   /* int32 [C] (collision.h): creatures in the level (set from the level box at +0x34, 10 in state 0x8008) */
#define G_TRANSMITTER_A 0x8021CD9Cu    /* gaddr [C] (boss_camera.h): the type 1 transmitter (+4 position, +0x10 pitch, +0x14 heading) */
#define G_CAM_OFS_COUNTER 0x8021CF34u  /* int32 [C]: fields the eye offsets have been active (shown by the debug text) */
#define G_CAM_PRINT_MODE 0x8021D494u   /* int32 [C]: 3 shows the eye offset debug text */
#define G_CAM_IDLE_FIELDS 0x8021D040u  /* int32 [C]: fields in which the transmitter camera had fewer than two transmitters to follow */
#define G_CAM_YAW_RATE 0x801925A0u     /* float [C]: yaw turn rate toward the transmitter's yaw (rad per field) */
#define G_CAM_PITCH_RATE 0x801925A4u   /* float [C]: pitch rate toward the transmitter's pitch */
#define G_CAM_YAW_RATE_PREV 0x801925A8u /* float [C]: yaw rate of the last switch */
#define G_CAM_PITCH_RATE_PREV 0x801925ACu /* float [C]: pitch rate of the last switch */
#define G_CAM_TX_BLEND 0x801925B0u     /* float [C]: weight of the nearer transmitter, see CameraTransmitterTrack */
#define G_ENEMY_STATE 0x8022C054u      /* gaddr [C]: array of 0x50-byte records (word 0 state, +4 kind, +0x28 name) the debug overlay describes */

void CameraPathStep(int32_t cam);                                          /* 0x8005AB98 */
int32_t PlayerScreenEdgeLimit(int32_t player, float *move);                 /* 0x8005D7F8 */
void CameraInitAll(int32_t fixed);                                         /* 0x800551C8 */
void CameraPlaceEye(int32_t cam);                                          /* 0x80057028 */
void CameraInitLevel(int32_t force);                                       /* 0x8005D0B8 */
int32_t CameraProbeFit(int32_t last_player);                               /* 0x8005E3F0 */
void CameraTransmitterTrack(int32_t cam);                                  /* 0x8005A1EC */
void CameraYawTurn(int32_t cam);                                           /* 0x8005A8B4 */
void CameraDebugPrint(void);                                               /* 0x80054254 */
void CameraApplyViewportRect(void);                                        /* 0x80055038 */
void CameraViewportShrink(int32_t cam);                                    /* 0x80059F50 */
void CameraDebugDestination(int32_t cam);                                  /* 0x8005A0B4 */
void CameraDebugTurn(int32_t cam);                                         /* 0x8005BFA4 */
int32_t CameraHoldEnd(int32_t cam);                                        /* 0x80059C5C */
int32_t CameraCollisionDebug(int32_t cam);                                 /* 0x80057ECC */
void CameraAvoidWalls(int32_t cam);                                        /* 0x80058064 */
void CameraTitleStart(void);                                               /* 0x800591A4 */
void CameraTitleScroll(void);                                              /* 0x80059338 */
int32_t CameraTransmitterBlend(int32_t cam, float split);                  /* 0x8005C1CC */
void CameraYawFollow(int32_t cam);                                         /* 0x8005C8B0 */
void CameraPlayerView(int32_t cam);                                        /* 0x8005E880 */
void CameraGameplayFollow(int32_t cam);                                    /* 0x8005ECF8 */
void CameraMilestoneWalk(int32_t cam);                                     /* 0x8005B700 */
void CameraOffsetsEdit(int32_t cam);                                       /* 0x8005BC30 */
int32_t CameraTitleHold(int32_t cam);                                      /* 0x800597EC */
void CameraFollowApply(int32_t cam);                                       /* 0x8005F88C */

#endif
