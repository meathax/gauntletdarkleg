/* Module "select_screens" (0x80021FE0 .. 0x8002394C, link order): the HUD
 * panel of each player in its different states (playing, joining, entering
 * initials or a code, in the shop) and the other select-screen panels.
 *
 * Proven by the verified code of this module: [C]; inferred: [I].
 * The player record (Player, G_PLAYERS) comes from game/player.h. */
#ifndef GDL_UI_SELECT_SCREENS_H
#define GDL_UI_SELECT_SCREENS_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- HUD blit rows (gaddr per player; pickups_hud.h G_HUD_BLITS_A..E) ---- */
#define SS_HUD_A 0x8021E000u           /* gaddr[4][7] [C]: 0 frame, 1 bottom, 2 name / initials / code, 3.. */
#define SS_HUD_B 0x80220990u           /* gaddr[4][12] [C]: rune icons (bit k of record +0x7B8) */
#define SS_HUD_C 0x8021E370u           /* gaddr[4][8] [C]: item icons */
#define SS_HUD_E 0x8015B488u           /* gaddr[11][4] [C]: rows 5, 6, 7 the three bar blits, row 10 the quest icon */
#define SS_HUD_E_ROW(row, player) (SS_HUD_E + (uint32_t)(row) * 16u + (uint32_t)(player) * 4u)
#define SS_PLAYER_FILES 0x80220AB0u    /* player file records, stride 0x3C: +0x0C the model of the player's textures */
#define SS_SHOP_MODEL 0x8021D090u      /* int32 [C]: model of the shop textures */
#define SS_COLOUR_NAMES 0x80152E0Cu    /* gaddr[4] [C]: "YELO" "BLUE" "RED" "GREEN" */
#define SS_COLOUR_NAMES_SHORT 0x80152E1Cu /* gaddr[4] [C]: "YEL" "BLU" "RED" "GREN" */
#define SS_CLASS_CODES 0x801270E8u     /* char[16][4] [C]: "WAR" "VAL" ... per character (hiscore.h G_HS_CLASS_CODES) */
#define SS_POPUP_X 0x80152ED0u         /* uint16[4] [C]: pop-up column x per player (pickups_hud.h G_POPUP_COLUMN_X) */
#define SS_LOWRES 0x8021CC7Cu          /* int32 [C]: G_LOWRES */
#define SS_GAME_STATE 0x8021CC00u      /* int32 [C]: G_GAME_STATE (bit 0x8000 attract) */
#define SS_PLAYERS_IN_GAME 0x8021CC44u /* uint32 [C]: G_PLAYERS_IN_GAME */
#define SS_REC_PANEL 0x93Cu            /* int32 at record +0x93C [C]: panel code last set */
#define STR_SS_S3_W 0x80127198u        /* "S3_W%s" */
#define STR_SS_S4_W 0x80127720u        /* "S4_W%s" */
#define STR_SS_S4_INITIALS 0x80127728u /* "S4_INITIALS" */
#define STR_SS_S4_CODE 0x80127734u     /* "S4_CODE" */
#define STR_SS_S4_SHOP 0x8012773Cu     /* "S4_SHOP_%s" */
#define STR_SS_NAME 0x80127748u        /* "%s_NAME" */
#define STR_SS_RUNE_STONE 0x80127750u  /* "BK_RUNE_STONE_02" */
#define STR_SS_BTMBK 0x80127764u       /* "BTMBK_%s" */
#define STR_SS_QUEST_ICON 0x80127770u  /* "QUEST_ICON" */
#define FN_SS_SPRINTF 0x8011BA20u      /* sprintf */
#define SS_GAUGE_TEXTURES 0x80153348u  /* gaddr[4] [C]: "TRBO_GRADNT_GREEN", "..._YELO", "..._RED", "TRBO_FULL" */
#define SS_FIELDS_THIS_FRAME 0x8021CC98u /* int32 [C]: G_FIELDS_THIS_FRAME */
#define SS_HUD_D 0x80220A70u           /* gaddr[4][4] [C]: statistic icons (pickups_hud.h G_HUD_BLITS_D) */
#define SS_HUD_TEXT_COLOURS 0x80152EB0u /* uint32[4] [C]: HUD text colour per player */
#define SS_HUD_NUMBER_X 0x80152ED8u    /* uint16[4] [C]: x of the player number (drawn negated) */
#define SS_HUD_VISIBLE 0x80152DE8u     /* int32 [C]: non-zero: no HUD numbers (G_HUD_VISIBLE) */
#define SS_FRAME_COUNT 0x8021CC18u     /* int32 [C]: G_FRAME_COUNT */
#define SS_COMBO_BLOCK 0x8021D02Cu     /* int32 [C]: G_COMBO_BLOCK */
#define SS_HUD_MODE 0x8021D030u        /* int32 [C]: 7 with SS_COMBO_BLOCK: the gold line shows SS_HUD_OPTION's value */
#define SS_HUD_OPTION 0x8021D47Cu      /* int32 [C]: G_OPT_D47C; 1 record +0x764, 2 experience */
#define SS_STAT_ICON_NAMES 0x80153338u /* gaddr[4] [C]: "STRNGTH" "SPEED" "ARMOR" "MAGIC" */
#define STR_SS_PCT_0F 0x801277B0u      /* "%.0f" */
#define STR_SS_S4_ICON 0x801277B8u     /* "S4_%s%02d" */
#define STR_SS_PCT_D 0x80127214u       /* "%d" */

