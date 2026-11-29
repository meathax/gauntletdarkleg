/* Module "character_select" (0x80082B50 .. 0x8008A000, link order): the
 * character select screen, the join / continue bookkeeping of the players
 * that it shares with the game, the level table of the realm map, and the
 * between-level shop with its tally panels (gold, experience, kills, level).
 *
 * The shop panel of each player is a column of blits (CS_SHOP_BLITS, one row
 * of 0xB8 bytes per player) made from the table CS_SHOP_TABLE: entries 0..7
 * are the frame, entries 8.. come in pairs (item, highlighted item), and the
 * price of pair k is CS_SHOP_PRICES[k].  The tally counts gold, experience
 * and kills up towards the player's totals (CS_TALLY_* per player) and draws
 * them with bars of 0x180 pixels.
 *
 * Proven by the verified code of this module: [C]; inferred: [I].
 * The player record (Player, G_PLAYERS) comes from game/player.h. */
#ifndef GDL_UI_CHARACTER_SELECT_H
#define GDL_UI_CHARACTER_SELECT_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- one entry of the realm level table CS_LEVELS, 0x24 bytes ---- */
typedef struct CsLevel {
    int32_t id;          /* +00 [C] level number (-1 for the entry without a level) */
    int32_t x04;         /* +04 [I] */
    float angle;         /* +08 [I] position on the realm map */
    int32_t realm;       /* +0C [I] 0..3 */
    int32_t info10;      /* +10 [C] returned by LevelInfoA */
    int32_t info14;      /* +14 [C] returned by LevelInfoB */
    int32_t x18;         /* +18 [I] */
    uint32_t need;       /* +1C [C] bits of a mask that make the level's bit count (LevelBitsFromMask) */
    uint32_t bit;        /* +20 [C] the level's bit (passport) */
} CsLevel;
GDL_OFFSET(CsLevel, info10, 0x10); GDL_OFFSET(CsLevel, need, 0x1C); GDL_OFFSET(CsLevel, bit, 0x20);
GDL_SIZE(CsLevel, 0x24);
#define CS_LEVEL_COUNT 13     /* entries searched by level number */
#define CS_LEVEL_MASKED 9     /* entries LevelBitsFromMask looks at */

/* ---- one entry of the shop blit table CS_SHOP_TABLE, 12 bytes ---- */
typedef struct CsShopBlit {
    gaddr name;          /* +00 [I] blit name ("SHP_GOLD", ...) */
    int32_t y;           /* +04 [C] height of an item above the list top (ShopScroll); -1 ends the table */
    int32_t x;           /* +08 [C] -1 ends the table (the end tests read this word) */
} CsShopBlit;
GDL_SIZE(CsShopBlit, 0x0C);
#define CS_SHOP_FRAME 8       /* entries before the first item */

/* ---- data (initialised) ---- */
#define CS_LEVELS 0x80155850u        /* CsLevel[] [C] */
#define CS_SHOP_TABLE 0x80155B04u    /* CsShopBlit[] [C], terminated by y == -1 */
#define CS_TALLY_X_LEFT 0x80155D08u  /* int32[4] [C]: x of the tally labels per player */
#define CS_TALLY_X_LEVEL 0x80155D18u /* int32[4] [C]: minus the x of the "LEVEL %d" line */
#define CS_TALLY_X_RIGHT 0x80155D28u /* int32[4] [C]: right edge of the tally numbers */
#define CS_SHOP_PRICES 0x80155D48u   /* int32[] [C]: gold price of item pair k; [1] is the cheapest that counts for a save */
#define STR_CS_D 0x8013099Cu         /* "%d" */
#define STR_CS_GOLD 0x80130A0Cu      /* "GOLD" */
#define STR_CS_KILLS 0x80130A14u     /* "KILLS" */
#define STR_CS_EXP 0x80130A1Cu       /* "EXP" */
#define STR_CS_LEVEL 0x80130A20u     /* "LEVEL %d" */

