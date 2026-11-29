/* Module "pickups_hud" (0x80019B5C .. 0x8001A6C4, link order): the pick-up
 * pop-ups of the HUD (a coloured player icon and a label such as GOLD or KEY
 * that slide up from the bottom of the screen, wait and slide away), the HUD
 * visibility switch, the player number print of the HUD, the four player
 * statistics (adding with limits, scaling to game values), the player's ten
 * inventory slots and a few player helpers.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_GAME_PICKUPS_HUD_H
#define GDL_GAME_PICKUPS_HUD_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- pick-up pop-up: 24 slots at G_PICKUP_POPUPS, stride 0x20 ---- */
typedef struct PickupPopup {
    int32_t state;   /* +00 [C] PICKUP_POPUP_* */
    int32_t player;  /* +04 [C] 0..3: icon colour and screen column */
    int32_t type;    /* +08 [C] PICKUP_TYPE_* (1..9) */
    int32_t amount;  /* +0C [C] food: negative = poisoned */
    int32_t timer;   /* +10 [C] fields left to show (state HOLD) */
    gaddr icon;      /* +14 [C] MBBlit: "S3_W<colour>" */
    gaddr extra;     /* +18 [C] MBBlit moved and freed with the others; this module never creates it */
    gaddr label;     /* +1C [C] MBBlit: GOLD, KEY, FOOD, ... */
} PickupPopup;
GDL_OFFSET(PickupPopup, timer, 0x10); GDL_OFFSET(PickupPopup, icon, 0x14); GDL_OFFSET(PickupPopup, label, 0x1C);
GDL_SIZE(PickupPopup, 0x20);

#define PICKUP_POPUP_COUNT 24
#define PICKUP_POPUP_FREE (-1)   /* [C] free the blits, then idle */
#define PICKUP_POPUP_IDLE 0      /* [C] slot unused */
#define PICKUP_POPUP_CREATE 1    /* [C] create the blits */
#define PICKUP_POPUP_RISE 2      /* [C] slide up until the label is at line 320 */
#define PICKUP_POPUP_HOLD 3      /* [C] wait 90 fields */
#define PICKUP_POPUP_SINK 4      /* [C] slide down until the label is at line 384 */

#define PICKUP_TYPE_GOLD 1
#define PICKUP_TYPE_KEY 2
#define PICKUP_TYPE_FOOD 3
#define PICKUP_TYPE_MAGIC 4
#define PICKUP_TYPE_SPECIAL_FIRST 5 /* 5..9: SPECIALS */
#define PICKUP_TYPE_LAST 9

/* ---- globals ---- */
#define G_PICKUP_POPUPS 0x8021E070u    /* PickupPopup[24] */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32: video fields of this logic frame (2 or 3); the pop-ups read it as u16 too */
#define G_POPUP_COLUMN_X 0x80152ED0u   /* uint16[4]: pop-up x of each player (+8) */
#define G_HUD_NUMBER_X 0x80152ED8u     /* uint16[4]: x of the player number (drawn right-aligned: x is negated) */
#define G_PLAYER_COLOUR_NAMES 0x80152E0Cu /* gaddr[8]: "YELO" "BLUE" "RED" "GREEN" "YEL" "BLU" "RED" "GREN" */
#define G_STAT_SCALE_RANGES 0x80152EE0u /* float[4][2]: value at stat 0 and at stat 1000 */
#define G_HUD_VISIBLE 0x80152DE8u      /* int32: last argument of HudSetVisible */
#define G_PLAYER_DATA 0x80226C30u      /* gaddr[4]: character data loaded for each player (PlayerDataLoad), indexed by record +0x00 (the player number); also in game/player.h */
/* HUD blits whose transparency HudSetVisible sets (gaddr MBBlit; 0 = none) */
#define G_HUD_BLITS_A 0x8021E000u      /* gaddr[4][7] */
#define G_HUD_BLITS_B 0x80220990u      /* gaddr[4][12] */
#define G_HUD_BLITS_C 0x8021E370u      /* gaddr[4][8] (right after the pop-up table) */
#define G_HUD_BLITS_D 0x80220A70u      /* gaddr[4][4] */
#define G_HUD_BLITS_E 0x8015B488u      /* gaddr[11][4] (rows 0..7, 9 and 10; row 8 is not touched) */
#define G_HUD_BLITS_F 0x8021CE78u      /* gaddr[2] */
/* the "TOTAL" registration of HudRegisterTotal */
#define G_TOTAL_VALUE 0x8021D8E0u      /* [I] */
#define G_TOTAL_AREA 0x8021D7B0u       /* [I] */

