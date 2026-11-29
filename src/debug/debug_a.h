/* Debug modules viewers (0x80067B70..0x8006A7E0), game_debug (0x80079F44..0x80080B70) and mb_debug
 * (0x800AE304..0x800B3110).  These are compiled into the release game: the text queue flush, the HUD/overlay
 * update and the item checks are part of normal play; the model, texture and animation viewers and the renderer
 * debug pages are reached only through the developer menu (see the READMEs of docs/symbols/evidence/dc_viewers,
 * dc_game_debug and dc_mb_debug).  Names of functions follow docs/symbols/master_symbols.csv unless a better one
 * is listed in the folder's proposed_master_symbols.csv. */
#ifndef GDL_DEBUG_A_H
#define GDL_DEBUG_A_H
#include <stdint.h>
#include "gdl_guest.h"

#define DBG_U32(a) GVAR(uint32_t, (a))
#define DBG_I32(a) GVAR(int32_t, (a))
#define DBG_F32(a) GVAR(float, (a))

/* ---- engine globals used by the mb_debug text and model helpers ---- */
#define G_DBG_FONTS         0x80204330u /* gaddr[]: font records (+0 height, +4 glyph array of 0x28-byte blits, +8 glyph count) */
#define G_DBG_FONT_SPACE    0x80204380u /* int32[]: width of a space per font (used when the glyph has width 0) */
#define G_DBG_TEXT_POOL_SAVED  0x802053C4u /* int: G_MB_TEXT_POOL_USED of the last flush (restored by 0x800AE5AC) */
#define G_DBG_TEXT_COUNT_SAVED 0x8020875Cu /* int: G_MB_TEXT_COUNT of the last flush */
#define G_DBG_FLUSH_TICKS   0x8024B4A0u /* u32: CP0 Count ticks of the last text flush (the word after G_MB_STAT_BLIT_TICKS) */
#define G_DBG_MODEL_COUNT   0x8021D1E8u /* u32: models loaded */
#define G_DBG_MODEL_BASE    0x80247F30u /* gaddr[]: model data block per model */
#define G_DBG_MODEL_INFO    0x80244F30u /* 0x30-byte record per model; +0 table of part records, +4 their number */
#define G_DBG_MODEL_NAMES   0x80244F40u /* model name records, 48 bytes each */
#define G_DBG_MESH_FN7      0x80157E78u /* gaddr: type-7 mesh walker */
#define G_DBG_MESH_FN7_CLIP 0x80157E7Cu /* gaddr: type-7 clipping mesh walker */
#define G_DBG_MESH_CLIP_TRI 0x80157E80u /* gaddr: triangle clipper */
#define G_DBG_PACE_CHAR     0x80157434u /* int8: 'A' = assembly walkers, 'C' = C walkers (shown by the pace line) */
#define G_DBG_MESH_FLAG     0x801576A4u /* float: 1.0 with the C walkers, 0 with the assembly walkers */

#define FN_DBG_CP0_COUNT    0x80010FBCu /* ReadCp0Count() */

/* ---- mb_debug_text.c ---- */
void MBFlushText(void);                                  /* 0x800AE304 */
void MBTextQueueRestore(void);                           /* 0x800AE5AC */
int32_t MBTextWidth(const char *str);                    /* 0x800AE5E4 */
int32_t MBFontHeight(int32_t slot);                      /* 0x800AE69C */
uint32_t MBModelPartById(int32_t model, int32_t part);   /* 0x800AED64 */
void MBDebugUseCWalkers(void);                           /* 0x800B00AC */
void MBDebugUseAsmWalkers(void);                         /* 0x800B00FC */
void stub_mb_debug_800b0b8c(void);                       /* 0x800B0B8C */
void stub_mb_debug_800b0b94(void);                       /* 0x800B0B94 */
void stub_mb_debug_800b0b9c(void);                       /* 0x800B0B9C */
void stub_mb_debug_800b0ba4(void);                       /* 0x800B0BA4 */

/* ---- viewers_menu.c ---- */
void DebugTextureViewer_helper_8310(gaddr view, uint32_t high);   /* 0x80068310 */
void DebugAnimViewer_helper_8d48(gaddr list);                     /* 0x80068D48 */
void DebugAnimViewer_helper_8eb4(gaddr list);                     /* 0x80068EB4 */
void viewers_8006a05c(int32_t number);                            /* 0x8006A05C */
uint32_t viewers_8006a0d0(void);                                  /* 0x8006A0D0 */
void viewers_8006a18c(void);                                      /* 0x8006A18C */