/* ---- bss ---- */
#define CS_SLOT_CUR 0x80201864u      /* int32 [C]: slot being handled, -1 none (CsNextSlot) */
#define CS_SLOTS 0x80201888u         /* int32[4] [C]: negative = slot to skip */
#define CS_BOUGHT 0x802018D8u        /* int32[4] [C]: health purchases waiting per player */
#define CS_BUY_TIMER 0x802018E8u     /* int32[4] [C]: fields before the next purchase is accepted */
#define CS_TALLY_GOLD_MAX 0x802018F8u   /* int32 [C]: largest gold count of the bars */
#define CS_TALLY_KILLS_MAX 0x802018FCu /* int32 [C]: largest kill count */
#define CS_TALLY_EXP_MAX 0x80201900u /* int32 [C]: largest experience count */
#define CS_SHOP_AFFORD 0x80201948u   /* int32[4] [C]: shop items the player can afford */
#define CS_TALLY_GOLD 0x80201958u    /* int32[4] [C]: gold counted so far */
#define CS_TALLY_KILLS 0x80201968u /* int32[4] [C]: kills counted so far */
#define CS_TALLY_EXP 0x80201978u /* int32[4] [C]: experience counted so far */
#define CS_TALLY_LEVEL_TIME 0x80201988u /* int32[4] [C]: fields the level line is still hidden */
#define CS_TALLY_RATE 0x80201998u    /* int32[4] [C]: count added per frame */
#define CS_TALLY_SCALE 0x802019A8u   /* float [C]: text scale of the tally (missiles.h G_TALLY_SCALE) */
#define CS_SHOP_MOVING 0x80201938u   /* int32[4] [C]: 1 while ShopScroll moves the list */
#define CS_SHOP_ANNOUNCED 0x80201904u /* int32 [C]: the "shop closes" sound has been played */
#define CS_SHOP_SHUT 0x8021D094u     /* int32 [C]: fields of the "shop closes" message (missiles.h G_TALLY_D094) */
#define CS_PAUSE_B 0x8021D0C4u       /* int32 [C]: second pause flag (player.h G_HELP_PAUSE) */
#define CS_COMBO_BLOCK 0x8021D02Cu   /* int32 [C]: holds the shop count-down like the pause (G_COMBO_BLOCK) */
#define CS_TRANSITION_BLIT 0x8021CC50u /* gaddr [C]: "TRANSITION_SCREEN" blit (attract.h G_TRANSITION_BLIT) */
#define CS_SHOP_STAT_A 0x8021CE94u   /* int32 [C]: limit of record +0x774 for shop item 1 [I] */
#define CS_SHOP_STAT_B 0x8021CE88u   /* int32 [C]: limit of record +0x778 for shop item 3 [I] */
#define CS_PLAYER_DATA 0x80226C30u   /* gaddr[4] [C]: character data per player (player.h G_PLAYER_DATA): stat maxima at +0x28.. */
#define STR_CS_TRANSITION 0x80130988u /* "TRANSITION_SCREEN" */
#define CS_SHOP_MOVING 0x80201938u   /* int32[4] [C]: 1 while ShopScroll moves the list */
#define CS_SHOP_ANNOUNCED 0x80201904u /* int32 [C]: the "shop closes" sound has been played */
#define CS_SHOP_SHUT 0x8021D094u     /* int32 [C]: fields of the "shop closes" message (missiles.h G_TALLY_D094) */
#define CS_PAUSE_B 0x8021D0C4u       /* int32 [C]: second pause flag (player.h G_HELP_PAUSE) */
#define CS_COMBO_BLOCK 0x8021D02Cu   /* int32 [C]: holds the shop count-down like the pause (G_COMBO_BLOCK) */
#define CS_TRANSITION_BLIT 0x8021CC50u /* gaddr [C]: "TRANSITION_SCREEN" blit (attract.h G_TRANSITION_BLIT) */
#define CS_SHOP_STAT_A 0x8021CE94u   /* int32 [C]: limit of record +0x774 for shop item 1 [I] */
#define CS_SHOP_STAT_B 0x8021CE88u   /* int32 [C]: limit of record +0x778 for shop item 3 [I] */
#define CS_PLAYER_DATA 0x80226C30u   /* gaddr[4] [C]: character data per player (player.h G_PLAYER_DATA); stat maxima at +0x28..+0x40 */
#define CS_TEXT_LANGUAGE 0x8021CBFCu /* int32 [C]: 1 = the language with the shop price lines (attract.h G_TEXT_LANGUAGE) */
#define STR_CS_TRANSITION 0x80130988u /* "TRANSITION_SCREEN" */
#define CS_BLITS_13 0x80234180u      /* gaddr[13] [C]: cleared by CsClearBlits */
#define CS_SHOP_PANEL_BLITS 0x802341D0u /* gaddr[4] [C]: price label blit of each player's panel (missiles.h TALLY_PANELS) */
#define CS_SHOP_BLITS_E0 0x802341E0u /* gaddr[4] [C]: freed by ShopFree */
#define CS_SHOP_OUT 0x802341F0u      /* per player, stride 0xB8: int32[17] at +4 [C]: item k+1 not for sale (ShopItemsUnavailable) */
#define CS_SHOP_FLASH 0x80234810u    /* per player, stride 0xB8: int32[] [C]: fields the item still flashes */
#define CS_SHOP_GOLD_SHOWN 0x802347C0u /* int32[4] [C]: gold bar length shown (moves towards CS_TALLY_GOLD_BAR) */
#define CS_SHOP_EXTRA_BLITS 0x802347E0u /* gaddr[4][3] [C]: freed by ShopFree */
#define CS_SHOP_PANEL_BLITS 0x802341D0u /* gaddr[4] [C]: price label blit of each panel (missiles.h TALLY_PANELS) */
#define CS_SHOP_BLITS_E0 0x802341E0u /* gaddr[4] [C]: freed by ShopFree */
#define CS_SHOP_OUT 0x802341F0u      /* int32 per item j at +0xB8 * player + 4 * j [C]: item j not for sale (ShopItemsUnavailable, j 1..17) */
#define CS_SHOP_FLASH 0x80234810u    /* int32 per item j at +0xB8 * player + 4 * j [C]: fields the item still flashes */
#define CS_SHOP_GOLD_SHOWN 0x802347C0u /* int32[4] [C]: gold bar length shown (moves towards CS_TALLY_GOLD_BAR) */
#define CS_SHOP_EXTRA_BLITS 0x802347E0u /* gaddr[4][3] [C]: freed by ShopFree */
#define CS_TALLY_KILLS_BAR 0x802344D0u /* int32[4] [C]: bar length of the kills panel */
#define CS_SHOP_BLITS 0x802344E0u    /* gaddr[0x2E] per player, stride 0xB8 [C]: blits of the shop panel */
#define CS_SHOP_BLITS_STRIDE 0xB8u
#define CS_TALLY_GOLD_BAR 0x80234AF0u  /* int32[4] [C]: bar length of the gold panel */
#define CS_TALLY_EXP_BAR 0x80234B00u /* int32[4] [C]: bar length of the experience panel */

/* existing names used here (game/player.h has them with the same values) */
#define CS_SELECT_MINUTES 0x8021D050u  /* int32 [C]: count-down of the character select, minutes */
#define CS_SELECT_SECONDS 0x8021D054u  /* int32 [C]: and seconds */
#define CS_SHOP_MINUTES 0x8021D08Cu    /* int32 [C]: count-down of the shop, minutes (missiles.h G_TALLY_DONE_B) */
#define CS_SHOP_SECONDS 0x8021D088u    /* int32 [C]: and seconds (missiles.h G_TALLY_DONE_A) */
#define CS_PORTS_OFF 0x8021CCA0u       /* uint32 [C]: bit n set: player n's purchases are not counted (G_PORT_MAP_CCA0) */
#define CS_FRAME_COUNT 0x8021CC18u     /* int32 [C]: frames of GameStateUpdate (G_FRAME_COUNT) */
#define CS_PLAYERS_WAITING 0x8021CC20u /* uint32 [C]: bit n: player n is shown "please wait" */

/* ---- guest routines without a C version ---- */
#define FN_CS_JOIN_SOUND_NEW 0x8004846Cu  /* void game_sound_8004846c(player): a new player joins */
#define FN_CS_SHOP_CLOSE_SOUND 0x8004B3C0u /* void game_sound_8004b3c0(void): the shop closes */
#define FN_CS_SHOP_CLOSE_SOUND 0x8004B3C0u /* void game_sound_8004b3c0(void): the shop closes */
#define FN_CS_JOIN_SOUND_BACK 0x800484A0u /* void game_sound_800484a0(player): a player with experience joins */