/* ---- player record fields used here (record G_PLAYERS 0x8021E3F0, stride 0x964) ---- */
#define PLR_NUMBER 0x000u      /* int32 [C]: the player number 0..3 (index into G_PLAYER_DATA); the character is at +0x08 (agent dc_player) */
#define PLR_NODE 0x00Cu        /* [C] floor-attachment context passed to world_8004e644 */
#define PLR_PSYS_B 0x624u      /* gaddr [C] particle systems handed to mb_psys_800be368 */
#define PLR_PSYS_A 0x628u
#define PLR_PSYS_C 0x62Cu
#define PLR_FLOOR_A 0x7C8u     /* [C] third argument of world_8004e608 */
#define PLR_FLOOR_B 0x7D4u     /* [C] second argument of world_8004e608 */
#define PLR_FLAGS_8FE 0x8FEu   /* uint16 [C]: bit 0x20 = no floor attachment */
#define PLR_STATS 0x0D4u       /* float[4] [C]: +0xD4, +0xD8, +0xDC, +0xE0 */
#define PLR_SLOT_FC 0x0FCu     /* int32 [C] cleared with the slots */
#define PLR_SLOTS 0x108u       /* PlayerSlot[10] [C] */
#define PLR_SLOT_1A8 0x1A8u    /* int32 [C] cleared with the slots */
/* per-character data: minimum and maximum of each statistic */
#define CHR_STAT_D4_MIN 0x24u
#define CHR_STAT_D4_MAX 0x28u
#define CHR_STAT_E0_MIN 0x2Cu
#define CHR_STAT_E0_MAX 0x30u
#define CHR_STAT_D8_MIN 0x34u
#define CHR_STAT_D8_MAX 0x38u
#define CHR_STAT_DC_MIN 0x3Cu
#define CHR_STAT_DC_MAX 0x40u

/* ---- inventory slot of a player record (+0x108, 10 of them) ---- */
typedef struct PlayerSlot {
    float amount;   /* +00 [C] 0 = empty (a float: lwc1/c.lt.s in PlayerPowerAdd/PlayerPowerUse; PlayerPower in game/player.h) */
    int32_t kind;   /* +04 [C] 9: a kind that PlayerSlotsDropKind9 removes */
    int32_t value;  /* +08 [I] */
    uint32_t flags; /* +0C [C] 0x8: removed by PlayerSlotsDropKind9 */
} PlayerSlot;
GDL_SIZE(PlayerSlot, 0x10);
#define PLAYER_SLOT_COUNT 10

/* ---- strings ---- */
#define STR_TOTAL 0x801526C8u      /* "TOTAL          " */
#define STR_S3_W_FMT 0x80127198u   /* "S3_W%s" */
#define STR_KEY 0x801271A0u        /* "KEY" */
#define STR_FOOD 0x801271A4u       /* "FOOD" */
#define STR_POISN_FOOD 0x801271ACu /* "POISN_FOOD" */
#define STR_MAGIC 0x801271B8u      /* "MAGIC" */
#define STR_GOLD 0x801271C0u       /* "GOLD" */
#define STR_SPECIALS 0x801271C8u   /* "SPECIALS" */
#define STR_PCT_D 0x80127214u      /* "%d" */

/* ---- original routines called through the bridge ---- */
#define FN_DEBUG_REGISTER 0x800C4B10u /* stub_game_services_800c4b10(value, name, area, size): empty routine */
#define FN_FLOOR_OFFSET 0x8004E608u   /* void world_8004e608(gaddr ctx, gaddr b, gaddr a) */
#define FN_PSYS_STACK 0x800BE368u     /* gaddr mb_psys_800be368(gaddr psys, int remove) */
#define FN_SPRINTF_PH 0x8011BA20u     /* int sprintf(char *, const char *, ...) */

void HudRegisterTotal(void);                               /* 0x80019B5C */
void PlayerFloorAttach(gaddr player, int32_t offset);      /* 0x80019B90 */
void PlayerPsysPushFirst(gaddr player);                    /* 0x80019BF0 */
void PlayerPsysRemoveAll(gaddr player);                    /* 0x80019C34 */
void PickupPopupsReset(void);                              /* 0x80019C90 */
void PickupPopupAdd(int32_t player, uint32_t type, int32_t amount); /* 0x80019D28 */
void PickupPopupsClearPlayer(int32_t player);              /* 0x80019D88 */
int32_t PickupPopupBusy(int32_t player);                   /* 0x80019E24 (no callers) */
void PickupPopupsUpdate(void);                             /* 0x80019E64 */
void HudDrawPlayerNumber(int32_t player, int32_t value);   /* 0x8001A1D8 */
void HudSetVisible(int32_t visible);                       /* 0x8001A234 */
void PlayerStatAddD4(gaddr player, int32_t delta);         /* 0x8001A448 */
void PlayerStatAddD8(gaddr player, int32_t delta);         /* 0x8001A494 */
void PlayerStatAddDC(gaddr player, int32_t delta);         /* 0x8001A4E0 */
void PlayerStatAddE0(gaddr player, int32_t delta);         /* 0x8001A52C */
float StatScale0(float stat);                              /* 0x8001A578 */
float StatScale1(float stat);                              /* 0x8001A5A4 */
float StatScale2(float stat);                              /* 0x8001A5D0 */
float StatScale3(float stat);                              /* 0x8001A5FC */
void PlayerSlotsClear(gaddr player);                       /* 0x8001A628 */
void PlayerSlotsDropKind9(gaddr player);                   /* 0x8001A688 */

#endif
