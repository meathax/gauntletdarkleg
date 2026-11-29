/* Module frame_misc (0x80060194 .. 0x8006194C): game cameras, world-to-screen
 * helpers and per-game statistics. */
#ifndef GDL_FRAME_MISC_H
#define GDL_FRAME_MISC_H
#include <stdint.h>
#include "gdl_game.h"
#include "engine/gdl_engine.h" /* G_MB_CUR_VIEW */

#define G_STAT_GAME_OPEN 0x80192634u    /* uint8 [I]: 1 while the statistics record of the running game is open */
#define G_STAT_PLAYER_OPEN 0x80192638u  /* uint8[4] [I]: 1 while the record of player n is open (cleared by StatEndGame) */
#define G_STAT_LEVEL_SIZES 0x80156FC0u  /* int32[] [I]: number of statistics slots of each group */

#define G_PLAYERS 0x8021E3F0u          /* player records, 0x964 bytes each [I]; +0x76C credits */
#define G_GAME_CAMERAS 0x8022C290u     /* GameCamera[6] */
#define G_SCREEN_HEIGHT 0x8021D1F8u    /* int32 [I]: display height in lines (384 = design height) */
#define STR_STAT_END_GAME 0x8012BE80u  /* "StatEndGame: pidx=%d credits=0" */

#define FN_MB_WORLD_TO_SCREEN 0x800AAC80u /* void MBWorldToScreen(const float *point, const float *matrix, int, int16_t out[2]) */
#define FN_GAME_SERVICES_C45E4 0x800C45E4u /* int game_services_800c45e4(void) */
#define FN_STAT_BIT_SET 0x8008D8B4u       /* void missiles_8008d8b4(int bit) */
#define FN_STAT_BIT_CLOSE 0x8008D910u     /* void missiles_8008d910(int bit, int credits) */
#define FN_AUDIT_ADD 0x800CB19Cu          /* int eeprom_800cb19c(int counter, int amount) */
#define FN_AUDIT_HISTOGRAM 0x800CBE50u    /* int eeprom_800cbe50(int table, u32 value) */
#define FN_FATAL_ERROR_FM 0x800C486Cu      /* void FatalError(const char *fmt, ...) */
#define FN_AUDIT_SLOT_ADD 0x800CC270u     /* void eeprom_800cc270(int bank, int slot, int amount) */

#define G_CAMERA_FREEZE 0x8021CF40u    /* int32 [I]: non-zero stops camera smoothing */
#define G_CAMERA_FREEZE2 0x8021CEA4u   /* int32 [I]: likewise */
#define G_CAMERA_SETTLE 0x8021CEF8u    /* int32 [I]: frames since smoothing restarted (smoothing starts at 3) */


#define G_CAM_MODE_CYCLE 0x80192518u     /* uint32 [C]: debug camera selector: bits 0-1 index G_CAM_DBG_MODES, bits 2-5 (x4) index G_CAM_DBG_SUBMODES */
#define G_CAM_DBG_MODES 0x80154D10u      /* int32[4] [C] (data): modes of the debug camera cycle */
#define G_CAM_DBG_SUBMODES 0x80154D20u   /* int32[10] [C] (data): sub-modes of the debug camera cycle (5..10: look at a player, creature, object, ...) */
#define G_CAM_LEVEL_MODES 0x8012BE30u    /* int32[] [C] (data): camera mode of the levels from 30 up */
#define G_DEBUG_SWITCHES 0x8021D6ECu     /* u32 [C]: switches of the debug camera (0x400 next, 0x200 previous object) */
#define G_CAMERA_CF20 0x8021CF20u        /* int32 [C] (boss_camera.h): non-zero: the level has its own camera mode */
#define G_ITEM_TRACK_DEFAULT 0x8021E3FCu /* node word of player 0 (G_PLAYERS + 0xC) */

#define FN_FM_SERIAL_NUMBER 0x800F7124u    /* gaddr *pic_serial_SerialNumber_7124(void): pointer to the board serial number string pointer */
#define FN_AUDIT_READ 0x800CAF68u          /* int eeprom_800caf68(int counter): audit counter value */
#define G_AUDIT_CODE_KEY 0x80154D48u       /* gaddr [C] (data): key string of the audit codes (two groups of four letters) */

void CameraBasisFromForward(const float *dir, float *m);                       /* 0x80061134 */
void AuditCodeEncode(char *out, const char *key, int32_t number);              /* 0x80061748 */
void AuditCodeNext(char *out);                                                 /* 0x800618F8 */
void CameraUpdateAll(void);                                                    /* 0x80060DC8 */
void CameraSelectMode(int32_t cam);                                            /* 0x80060194 */
void CameraSmoothPosition(int32_t camera);                                     /* 0x80060B90 */
void CamWorldToScreen(int32_t camera, float *x, float *y, const float *point); /* 0x800612DC */
void ViewWorldToScreenF(int32_t unused, float *x, float *y, const float *point); /* 0x80061350 */
void ViewWorldToScreenInt(int32_t unused, int32_t *x, int32_t *y, const float *point); /* 0x800613B8 */
void StatReset(void);                   /* 0x80061454 */
void StatEndAll(void);                  /* 0x80061484 */
void StatGameBegin(void);               /* 0x80061508 */
void StatGameEnd(void);                 /* 0x80061530 */
void StatPlayerBegin(int32_t player);   /* 0x80061558 */
void StatEndGame(int32_t player, int32_t credits); /* 0x8006159C */
void StatAuditCount11(void);            /* 0x80061610 */
void StatHistogram3(uint32_t value);    /* 0x80061630 */
void StatHistogram4(uint32_t value);    /* 0x80061650 */
int32_t StatSlotIndex(int32_t packed);  /* 0x80061670 */
void StatSlotAdd0(int32_t packed, int32_t amount); /* 0x800616D8 */
void StatSlotAdd1(int32_t packed, int32_t amount); /* 0x80061710 */

#endif