/* ---- functions ---- */
void CsSelectTimerReset(void);                 /* 0x80083374 */
int32_t CsChoiceState(int32_t choice);         /* 0x80083390 */
int32_t PlayerSharedExitDest(int32_t player);  /* 0x80083860 */
void PlayerJoinStart(int32_t player);          /* 0x80083FE0 */
uint32_t LevelBitsFromMask(uint32_t mask);     /* 0x80084478 */
uint32_t LevelBit(int32_t level);              /* 0x800844B4 */
int32_t LevelInfoA(int32_t level);             /* 0x800844EC */
int32_t LevelInfoB(int32_t level);             /* 0x80084524 */
void CsClearBlits(void);                       /* 0x8008455C */
int32_t CsNextSlot(void);                      /* 0x800862C8 */
void HealthBuyReset(void);                     /* 0x800879B8 */
void HealthBuyTick(void);                      /* 0x800879F0 */
int32_t HealthBuyTake(int32_t player);         /* 0x80087AC8 */
int32_t CsSelectActive(void);                  /* 0x80087D28 */
int32_t ShopAnyoneCanBuy(int32_t player);      /* 0x80087D44 */
void ShopGoldBarSlide(int32_t player);         /* 0x80087DEC */
void ShopPriceLabel(int32_t player);           /* 0x80087F48 */
int32_t ShopScroll(int32_t player, int32_t scroll, int32_t immediate); /* 0x80088204 */
void ShopFlash(int32_t player);                /* 0x800884B4 */
void ShopItemsUnavailable(int32_t player);     /* 0x80088594 (code to 0x80088768) */
void ShopGoldBarSlide(int32_t player);         /* 0x80087DEC */
void ShopPriceLabel(int32_t player);           /* 0x80087F48 */
int32_t ShopScroll(int32_t player, int32_t scroll, int32_t immediate); /* 0x80088204 */
void ShopFlash(int32_t player);                /* 0x800884B4 */
void ShopItemsUnavailable(int32_t player);     /* 0x80088594 (code to 0x80088768) */
void ShopTimerReset(void);                     /* 0x80088768 */
void ShopCountAffordable(int32_t player);      /* 0x80088784 */
void ShopPanelShow(gaddr record);              /* 0x80089818 */
void ShopFree(void);                           /* 0x80088F84 */
void ShopCountdown(int32_t shown);             /* 0x800890F0 */
void ShopFree(void);                           /* 0x80088F84 */
void ShopCountdown(int32_t shown);             /* 0x800890F0 */
void TallyGoldBar(int32_t player);             /* 0x800898D0 */
void TallyKillsBar(int32_t player);              /* 0x80089978 */
void TallyExpBar(int32_t player);            /* 0x80089A20 */
int32_t TallyGoldStep(gaddr record);           /* 0x80089AC8 */
int32_t TallyKillsStep(gaddr record);            /* 0x80089B6C */
int32_t TallyExpStep(gaddr record);          /* 0x80089C20 */
void TallyGoldDraw(gaddr record);              /* 0x80089CC4 */
void TallyKillsDraw(gaddr record);               /* 0x80089DC0 */
void TallyExpDraw(gaddr record);             /* 0x80089EA8 */
void TallyLevelDraw(gaddr record);             /* 0x80089F90 */
int32_t TallyLevelStep(gaddr record);          /* 0x80089FF4 */

/* ---- round 2: realm map, level advance, select screens ---- */
#define CS_REC_RUNES 0x7B8u            /* uint32 at record +0x7B8 [C]: rune bits of the player (3 per realm) */
#define CS_MAP_LEVEL 0x8021D064u       /* int32 [C]: realm map: index of the selected level in CS_LEVELS */
#define CS_MAP_YAW 0x8021D068u         /* float [C]: map camera yaw of the selected level */
#define CS_MAP_BLIT_OPEN 0x8021D060u   /* gaddr [C]: map marker blit, shown (+4 = 0) when the level is open */
#define CS_MAP_BLIT_DONE 0x8021D07Cu   /* gaddr [C]: map marker blit, shown when only the passport bit is held */
#define CS_CAM_YAW 0x80237DDCu         /* float [C]: game camera yaw (boss_camera.h G_BCAM_YAW) */
#define CS_GAME_TIME_MS 0x8021CF60u    /* uint32 [C]: game time in ms (G_GAME_TIME_MS) */
#define CS_ITEM_ICON_TIMER 0x8021CD20u /* int32 [C]: fields of item icons (G_ITEM_ICON_TIMER) */
#define CS_RUNES_HELD 0x80201840u      /* uint32 [C]: rune bits of the players on the map */
#define CS_PASSPORTS_HELD 0x8020183Cu  /* uint32 [C]: passport bits of the players on the map */
#define CS_MAP_OBJSET 0x80201830u      /* int32 [C]: object set of the map models (MBOX_FindObject) */
#define CS_RUNE_NODES 0x802017C0u      /* gaddr[12] [C]: rune stone nodes, realm * 3 + stone */
#define CS_LEVEL_NODES 0x802017F0u     /* gaddr[8] [C]: level nodes, hidden (flag 1) without the passport bit */
#define STR_CS_RUNE_REALMS 0x801303A0u /* "CMDFLINP": letters of the realms (first four used) */
#define STR_CS_RUNE_OFF 0x801303F8u    /* "RUNE_OFF%c%d" */
#define STR_CS_RUNE_ON 0x80130408u     /* "RUNE_ON%c%d" */
#define FN_CS_PASSPORT_BITS 0x8006453Cu /* uint32 passport_8006453c(Player *): passport bits of a player */
#define FN_CS_SPRINTF 0x8011BA20u      /* sprintf */

#define CS_PANEL_X 0x80155840u         /* int32[4] [C]: x of each player's panel column (attract.h G_ATR_BORDER_X) */
#define CS_PLAYER_LETTERS 0x801301F8u  /* gaddr[4] [C]: texture letter of each player ("a".."d" strings) */
#define CS_CHARACTER_NAMES 0x80130218u /* gaddr[8] [C]: texture name of each character (record +0x08) */
#define CS_CLASS_NAMES 0x80130298u     /* gaddr[8] [C]: attribute panel name per record +0x04 */
#define CS_CLASS_PANELS 0x801302D8u    /* gaddr[8] [C]: select-screen panel name per record +0x04 */
#define STR_CS_FACE 0x80130314u        /* "%s_face_%s" */
#define STR_CS_ATTS 0x80130320u        /* "%s_atts_%s" */
#define STR_CS_HEALTH 0x8013032Cu      /* "S4_health_%s" */
#define STR_CS_S1_CHAR 0x8013033Cu     /* "S1_%s_%s" */
#define STR_CS_S2_CHAR 0x80130348u     /* "S2_%s_%s" */
#define STR_CS_S1 0x80130354u          /* "S1_%s" */
#define STR_CS_S2 0x8013035Cu          /* "S2_%s" */
#define CS_HUD_BLITS 0x8021E000u       /* gaddr[4][7] [C]: HUD blits per player (pickups_hud.h G_HUD_BLITS_A); 3 face, 5 attributes, 6 health */
#define CS_BORDER_BLITS 0x80234140u    /* gaddr[4][4] [C]: select-screen border blits (attract.h G_BORDER_BLITS) */
#define CS_LOWRES 0x8021CC7Cu          /* int32 [C]: low-resolution display (G_LOWRES) */
#define CS_GAME_STATE 0x8021CC00u      /* int32 [C]: game state (G_GAME_STATE); 0x400A the select screen */