/* ---- game_debug globals ---- */
#define G_GD_GAME_TIME      0x8021CF58u /* float: game time in seconds */
#define G_GD_GAME_STATE     0x8021CC00u /* u32: game state flags (0x4000 = ...) */
#define G_GD_OQ_NEXT        0x80201344u /* float[4]: +4 time until which the line is held, +8 its value, +12 */
#define G_GD_COMBO_BLOCK    0x8021D02Cu /* int[]: +4 = current combo block number */
#define G_GD_PLAYERS        0x8021E3F0u /* player records, 0x964 bytes each, four of them */
#define G_GD_PLAYER_SIZE    0x964u
#define G_GD_TRANSMITTER_COUNT 0x8021CDC8u /* int: transmitters in the level */
#define G_GD_TRANSMITTERS   0x80229480u /* transmitter records, 28 bytes each (s16 +0 id, s16 +2 flag) */
#define G_GD_LOCATOR_DEBUG  0x8021D034u /* int: transmitter id shown by the locator debug display */
#define G_GD_MILESTONE_COUNT 0x8021CDC4u /* int: milestone nodes */
#define G_GD_MILESTONES     0x80226C50u /* milestone records, 0x50 bytes each (+0 = scene node) */
#define G_GD_ATR_LOGO       0x80155638u /* gaddr: blit of the attract logo; +4.. int[4]: loops per logo option */
#define G_GD_ATR_LOOPS      0x80201710u /* int: attract loops played */
#define G_GD_MAIN_OPTIONS   0x8021CBC8u /* u32: main option word (the logo option is bits 0..1 of the half at +2) */
#define G_GD_SLOT_TABLE     0x80201428u /* 10 records of 10 bytes (5 s16, the key at +8) */
#define G_GD_PLAYER_MASK_A  0x80155578u /* char[13]: bit string of the players' word +0x7B8 */
#define G_GD_PLAYER_MASK_B  0x80155588u /* char[11]: bit string of the players' word +0x7BC */

#define FN_DBG_SERVICES_3F58 0x800C3F58u /* game_services_800c3f58(mask): debug display (de)selection */
#define FN_DBG_TEXT_LINE     0x800C41B8u /* DebugTextLine(column, line, format, ...) */
#define FN_DBG_NODE_SET_FLAGS 0x800AC748u /* MBNodeSetFlags(node, mask, recurse) */
#define FN_DBG_NODE_CLEAR_FLAGS 0x800AC7F8u /* MBNodeClearFlags(node, mask, recurse) */
#define FN_DBG_FREE_BLIT     0x800AD738u /* MBFreeBlit(blit) */
#define FN_DBG_CAMERA_TRACK_CLEAR 0x80056844u /* CameraTrackClear() */

/* ---- game_debug_misc.c ---- */
void game_debug_8007a184(float seconds, float value);    /* 0x8007A184 */
void game_debug_8007a6a8(int32_t slot);                  /* 0x8007A6A8 */
const char *game_debug_8007a6fc(void);                   /* 0x8007A6FC */
const char *game_debug_8007a774(void);                   /* 0x8007A774 */
int32_t game_debug_8007af54(int32_t id);                 /* 0x8007AF54 */
int32_t game_debug_8007daec(const uint16_t *words);      /* 0x8007DAEC */
void game_debug_8007afc0(void);                          /* 0x8007AFC0 */
void game_debug_8007db1c(void);                          /* 0x8007DB1C */
void game_debug_8007dbb0(int32_t column, int32_t *line, int32_t arg, const int16_t *values); /* 0x8007DBB0 */
int32_t game_debug_8007eef4(int32_t index);              /* 0x8007EEF4 */
int32_t game_debug_8007ef64(int32_t index);              /* 0x8007EF64 */
int32_t game_debug_8007ef80(int32_t index);              /* 0x8007EF80 */
int32_t game_debug_8007eff8(void);                       /* 0x8007EFF8 */
void PassportDebugList(void);                            /* 0x8007EBB4 */
void game_debug_8007f04c(int32_t flag);                  /* 0x8007F04C */
void game_debug_8007f2b8(void);                          /* 0x8007F2B8 */
int32_t game_debug_8007f314(int32_t player);             /* 0x8007F314 */
int32_t game_debug_8007f3c0(int32_t player);             /* 0x8007F3C0 */
int32_t game_debug_8007f424(int32_t player);             /* 0x8007F424 */
int32_t game_debug_8007f4c0(int32_t player);             /* 0x8007F4C0 */
void game_debug_8007f574(int32_t clear);                 /* 0x8007F574 */
int32_t game_debug_80080ac8(void);                       /* 0x80080AC8 */
void game_debug_80080b34(void);                          /* 0x80080B34 */

