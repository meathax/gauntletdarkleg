/* Module viewers, part 2: the developer screens of the model, texture, animation and sound viewers
 * (0x80067B70 .. 0x8006B554).  The functions are entered from the developer menu (table in data at 0x8012C060 ..) every frame
 * the screen is up; each draws its screen with debug text calls (rows through 0x800C4098, lines through 0x800C3F74), steps its
 * selections with the debug controller (DebugStepInt / DebugStepFloat) and returns 1 when the exit button (0x100 of the
 * controller word at 0x8021D790) is pressed, 0 otherwise.  Names of the functions follow docs/symbols/master_symbols.csv unless
 * docs/symbols/evidence/dc_viewers/proposed_master_symbols.csv lists a better one. */
#ifndef GDL_DEBUG_VIEWERS_H
#define GDL_DEBUG_VIEWERS_H
#include <stdint.h>
#include "debug_a.h"

/* ---- viewers_model.c ---- */
uint32_t DebugModelViewer(void);              /* 0x80067B70 */
uint32_t DebugFrameAmbientViewer(void);       /* 0x80069AC8 (viewers_FrameAmbient_9ac8) */
/* ---- viewers_tex.c ---- */
uint32_t DebugTextureViewer(void);            /* 0x8006845C */
/* ---- viewers_anim.c ---- */
uint32_t DebugAnimViewer(void);               /* 0x80068FB8 */
/* ---- viewers_audio.c ---- */
void viewers_8006a228(void);                  /* 0x8006A228 */
uint32_t viewers_8006a7e0(void);              /* 0x8006A7E0 (the "Audio" viewer; not in ghidra_functions.tsv, in extra_functions.tsv) */

/* ---- state shared by the model, animation and frame viewers ---- */
#define VV_NODE          0x8019EC3Cu /* gaddr: object node of the viewer ("AAANULLOBJ"); 0 = the viewer is not set up */
#define VV_CLEAR_SEL     0x8019EAD4u /* int: row of the clear colour table at 0x8012BFE0 (12 bytes each) */
#define VV_TEXOVR_ON     0x8019EAD0u /* int: the texture override of the node is in force */
#define VV_TEXOVR_ID     0x8019EACCu /* int: texture override id */
#define VV_ANG_X         0x8019EC20u /* float[3]: viewer rotation (pitch, yaw, roll) */
#define VV_ANG_ROLL      0x8019EC28u
#define VV_POS           0x8019EC30u /* float[3]: viewer position */
#define VV_AMBIENT       0x8019ECC8u /* float: ambient light level of the animation / frame viewers */
#define VV_DEFAULT_POS   0x8022CD40u /* float[3]: default position of the animation and frame viewers (set at set-up) */
#define VV_MODEL_DEFAULT_POS 0x8012C04Cu /* float[3]: constant table with the default position of the model viewer */
#define VV_CLEAR_TABLE   0x8012BFE0u /* 12-byte rows: clear colour (3 words) of each background */
#define VV_PAD_STATE     0x8021D790u /* u32 pad words (held at +0, new at +4): the viewers read 0x100 = exit */

#define FN_VV_STEP_INT    0x80067430u /* DebugStepInt(use_b, player, value, min, limit) */
#define FN_VV_STEP_FLOAT  0x8006751Cu /* DebugStepFloat(use_b, player, value, step, min, max) */
#define FN_VV_RESET       0x80067694u /* DebugViewersReset() */
#define FN_VV_MODEL_VIEW_79D0 0x800679D0u /* DebugModelViewer_helper_79d0(list) */
#define FN_VV_MB_SET_OBJECT 0x800A263Cu
#define FN_VV_MB_LIGHT_ADD 0x800A5C08u
#define FN_VV_MB_CLEAR_COLOR 0x800A6160u
#define FN_VV_MB_AMBIENT  0x800A61C4u
#define FN_VV_MB_RESET    0x800A63ACu
#define FN_VV_MB_FIND_OBJECT 0x800A67B8u
#define FN_VV_MB_NEW_NODE 0x800A6BC0u
#define FN_VV_NODE_TEXOVR 0x800AC53Cu
#define FN_VV_NODE_SET_FLAGS 0x800AC748u
#define FN_VV_NODE_CLEAR_FLAGS 0x800AC7F8u
#define FN_VV_SVC_STATE   0x800C3F58u /* game_services_800c3f58(mask): debug display (de)selection, returns the previous state */
#define FN_VV_SVC_TEXT    0x800C3F74u /* game_services_800c3f74(column, line, format, ...): one debug text line */
#define FN_VV_SVC_ROW     0x800C4098u /* game_services_800c4098(selection, column, line, text): one list row */
#define FN_VV_MAT_FROM_ANGLES 0x800C77F0u /* MatFromAngles2(matrix, angles) */
#define FN_VV_SPRINTF     0x8011BA20u
#define FN_VV_STRLEN      0x8011C110u

#define VV_PI          0x40490FDBu /* 3.1415927f */
#define VV_TWO_PI      0x40C90FDBu
#define VV_NEG_PI      0xC0490FDBu

#endif