void PlayerPanelSetup(int32_t player);         /* 0x80082B50 */
#define CS_REC_CHOICE 0x7B4u           /* uint32 at record +0x7B4 [C]: passport flags; bit 1 help 0x2E shown, bits 4.. the character its statistics belong to */
#define CS_HUD_TEXT_COLOURS 0x80152EB0u /* uint32[4] [C]: HUD text colour per player (player.h G_HUD_TEXT_COLOURS) */
#define CS_HUD_NUMBER_X 0x80152ED8u    /* uint16[4] [C]: x of the player number (pickups_hud.h G_HUD_NUMBER_X) */
#define CS_SWITCHES_LATCHED 0x8021D790u /* uint32[4] [C]: switches latched this frame (input/moves.h G_PLAYER_SWITCHES_RAW) */
#define CS_SWITCHES_HELD 0x8021D6F0u   /* uint32[4] [C]: switches held (G_PLAYER_SWITCHES) */
#define CS_GAME_MODE 0x8021D494u       /* int32 [C]: G_GAME_MODE; 3 = test mode */
#define CS_PLAYER_FLAGS_D454 0x8021D454u /* uint32 [C]: bit 0: no panel blits on the select screen (G_PLAYER_FLAGS_D454) */
#define CS_SELECT_ARMED 0x8020179Cu    /* int32 [C]: non-zero: the select count-down stops when nobody is choosing */
#define CS_SELECT_FADE 0x8021D06Cu     /* int32 [C]: fade of the select screen (game_main.h G_D06C), clamped to 0 */
#define FN_CS_PASSPORT_KEEP 0x80065048u /* int passport_80065048(Player *): -1 when the record keeps its own statistics */
#define FN_CS_PASSPORT_LOAD 0x80064170u /* void passport_80064170(Player *, int reload): level, xp and statistics from the passport */
#define FN_CS_PASSPORT_LEVEL 0x80064590u /* int16 passport_80064590(Player *, int character): passport level of a character */

void CsPlayerStatsShow(int32_t player);        /* 0x80082FE4 */
int32_t CsJoinersUpdate(int32_t start);        /* 0x80084078 */
#define CS_WIZARD_ATREE 0x8022C150u    /* Atree slot of the wizard: +0 tree, +0x38 int16, +0x50 node, +0x54 matrix, +0x84, +0x88.. positions */
#define CS_WIZARD_NODE 0x8022C1A0u     /* gaddr [C]: node of the wizard (CS_WIZARD_ATREE + 0x50; boss_camera.h G_SELECT_ORIGIN) */
#define CS_CAM_EYE_X 0x80237D64u       /* float [C]: game camera eye x (boss_camera.h G_BCAM_EYE) */
#define CS_CAM_EYE_Z 0x80237D6Cu       /* float [C]: and z */
#define CS_CAM_YAW_V 0x80237DE0u       /* float [C]: G_BCAM_YAW_V */
#define CS_CAM_DIST 0x80237DE4u        /* float [C]: G_BCAM_DIST */
#define CS_CAM_PITCH 0x80237DF4u       /* float [C]: G_BCAM_PITCH */
#define CS_CAM_HEIGHT 0x80237D98u      /* float [C]: camera record +0x58 */
#define CS_VBL_AT_LAST_FRAME 0x8021CBF4u /* int32 [C]: G_VBL_AT_LAST_FRAME */
#define CS_FIELDS_THIS_FRAME 0x8021CC98u /* int32 [C]: G_FIELDS_THIS_FRAME */
#define CS_WORLD_ANIM_FILE 0x8022C06Cu /* gaddr [C]: animation file of the world (rt_movie.h G_RTM_WORLD_TREE) */
#define CS_EFFECT_ROOT 0x8021CF80u     /* gaddr [C]: G_EFFECT_ROOT */
#define CS_IDENTITY_MATRIX 0x80158D60u /* float[12] [C]: identity (G_MB_IDENTITY_MATRIX) */
#define CS_FLOOR_Y 0x8021CE60u         /* float [C]: G_FLOOR_DEFAULT_Y */
#define CS_LINEUP_YAW 0x80155AE0u      /* float [C]: -pi/2, heading of the line-up */
#define CS_LINEUP 0x80155A20u          /* float[4][4][3] [C]: positions of the line-up per player count and place */
#define CS_LINEUP_COUNT 0x80201858u    /* int32 [C]: players in the line-up */
#define CS_LEVELADV_FROM 0x80201868u   /* int32[4] [C]: level a player is shown with first */
#define CS_LEVELADV_TO 0x80201878u     /* int32[4] [C]: level a player advances to, -1 none */
#define CS_LEVELADV_DONE 0x802018B8u   /* int32[2] [C]: cleared by LevelAdvScreenInit */
#define CS_LEVELADV_WORLD 0x80201848u  /* int32 [C]: result of WorldLoadNamed of the screen */
#define CS_LEVELADV_TREE 0x8021D070u   /* gaddr [C]: the screen's world animation file */
#define CS_LEVELADV_FILES 0x80234000u  /* player file records [4], stride 0x3C: models of the new level */
#define STR_CS_WIZARD 0x80130458u      /* "WIZARD" */
#define STR_CS_LVLADV 0x80130460u      /* "lvladv" */
#define STR_CS_RETIRE 0x80130468u      /* "retire" */
#define STR_CS_TRANSITION_SCREEN 0x80130470u /* "TRANSITION_SCREEN" */
#define STR_CS_S3_MID 0x801303D8u      /* "S3_MID" */
#define STR_CS_S4_MID 0x80130390u      /* "S4_MID" */
#define FN_CS_MATRIX_FROM_DIR 0x80061134u /* frame_misc_80061134(const float dir[3], float m[12]): matrix looking along dir */
#define FN_CS_ATREE_BUILD 0x8006D7A0u  /* gaddr AtreeBuild(set, slot, 0, flags) */
#define FN_CS_SHOW_STATIC 0x80015AFCu  /* GameShowStaticScreen(-1, 1, -1) (a model stands in for it in the harness) */
#define FN_CS_CAMERA_INIT_ALL 0x800551C8u /* CameraInitAll(0) (modelled in the harness) */
#define FN_CS_WORLD_START 0x8004DBE8u  /* WorldStart(): called as guest code, its model stands in for it in the harness */
#define FN_CS_PLAYER_LOAD 0x8001D6E4u  /* PlayerLoad(index, record) */
#define FN_CS_PLAYER_MODELS_LOAD 0x8001D5B8u /* gaddr PlayerModelsLoad(index, record, -1, name) */
#define FN_CS_PLAYER_MODEL_LOAD 0x8001D3DCu  /* PlayerModelLoad(index, record, -1, name, files) */
#define FN_CS_RUNE_PANEL 0x80021FE0u   /* BkRuneStone(player, code): called as guest code (its model stands in for it) */