/* ---- functions ---- */
void HudPanelSet(int32_t player, int32_t code); /* 0x80021FE0 (master name select_screens_BkRuneStone_1fe0) */
void HudNumbersDraw(int32_t player);            /* 0x8002281C */
void TurboGaugeUpdate(int32_t player);          /* 0x80022D34 */
/* ---- KeyIcon (0x80023178) ---- */
#define SS_LEVEL_NEXT 0x80154628u      /* gaddr [C]: level record chosen by WorldLevelNextSet (world.h G_LEVEL_NEXT) */
#define SS_LEVEL_INFO_PTR 0x80154624u  /* gaddr [C]: current level record (+0x10, +0x14: strings) */
#define SS_INTRO 0x8021CEA4u           /* int32 [C]: level intro fade on */
#define SS_LEVEL_DEFAULT 0x8021D16Cu   /* int32 [C]: level record +0x34, < 0: none */
#define SS_BLINK_LIMIT 0x8021CC14u     /* int32 [C]: the waiting text blinks only when >= 2 */
#define SS_POTION_ICONS 0x80153358u    /* gaddr[] [C]: "POTION_ICON_RED" ... texture names by potion kind */
#define STR_SS_PCT_S_PCT_S 0x80127848u /* "%s %s" */
#define STR_SS_TEXTSCROLL 0x80127850u  /* "TEXTSCROLL" */
#define STR_SS_KEY_ICON 0x8012785Cu    /* "KEY_ICON" */
#define FN_SS_TEXT_PRINTF 0x8004C1C4u  /* TextPrintf(x, y, font, colour, fmt, ...) */
#define FN_SS_TEXT_PRINTF_SCALED 0x8004C250u /* TextPrintfScaled(x, y, font, colour, scale, fmt, ...) */
#define FN_SS_TEXT_STRING_WIDTH 0x8004C2E8u /* TextStringWidth(text, font, scale) */
#define FN_SS_DRAW_STRING_TEXT 0x8004C710u /* DrawStringText(x, y, font, colour, msg, line, ...) */
#define FN_SS_PLAYER_UNLOAD 0x8001E5D8u /* PlayerUnload(player) */
#define FN_SS_HUD_PANEL_SET 0x80021FE0u /* HudPanelSet(player, code): a model stands in for it in the harness */
#define FN_SS_HUD_FREE_BARS 0x800242FCu /* HudFreePlayerBars(player) */
#define FN_SS_ADD_BLIT_BY_NAME 0x800ADA2Cu /* MBAddBlitByName(name, x, y) */
#define FN_SS_FREE_BLIT 0x800AD738u    /* MBFreeBlit(blit) */
#define FN_SS_PLAYERS_ANY_ALIVE 0x8001F5D4u /* PlayersAnyAlive() */
#define FN_SS_PLAYERS_WAITING_COMMON 0x8001FB18u /* PlayersWaitingCommon() */
#define FN_SS_TURBO_GAUGE 0x80022D34u  /* TurboGaugeUpdate(player) */
void KeyIcon(int32_t player);                   /* 0x80023178 */

#endif