/* ---- game_debug_world.c ---- */
void game_debug_PshadeNshadeInten_9f44(void);            /* 0x80079F44 */
void WorldTimedEffectsUpdate(int32_t reset);             /* 0x8007A1C8 */
void game_debug_8007a598(int32_t full);                  /* 0x8007A598 */

/* ---- mb_debug_pad.c ---- */
void MBDebugPadPack(const uint32_t sw[31]);              /* 0x800AE6C8 */
void mb_debug_800b0144(void);                            /* 0x800B0144 */
void mb_debug_800ae8c0(void);                            /* 0x800AE8C0 */
void mb_debug_800b0498(void);                            /* 0x800B0498 */
int32_t mb_debug_800b1084(void);                         /* 0x800B1084 */
void mb_debug_800b12cc(void);                            /* 0x800B12CC */
int32_t mb_debug_800b131c(float *out_x, float *out_y, float *out_w, float x, float y, float z); /* 0x800B131C */

/* ---- game_debug_hud.c: the debug display / options overlay controller (HudAndOverlayUpdate) ---- */
#define G_HUD_SKIP        0x8021CF04u /* u32: nonzero = the overlay controller does nothing this frame */
#define G_HUD_FLAGS_A     0x8021CCE4u /* u32: bit 0 = the debug options display is requested */
#define G_HUD_FLAGS_B     0x8021CCF0u /* u32: bit 0 = a debug page is held open */
#define G_HUD_PAGE        0x8021D030u /* int: page of the debug display, 0..32 */
#define G_HUD_ACTIVE      0x8021D02Cu /* int: the options display is up */
#define G_HUD_ROWSEL      0x80201358u /* int: a row of the display is being edited */
#define G_HUD_EDIT        0x8020135Cu /* int: the edit pad is held */
#define G_HUD_CURSOR      0x80201384u /* int: current transmitter / item index of the display */
#define G_HUD_FLAG_D024   0x8021D024u
#define G_HUD_COUNT_1380  0x80201380u
#define G_HUD_FLAG_D034   0x8021D034u /* u32: bit set by the pad on the transmitter page (copied from game state bit 15) */
#define G_HUD_ITEM_139C   0x8020139Cu /* int: item message number shown */
#define G_HUD_SHIFT_13A4  0x802013A4u /* int: bit shift of the passport item pages */
#define G_HUD_SCROLL_13A8 0x802013A8u /* int: scroll offset of the message list (steps of 30) */
#define G_HUD_PAD         0x8021D6E0u /* u32[4]: debug controller words per player */
#define G_HUD_PAD_HELD    0x8021D790u /* u32: held buttons (0x600 = the two edit buttons) */
#define G_HUD_OPTS        0x8021D450u /* the options record (GameOptionsLoad / Save), 0x60 bytes of words */
#define G_HUD_OPT_LEVELS  0x8021D260u
#define G_HUD_MSG_NUMBER  0x8021D028u /* int: help message number of the message page */
#define G_HUD_MSG_LIMIT   0x8021D0C8u /* int: number of help messages */
#define G_HUD_TRANS_COUNT 0x8021CEF0u /* int: transmitters in use */
#define G_HUD_TRANS_RECS  0x80229480u /* transmitter records, 28 bytes: s16 id, s16 used, 6 floats */
#define G_HUD_ENTITY_COUNT 0x8021CDA0u /* int: entities */
#define G_HUD_ENTITY_LIST  0x8021CDA8u /* gaddr: entity records, 216 bytes each */
#define G_HUD_LIVE_POS    0x8022C290u /* block of live positions (the base register of the prologue); +0xF8.. and +0x7C.. are copied into a new transmitter record */
#define G_HUD_EDIT_PAIR   0x8021D6B0u /* float[3][4]: positions saved for the four players */
#define G_HUD_CHEAT_TIMER 0x8021CD20u /* int: set to 300 when a cheat bit changes */
#define G_HUD_ALT_STATE   0x8021CC08u /* int: game sub-state set by the camera / spawn pages */
#define FN_HUD_SERVICES_3F34 0x800C3F34u /* game_services_800c3f34(): debug display reset */
#define FN_HUD_EEPROM_WORD   0x800CAF68u /* eeprom_800caf68(index): EEPROM word */
#define FN_HUD_LEVELS_ADD    0x80021F00u /* PlayerLevelsAdd(index, levels) */
#define FN_HUD_LEVEL_PREV    0x8004F2B8u /* WorldLevelPrev(mask) */
#define FN_HUD_LEVEL_NEXT    0x8004F198u /* WorldLevelNext(mask) */
#define FN_HUD_WORLD_LOAD    0x8004EC34u /* WorldDataLoad(code) */
#define FN_HUD_FLOOR_ATTACH  0x80019B90u /* PlayerFloorAttach(player, offset) */
#define FN_HUD_TRANSPORT_SND 0x8004BC1Cu /* GameSound8004BC1C(pos) */
#define FN_HUD_ITEM_RELEASE  0x80041B0Cu /* ItemReleaseContents(item, tag) */
#define FN_HUD_ENEMY_DELETE  0x80027118u /* EnemyDelete(index) */
#define FN_HUD_ITEM_DAMAGE   0x80043058u /* ItemDamage(item, damage, element) */
#define FN_HUD_SHOW_TOGGLE   0x8004DAECu /* WorldShowToggle() */
#define FN_HUD_HELP_FORCE    0x8008AFC8u /* HelpMessageForce(msg) */
#define FN_HUD_DEMO_80092B0C 0x80092B0Cu /* demo_record_80092b0c(-1, index, &player+0x34) */
#define FN_HUD_ITEMS_ADD     0x80064470u /* PassportItemsAdd(player, bits) */
#define FN_HUD_ITEMS_REMOVE  0x800644CCu /* PassportItemsRemove(player, bits) */
#define FN_HUD_OPTIONS_LOAD  0x800122BCu /* GameOptionsLoad() */
#define FN_HUD_OPTIONS_SAVE  0x80012490u /* GameOptionsSave() */
#define FN_HUD_OPTIONS_RESET 0x80012228u /* GameOptionsReset() */
#define FN_HUD_OPTIONS_SCREEN 0x8007A7ECu /* the debug options screen */