void WizardPlace(const float *pos);            /* 0x80085E18 */
void LineupPlace(gaddr rec, int32_t slot);     /* 0x80085FB4 */
void LevelAdvScreenInit(void);                 /* 0x8008645C */
void WizardCreate(const float *pos);           /* 0x80085F00 */
void LevelAdvWorldLoad(int32_t unused, int32_t retire); /* 0x80086064 */
void LevelAdvPlayersLoad(void);                /* 0x80086130 */
int32_t LevelAdvPlayerLoadOne(void);           /* 0x80086340 */
#define CS_LEVELADV_SPARE 0x8020185Cu  /* int32 [C]: cleared by LevelAdvScreenStart */
#define CS_LEVELADV_STEP 0x80201850u   /* int32 [C]: cleared by LevelAdvScreenStart */
#define CS_LEVELADV_ACTIVE 0x80201854u /* int32 [C]: set by LevelAdvScreenStart */
#define CS_LEVELADV_MSG 0x802018CCu    /* int32 [C]: message of the screen: 0x84, 0x85 or 0x86 (castle hub) */
#define CS_LEVELADV_MSG_KIND 0x802018D0u /* int32 [C]: 0 (0x84), 1 (0x85), 2 (0x86) */
#define CS_LEVELADV_END_TIME 0x8021D078u /* float [C]: game time + 2 s at the start of the screen */
#define CS_CHARACTER_SELECT 0x8021CC08u /* int32 [C]: G_CHARACTER_SELECT */
#define CS_END_COUNTDOWN 0x8021CBB0u   /* int32 [C]: G_END_COUNTDOWN */
#define CS_LEVEL_MODE 0x8021CE90u      /* int32 [C]: G_LEVEL_MODE (-1: cameras look at the origin) */
#define CS_WORLD_CODE 0x8021CE64u      /* int32 [C]: G_WORLD_CODE (8: the castle hub) */
#define CS_GAME_TIME 0x8021CF58u       /* float [C]: game time, seconds */
#define FN_CS_AUDIO_STREAM_B 0x800476BCu /* AudioStreamPlayB(part): the wizard tower music (bridged: its generator environment is the sound module's) */
#define FN_CS_DEBUG_TEXT_RESET 0x800C4998u /* game_services_800c4998(2, -1): debug text area */
int32_t LevelAdvScreenStart(void);             /* 0x8008748C */
#define FN_CS_AUDIO_STREAM_A 0x800475B0u /* AudioStreamPlayA(part): the promotion music (bridged) */
int32_t LevelAdvPromoteStart(void);            /* 0x8008657C */
#define CS_GAME_FLAGS 0x8021CCF0u      /* uint32 [C]: G_GAME_FLAGS; 4 one player, 8 no joining */
#define CS_PLAYERS_IN_GAME 0x8021CC44u /* uint32 [C]: G_PLAYERS_IN_GAME */
#define CS_LATCH_100 0x8021D710u       /* uint32[4] [C]: latched switch 0x100 (player.h G_PLAYER_D710) */
#define CS_CONTINUES 0x8021CBBCu       /* int32 [C]: continues taken (player.h G_CONTINUES) */
#define CS_CONTINUES_B 0x8021CBE4u     /* int32 [C]: second count (G_CONTINUES_B) */
#define CS_HEALTH_LOW_FIELDS 0x8021CC74u /* int32 [C]: G_HEALTH_LOW_FIELDS */
#define FN_CS_IOASIC_COIN_BIT 0x800D22A0u /* ioasic_800d22a0(bit) (IOASIC) */
#define FN_CS_IOASIC_CREDIT 0x800D1E90u /* int ioasic_800d1e90(0): take a credit, 0 = none */
#define FN_CS_NO_CREDIT_SOUND 0x8004B270u /* game_sound_8004b270() */
#define FN_CS_BOUGHT_SOUND 0x8004B29Cu /* game_sound_8004b29c(player) */
#define FN_CS_PASSPORT_NEW 0x8006542Cu /* passport_8006542c(player): fresh passport state of a joining player */

int32_t PlayerBuyIn(void);                     /* 0x80087AF4 */
#define CS_PAUSED 0x8021CBB4u          /* int32 [C]: G_PAUSED */
#define CS_SELECT_SOUNDED 0x80201788u  /* int32 [C]: the sound of message 0x9E has been played */
#define CS_TYPE2_DONE 0x8020178Cu      /* int32 [C]: message 0x9C (players in state 2) typed out */
#define CS_TYPE2_FIELDS 0x80201790u    /* int32 [C]: fields of typing of message 0x9C */
#define CS_TYPE3_DONE 0x80201794u      /* int32 [C]: message 0x9D (players in state 3) typed out */
#define CS_TYPE3_FIELDS 0x80201798u    /* int32 [C]: fields of typing of message 0x9D */
#define FN_CS_SELECT_SOUND 0x8004B338u /* game_sound_8004b338(): the select count-down message */

void CsCountdownUpdate(int32_t tick);          /* 0x800838F0 */
void MapLevelMarkers(void);                    /* 0x80084584 */
void MapLevelTitle(int32_t choosing);          /* 0x800847B0 */
void MapRunesUpdate(void);                     /* 0x80085154 */

/* ---- wave 1c: screen starts (src/ui/character_select_start.c) ---- */
#define FN_CS_SOUND_STOP_ALL 0x800465F0u  /* AudioStopAll() (a model stands in for it in the harness) */
#define FN_CS_AUDIO_PING 0x80044AB0u      /* AudioDcsPing() */
#define FN_CS_STREAM_CANCEL 0x80047378u   /* AudioStreamCancel() */
#define FN_CS_MUSIC_MODE 0x800474C8u      /* AudioMusicMode(mode) */
#define FN_CS_ANIM_FILE_LOAD 0x8004E708u  /* WorldAnimFileLoad(dir, out, texmod, model set) (a model stands in for it) */
#define FN_CS_PLAYER_START 0x8001E094u    /* PlayerStart(player, mode) */
#define FN_CS_HUD_HIDE 0x80024170u        /* HudHidePlayer(player) */
#define FN_CS_POWER_ADD 0x8001A6C4u       /* PlayerPowerAdd(rec, kind, time (bits in a2), flags, scale at sp+0x10) */
#define FN_CS_CAMERA_TRACK_ADD 0x80056888u /* CameraTrackAdd(&record node) */
#define FN_CS_PLAYER_DATA_LOAD 0x80038DD8u /* PlayerDataLoad(player, character, bind) */
#define FN_CS_PASSPORT_ENTRY 0x8006542Cu  /* PassportNameEntryStart(player) */
#define CS_PLAYER_NAME_A 0x80130398u      /* "EGG": player initials that earn the 0x400 power-up (record +0x208) */
#define CS_PLAYER_NAME_B 0x8013039Cu      /* "911": the code word in record +0x220 */
#define CS_REC_EXIT_DEST 0x768u           /* int32 at record +0x768: level exit destination */
#define CS_PORTRAIT_NAMES 0x80130218u     /* gaddr[8]: character texture names (CS_CHARACTER_NAMES) */
#define STR_CS_SELECT_ANIM 0x80130368u    /* "select": animation file of the select screen */
#define STR_CS_S1_MID_STAT 0x80130370u    /* "S1_MID_STAT" */
#define STR_CS_S2_MID_STAT 0x8013037Cu    /* "S2_MID_STAT" */
#define STR_CS_BK_MID 0x80130388u         /* "BK_MID" */
#define CS_DEMO_LEVEL 0x8021D120u         /* int32 [C]: G_DEMO_LEVEL, -1 on the select screen */
#define CS_LEVEL_SAVED 0x8021D04Cu        /* int32 [C]: G_LEVEL_D04C */
#define CS_PACE_SPEED 0x8021CCBCu         /* float [C]: G_PACE_SPEED */
#define CS_PACE_RATE 0x8021CCA4u          /* int32 [C]: G_PACE_RATE_CCA4 */
#define CS_PACE_HPS 0x8021CC54u           /* float [C]: G_PACE_HPS */
#define CS_ICON_TIMER CS_ITEM_ICON_TIMER
#define CS_EXIT_DEST_2 0x8021CBE8u        /* int32 [C]: G_EXIT_DEST_2 */
#define CS_CC24 0x8021CC24u               /* int32 [C]: G_CC24 (record index * 4 + player of the last start) */
#define CS_OPTIONS_CC64 0x8021CC64u       /* int32 [C]: G_PASSPORT_CC64, options bits 22-23 */
#define CS_CREATURE_COUNT 0x8021CD28u     /* int32 [C]: creatures of the level (G_CREATURE_COUNT) */
#define CS_CREATURES 0x80220BB0u          /* creature records, stride 0x368 (G_CREATURES) */
#define CS_EMITTERS_OFF 0x8021CEA4u       /* int32 [C]: G_GS_EMITTERS_OFF */
#define CS_ATTRACT_STAGE 0x8021CBC0u      /* int32 [C]: G_ATTRACT_STAGE */
#define CS_SWITCHES_RAW 0x8021D790u       /* uint32[4] [C]: latched switches (G_PLAYER_SWITCHES_RAW) */
#define CS_LATCHED_100 0x8021D710u        /* uint32[4] [C]: G_PLAYER_D710 */
int32_t CsScreenStart(int32_t resume);         /* 0x800833D4 */
int32_t PlayerEnter(int32_t player, int32_t mode); /* 0x80083CFC */

/* ---- wave 1c: realm map screen start (src/ui/character_select_map2.c) ---- */
#define FN_CS_NEW_OBJECT_NODE_BY_NAME 0x800A6BC0u /* MBNewObjectNodeByName(name, 0, parent, flags) */
#define FN_CS_NEW_OBJECT_NODE 0x800A26DCu /* MBNewObjectNode(id, 0, parent, flags) */
#define FN_CS_ADD_BLIT_BY_NAME 0x800ADA2Cu /* MBAddBlitByName(name, x, y) */
#define FN_CS_WORLD_RESET 0x8004DDD8u     /* WorldReset() */
#define FN_CS_WORLD_LOAD_NAMED 0x80050B14u /* WorldLoadNamed(name, 1, -1) */
#define FN_CS_WORLD_MARKERS 0x8004DD6Cu   /* WorldMarkersCreate(parent) */
#define FN_CS_WORLD_OBJ_FIND 0x8004D590u  /* WorldObjFind(name) */
#define FN_CS_SET_FOV 0x800AA938u         /* MBSetFov(float) */
#define FN_CS_MAT_FROM_ANGLES 0x800C77F0u /* MatFromAngles2(matrix, angles) */
#define FN_CS_MAP_LEVEL_TITLE 0x800847B0u /* MapLevelTitle(choosing) */
#define FN_CS_SOUND_B37C 0x8004B37Cu      /* game_sound_8004b37c() */
#define STR_CS_WORLDSEL 0x801303ACu       /* "worldsel" */
#define STR_CS_FIREWALL 0x801303B8u       /* "WSELNS_FIREWALL" */
#define STR_CS_LIGHTNING 0x801303C8u      /* "LIGHTNINGLIG#%d" */
#define STR_CS_TRAVELED 0x801303E0u       /* "TRAVELED" */
#define STR_CS_COMPLETE 0x801303ECu       /* "COMPLETE" */
#define STR_CS_LEVEL_NODE 0x80130414u     /* "RUNE_ONXS%c_KEY" */
#define CS_MAP_FIREWALL 0x80201838u       /* gaddr [C]: word +0x28 of the fire-wall object, 0 without it */
#define CS_MAP_D05C 0x8021D05Cu           /* int32 [C]: cleared at the map start */
#define CS_MAP_FOV 0x80155A00u            /* float [C]: field of view of the map (0.5236 = pi/6 ... as stored) */
#define CS_MAP_LIGHTNING 0x802017A0u      /* gaddr[4] [C]: lightning nodes */
#define CS_MAP_LIGHT_TIME 0x802017B0u     /* float [C]: game time + 2 s; +4 = 0 */
#define CS_MAP_ROOT 0x802017B8u           /* gaddr [C]: root node of the map models */
#define CS_MAP_SCALE 0x8020182Cu          /* float [C]: 0.8 */
#define CS_MAP_POS 0x80201820u            /* float[3] [C]: position of the root node (0, 0, 0) */
#define CS_MAP_ANGLES 0x80201810u         /* float[3] [C]: angles of the root node: 0, yaw + pi, yaw - pi / 2 (wrapped) */
#define CS_MAP_TIME 0x8021D074u           /* float [C]: game time + 2 s at the start of the map */
#define CS_CAM_PITCH_BLOCK 0x80237D40u    /* camera record: +0x58 height, +0x9C yaw, +0xA4 distance, +0xB4 pitch */
#define CS_MAP_CAM_A 0x802341C0u          /* float[3] [I]: 45, 7.5, -55 */
void MapScreenStart(void);                     /* 0x800849D0 */
#define FN_CS_WORLD_ANIMS_UPDATE 0x8004E220u /* WorldAnimsUpdate() */
#define FN_CS_MAP_RUNES_UPDATE 0x80085154u /* MapRunesUpdate() */
#define FN_CS_WORLD_DATA_LOAD 0x8004EC34u /* WorldDataLoad(level << 8) */
#define FN_CS_DEBUG_TEXT 0x800C4310u      /* game_services_800c4310(x, y, size, fmt, float at sp+0x10): debug text */
#define FN_CS_MAP_LEVEL_MARKERS 0x80084584u /* MapLevelMarkers() */
#define FN_CS_SOUND_B64C 0x8004B64Cu      /* game_sound_8004b64c(4) */
#define FN_CS_SOUND_8834 0x80048834u      /* game_sound_80048834(level number) */
#define STR_CS_PERCENT_D 0x80130364u      /* "%d" */
#define STR_CS_HANG 0x80130424u           /* "HANG: %.1f" */
#define CS_FRAME_TIME 0x8021CF5Cu         /* float [C]: seconds of the last frame */
#define CS_MAP_SAVED_DIST 0x80201844u     /* float [C]: camera distance saved when the map is left */
int32_t MapScreenUpdate(void);                 /* 0x800853A4 */