void HudAndOverlayUpdate(void);                          /* 0x8007F608 */
void game_debug_8007a7ec(void);                          /* 0x8007A7EC */
void game_debug_8007dc48(void);                          /* 0x8007DC48 */
void mb_debug_800afbec(void);                            /* 0x800AFBEC */
void mb_debug_800b0684(void);                            /* 0x800B0684 */
void mb_debug_800b14a0(int32_t mode);                    /* 0x800B14A0 */
void mb_debug_800b0bbc(gaddr points, gaddr obj);         /* 0x800B0BBC */
void mb_debug_800aee34(int32_t row);                     /* 0x800AEE34 */
void mb_debug_800b1828(int32_t index);                   /* 0x800B1828 */
void mb_debug_800b26d8(int32_t *finished, int32_t *zero, int32_t unused, int32_t quick); /* 0x800B26D8 */


/* ---- game_debug_itemcheck.c / game_debug_itemwalk.c: the item statistics (counter tables at 0x80201400 .. 0x80201710) ---- */
int32_t game_debug_8007b488(gaddr rec);                  /* 0x8007B488 */
void game_debug_8007c7f8(void);                          /* 0x8007C7F8 */
void game_debug_bump(uint32_t base, int32_t from);       /* count an item for the player counts from .. 3 in the halfword table at base */
void game_debug_unknown(void);                           /* an item that no counter takes (0x802014F0) */
void game_debug_flags_5(uint32_t flags, int32_t from);
void game_debug_flags_6(uint32_t flags, int32_t from);
void game_debug_flags_9(uint32_t flags, int32_t from);
void game_debug_powerup(int32_t sub, int32_t val, uint32_t flags, int second, int32_t from);
int32_t game_debug_ai_row(int32_t ai);
int32_t game_debug_type_row(int32_t kind);

#endif