/* ---- wave 1c: screens between levels, per-frame update (src/ui/character_select_levels2.c) ---- */
#define FN_CS_ANIM_FILE_TICK 0x8006F010u  /* AnimFileTexAnimsTick() */
#define FN_CS_PLAYER_FILES_TICK 0x8001D2D8u /* PlayerFilesTexAnimsTick(player) */
#define FN_CS_TEXMOD_TICK 0x8006F5B8u     /* TexmodSpecialsTick() */
#define FN_CS_RUNE_REVEAL 0x80051F50u     /* RuneTextReveal(message, index, count, 16): characters of the text shown */
#define FN_CS_PASSPORT_COMMIT 0x80064A8Cu /* PassportPlayerCommit(rec, 0) */
#define FN_CS_WIZARD_PLACE 0x80085E18u    /* WizardPlace(pos) */
#define FN_CS_WIZARD_CREATE 0x80085F00u   /* WizardCreate(pos) */
#define FN_CS_LINEUP_PLACE 0x80085FB4u    /* LineupPlace(rec, slot) */
#define FN_CS_FLOOR_ATTACH 0x80019B90u    /* PlayerFloorAttach(rec, 0) */
#define CS_ANIM_TICK_FLAG 0x8021CD90u     /* int32 [I]: non-zero: the texture animations of the animation file tick */
#define CS_LEVELADV_REVEAL 0x802018C0u    /* int32 [C]: index of the text step being revealed, -1 after the last */
#define CS_LEVELADV_COUNT 0x802018C4u     /* int32 [C]: fields counted for the reveal */
#define CS_LEVELADV_WAIT 0x802018C8u      /* int32 [C]: fields waited between two reveal steps */
#define CS_WIZARD_POS 0x80155A14u         /* float[3] [C]: position of the wizard (7.5, 2, -5) */
int32_t LevelAdvUpdate(void);                  /* 0x800876AC */

/* ---- wave 1c: promotion screen update (src/ui/character_select_levels2.c) ---- */
#define FN_CS_EFFECTS_UPDATE 0x800724C4u  /* EffectsUpdate() */
#define FN_CS_PLAYER_UNLOAD 0x8001E5D8u   /* PlayerUnload(player) */
#define FN_CS_EFFECT_TABLE 0x800759D4u    /* EffectStartTable(0, player) */
#define FN_CS_EFFECT_PARENT 0x80074B48u   /* EffectSetParent(effect, node) */
#define FN_CS_HELP_SHOW 0x8008B014u       /* HelpMessageShow(0x65, player, position) */
#define FN_CS_LEVELADV_WORLD_LOAD 0x80086064u /* LevelAdvWorldLoad(slot, 1) */
#define FN_CS_LEVELADV_PLAYER_ONE 0x80086340u /* LevelAdvPlayerLoadOne() */
#define FN_CS_LEVELADV_SCREEN_INIT 0x8008645Cu /* LevelAdvScreenInit() */
#define FN_CS_FIND_TEXTURE 0x800A6CE8u    /* MBOX_FindTexture(name, 0, set, set, 1) */
#define FN_CS_TEXTURE_RECORD 0x800A56C8u  /* MBTextureRecord(texture) */
#define FN_CS_TEXTURE_RECORD_SET 0x800A574Cu /* MBTextureRecordSet(texture, record) */
#define FN_CS_HUD_VISIBLE 0x8001A234u     /* HudSetVisible(1) */
#define FN_CS_MAKE_CODE 0x8006194Cu       /* HiscoreMakeCode(buffer, record) */
#define FN_CS_BLIT_SET_TEXTURE 0x800ADA84u /* MBBlitSetTextureByName(blit, name) */
#define FN_CS_HISCORE_LOAD 0x800621ECu    /* HiscoreScreenLoad(1, 10.0f) */
#define FN_CS_LEGEND_ADD 0x80061F04u      /* HiscoreLegendAdd(slot) */
#define FN_CS_LEGEND_FIND 0x80062790u     /* HiscoreLegendFind(slot) */
#define FN_CS_HISCORE_UPDATE 0x80062FCCu  /* HiscoreScreenUpdate(0): 1 when the screen is done */
#define FN_CS_SPARK_PLUME 0x80075178u     /* EffectStartPlume(position, velocity, size, 6.0, 0x258 on the stack) */
#define STR_CS_BANNER_FMT 0x80130484u     /* "%s_BANNER" */
#define STR_CS_BANNER 0x80130490u         /* "BANNER" */
#define STR_CS_CONTEST 0x80130498u        /* "contest2" */
#define STR_CS_SWEEP_V 0x801304A4u        /* "sweepstakes_pgV%02d" */
#define STR_CS_SWEEP_PAGE 0x801304B8u     /* "sweepstakes_pg%d%02d" */
#define CS_CLASS_ABBR 0x801270E8u         /* char[4][4] [C]: "WAR", "VAL", ... three-letter names, 4 bytes each, by record +4 */
#define CS_SWEEP_XY 0x8015569Cu           /* int32[4][2] [C]: x, y of the four sweepstakes page blits */
#define CS_LEVELADV_CODE 0x802018A8u      /* char[16] [C]: the score code text of the slot's player */
#define CS_LEVELADV_BLITS 0x80201898u     /* gaddr[4] [C]: sweepstakes page blits */
#define CS_LEVELADV_PAGE 0x80201860u      /* int32 [C]: sweepstakes page shown */
#define CS_PROMO_TIME2 0x8021D058u        /* float [C]: time of the next skip by button 0x800 */
#define CS_LEVELADV_FADE 0x8021D020u      /* float [C]: fade value of the screen */
#define CS_SPARK_TIMES 0x802018B8u        /* float[2] [C]: next time of each spark source (shares CS_LEVELADV_DONE) */
#define CS_SPARK_POS 0x80155AE4u          /* float[2][3] [C]: positions of the spark sources */
#define CS_SPARK_ANGLES 0x80155AFCu       /* float[2] [C]: base angle of each source */
#define CS_SPARK_AXIS 0x80158D3Cu         /* float[3] [C]: the vector the sparks start along */
#define CS_BUTTONS_CCF4 0x8021CCF4u       /* uint32 [C]: bit 0x800: a skip button pressed */
int32_t LevelAdvPromoteUpdate(void);           /* 0x80086818 */
/* ---- wave 1c: shop menu update (src/ui/character_select_shop2.c) ---- */
#define FN_CS_SHOP_CLICK 0x80049D28u      /* game_sound_80049d28(player, direction): the selection click */
#define FN_CS_STAT_ADD_D4 0x8001A448u     /* statistic +0xD4 of the record raised (rec, 5) */
#define FN_CS_STAT_ADD_E0 0x8001A52Cu     /* statistic +0xE0 */
#define FN_CS_STAT_ADD_D8 0x8001A494u     /* statistic +0xD8 */
#define FN_CS_STAT_ADD_DC 0x8001A4E0u     /* statistic +0xDC */
#define FN_CS_SHOP_8001B554 0x8001B554u   /* game routine called with the record of a buyer (8001b554) */
#define FN_CS_SHOP_SCROLL 0x80088204u     /* ShopScroll(player, top, immediate) */
#define FN_CS_SHOP_FLASH_TICK 0x800884B4u /* ShopFlash(player) */
#define FN_CS_SHOP_ITEMS_UNAVAIL 0x80088594u /* ShopItemsUnavailable(player) */
#define FN_CS_SHOP_COUNT 0x80088784u      /* ShopCountAffordable(player) */
#define CS_SHOP_ROW 0x80201908u           /* int32[4] [C]: row of the selected item in the list (item - top) */
#define CS_SHOP_TOP 0x80201918u           /* int32[4] [C]: first item shown */
#define CS_SHOP_SCROLL 0x80201928u        /* int32[4] [C]: result of ShopScroll: non-zero while the list moves */
#define CS_SHOP_BUTTONS 0x8021D6E0u       /* uint32[4] [C]: buttons of each player in the shop: 8 down, 2 up, 0xE00 buy */
#define CS_SHOP_BOUGHT 0x802347D0u        /* int32[4] [C]: purchases of each player */
int32_t ShopPlayerUpdate(int32_t player);      /* 0x80088848 */
/* ---- wave 1c: shop start (src/ui/character_select_shop2.c) ---- */
#define FN_CS_PASSPORT_CLEAR 0x800643A0u  /* PassportItemsClear(rec) */
#define FN_CS_AUDIO_RESET 0x80044C44u     /* AudioResetModel(0) */
#define FN_CS_SHOP_MUSIC 0x800478A4u      /* SndShopMusic() */
#define FN_CS_FONT_EXTRA 0x8004BFE8u      /* FontLoadExtra(name, space width) */
#define FN_CS_PLAYER_JOINING 0x8001FFA8u  /* PlayerIsJoining(player) */
#define FN_CS_HUD_UPDATE_ALL 0x80023F04u  /* HudUpdatePlayers(-1) */
#define STR_CS_SHOP_LR 0x801309A0u        /* "shop_lr" */
#define STR_CS_SHOP 0x801309A8u           /* "shop" */
#define STR_CS_SHOP_ATT 0x801309B0u       /* "shop_att9" */
#define STR_CS_SHOP_S1 0x801309BCu        /* "S1_%s2" */
#define STR_CS_SHOP_S2 0x801309C4u        /* "S2_%s" */
#define STR_CS_SHOP_BORDER 0x801309CCu    /* "SHP_BORDER_BOT" */
#define STR_CS_BLACK 0x801309DCu          /* "BLACK" */
#define STR_CS_S1_MID_GHO 0x801309E4u     /* "S1_MID_GHO" */
#define STR_CS_S2_MID_GHO 0x801309F0u     /* "S2_MID_GHO" */
#define STR_CS_BK_MID2 0x801309FCu        /* "BK_MID" */
#define STR_CS_S4_MID2 0x80130A04u        /* "S4_MID" */
#define CS_SHOP_NAMES 0x80155D38u         /* gaddr[4] [C]: colour name of each player shop border ("YELO", "BLUE", ...) */
#define CS_SHOP_WORLD 0x8021D090u         /* gaddr [C]: the shop animation file (WorldAnimFileLoad result) */
#define CS_SHOP_BLOCKED 0x8021D084u       /* int32 [C]: 1 when the shop start found the character select running */
#define CS_SHOP_CC84 0x8021CC84u          /* int32 [I]: cleared at the shop start */
#define CS_LEVEL_STATE 0x8021D16Cu        /* int32 [C]: G_LEVEL_STATE (0x28: the shop level) */
void ShopStart(void);                          /* 0x8008926C */

#endif
