/* Module "item_effects" (0x800408C0 .. 0x8004444C, link order): what happens
 * when something meets a level item: traces of a segment against the items
 * (cylinder, box and mesh shapes), the player's pick-up and touch handlers
 * (gold, food, potions, power-ups, keys, triggers, chests), damage to items
 * (breakables, generators, barrels), the release of a chest's contents, the
 * aim assist toward items, a debug label, the per-frame item update, and at
 * the end of the range the positional sound-emitter slots of the sound code.
 *
 * Item and ItemDef are the structures of game/items.h, the class views of
 * Item.u those of game/enemy_update.h, the player record that of
 * game/player.h.  Offsets used here that those headers do not name yet are
 * given below with the evidence ([C] used by verified code of this module,
 * [I] only stored or copied). */
#ifndef GDL_ITEM_EFFECTS_H
#define GDL_ITEM_EFFECTS_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"
#include "game/items.h"
#include "game/enemy_update.h"

/* ---- item definition (ItemDef, items.h) as this module reads it ----
 * +08 s16 shape of the hit volume: 0 none, 1 cylinder (radius size_x, half height size_z), 2 sphere-ish
 *     (2D distance then distance with height), 3 box (half extents +14 / +18 along the item axes), 4 mesh
 *     (the item node's collision triangles, ItemTraceMesh) [C]
 * +14, +18 float box half extents [C]; +3C u32 pick-up flags (power-up bits; 0x30 knock back) [C]
 * +40 s16 amount / damage / key number [C] */
#define DEF_SHAPE(d) (*(int16_t *)((uint8_t *)(d) + 0x08))
#define DEF_BOX_A(d) (*(float *)((uint8_t *)(d) + 0x14))
#define DEF_BOX_B(d) (*(float *)((uint8_t *)(d) + 0x18))
#define DEF_FLAGS3C(d) (*(uint32_t *)((uint8_t *)(d) + 0x3C))
#define DEF_AMOUNT(d) (*(int16_t *)((uint8_t *)(d) + 0x40))

/* ---- item words of this module (Item, items.h) ----
 * +A8 s16 first collision triangle of a mesh item, +AA s16 their count [C]
 * +B3 s8 player who released a chest's content (-1 nobody, -2 a barrel) [C]
 * +C4..+D7 Item.u: containers (classes 1, 2) keep the definition index of the content at +C4 (s16, -1 none),
 *     the amount at +C8 (int), flags at +C4 as u32 for power-ups, the holder node at +CC, the content /
 *     container item at +D0, the key number at +D4 (s16) [C] */
#define IT_TRI_BASE(it) (*(int16_t *)((uint8_t *)(it) + 0xA8))
#define IT_TRI_COUNT(it) (*(int16_t *)((uint8_t *)(it) + 0xAA))
#define IT_OWNER(it) (*(int8_t *)((uint8_t *)(it) + 0xB3))
#define IT_CONTENT(it) (*(int16_t *)((uint8_t *)(it) + 0xC4))
#define IT_FLAGS_C4(it) (*(uint32_t *)((uint8_t *)(it) + 0xC4))
#define IT_AMOUNT(it) (*(int32_t *)((uint8_t *)(it) + 0xC8))
#define IT_HOLDER(it) (*(gaddr *)((uint8_t *)(it) + 0xCC))
#define IT_LINK(it) (*(gaddr *)((uint8_t *)(it) + 0xD0))
#define IT_SIZE_D0(it) (*(float *)((uint8_t *)(it) + 0xD0))
#define IT_KEY(it) (*(int16_t *)((uint8_t *)(it) + 0xD4))

/* ---- player record words (Player, player.h) not named there yet ---- */
#define PL_GOLD_PICKUPS 0x1D4u /* int32 [C] gold pick-ups */
#define PL_KEYS_GOT 0x1D8u     /* int32 [C] keys collected */
#define PL_POTIONS_GOT 0x1DCu  /* int32 [C] potions collected */
#define PL_KEYS 0x774u         /* int32 [C] keys carried (PlayerUseKey) */
#define PL_POTION_COUNT 0x778u /* int32 [C] potions carried */
#define PL_POTIONS 0x77Cu      /* u32[] [C] potions carried (flag word of each) */
#define PL_RUNES 0x7B8u        /* u32 [C] runestones held (bit per stone) */
#define PL_EXIT_TAKEN 0x7C4u   /* int32 [C] 1 once the exit item is taken */
#define PL_PREV_POS 0x80Cu     /* float[3] [C] position of the previous frame */
#define PL_HELD 0x838u         /* gaddr [C] Player.held: item stood on */
#define PL_TOUCH 0x83Cu        /* gaddr [C] chest / container the player touches */
#define PL_FLOOR 0x850u        /* gaddr [C] Player.target: floor object the player stands on */
#define PL_TRAP_TIME 0x874u    /* float [C] game time before which traps do not hurt again */
#define PL_HEALTH 0x758u       /* float [C] Player.health */
#define PL_FOOD_8BC 0x8BCu     /* float [C] lowered by the food eaten (+0x8B4 Player.pace_8b4 raised) */
#define PL_FLASH 0x8F6u        /* int16 [C] pick-up flash (1 good, 3 bad) */

/* ---- globals ---- */
#define G_COLL_STAMP 0x8022C044u      /* int32 [C]: trace stamp counter (G_LEVEL_HEADER + 0x54), 1..255 */
#define G_KEYS_FREE 0x8021D464u       /* int32 [C]: non-zero: doors open without keys */
#define G_POTIONS_MAX 0x8021CE88u     /* int32 [C]: potions a player can carry */
#define G_KEYS_MAX 0x8021CE94u        /* int32 [C]: keys a player can carry */
#define G_SOUND_PLAYERS 0x8021CC14u   /* int32 [C]: triggers announce themselves from 2 players on */
#define G_ITEM_ICON_TIMER 0x8021CD20u      /* int32 [C]: set to 300 when a runestone is taken */
#define G_ITEM_TEX_OVERRIDE 0x8022C074u /* u32 [C]: texture override for damaged decorations (G_LEVEL_HEADER + 0x84) */
#define G_SOUND_STATE 0x8021CDDCu     /* gaddr [C]: sound bank state (+0x10 banks, stride 0x2C, s16 base at +0x26; +0x14 sounds, stride 0x1C, float length at +0x14) */
#define G_SOUND_SLOTS 0x8018E540u     /* SoundSlot[12] (stride 0x20) */
#define G_VBL_COUNT 0x8021CC94u       /* u32 [C]: vertical blank counter */
#define G_TEXT_BUF 0x8015C490u        /* char[]: G_ITEM_PATH, the sprintf buffer of the debug label */
#define G_TRAP_NAME_LV3 0x8012903Cu   /* "FLAMEH" */

/* a sound slot (0x8018E540, stride 0x20, 12 slots; 0..5 fixed, 6..11 allocated) */
#define SS_SOUND 0x00u  /* int32 [C] sound index (-1 free) */
#define SS_SOUND2 0x04u /* int32 [C] copy */
#define SS_ID 0x08u     /* int32 [C] sound id (bank << 16 | number) */
#define SS_START 0x0Cu  /* u32 [C] G_VBL_COUNT at the start */
#define SS_ARG 0x10u    /* int32 [C] */
#define SS_VOLUME 0x14u /* int32 [C] 0x7F after reset */
#define SS_ARG2 0x18u   /* int32 [C] */
#define SS_END 0x1Cu    /* int32 [C] vblank of the end (-1 none) */

/* strings (rodata) */
#define STR_CHICKEN 0x80128FC8u   /* "CHICKEN" */
#define STR_PINEAPPLE 0x80128FD0u /* "PINEAPPLE" */
#define STR_APPLE 0x80128FDCu     /* "APPLE" */
#define STR_BANANA 0x80128FE4u    /* "BANANA" */
#define STR_BAREXP0 0x80129118u   /* "BAREXP0" */
#define STR_BARPOI0 0x80129120u   /* "BARPOI0" */
#define STR_LABEL_FMT1 0x801292CCu /* "%s:%s:%d(%d)" */
#define STR_LABEL_ROT 0x801292DCu  /* "ROT:", then "BRID:", "DOOR:", "ELEV:", "LIFT:", "TRIG:" every 8 bytes */
#define STR_LABEL_FMT2 0x8012930Cu /* "%s:%s(%d)" */
#define STR_LABEL_FMT3 0x80129318u /* "%s(%d)" */
#define G_TYPE_NAMES 0x80129164u   /* gaddr[]: item class names ("RANDOM", "POWERUP", ...), by class */
#define G_POWERUP_NAMES 0x80129220u /* gaddr[]: power-up subtype names ("RANDOM", "GOLD", "KEY", ...) */
#define STR_COL_OBJECT_IDX 0x80128E88u /* "COL_OBJECT Item: idx < 0" */
#define G_POTION_NAMES 0x80154074u     /* gaddr[4]: "POT_RED", "POT_BLU", "POT_YEL", "POT_GRE" */

/* guest routines that are not decompiled */
#define FN_IE_MISSILE 0x8008B014u      /* int missiles_8008b014(int event, int player, const float *pos) */
#define FN_IE_SEGMENT_HITS 0x8008CD94u /* int missiles_8008cd94(pos, from, to, float *out, float r, float h, int) */
#define FN_IE_SOUND_BREAK 0x8004AAC4u  /* void game_sound_8004aac4(const float *pos): a breakable decoration */
#define FN_IE_ATREE_BUILD 0x8006D7A0u  /* gaddr AtreeBuild(set, gaddr atree, name, u32 flags) */
#define FN_IE_CREATURE_HIT 0x80027220u /* enemy_80027220(creature, float amount, -1, 0, pos, 0, 2) */
#define FN_IE_EFFECT_AT 0x80075050u    /* void collision_80075050(int kind, const float *pos) */
#define FN_IE_BLAST 0x80075248u        /* void collision_80075248(const float *pos, float radius, int kind) */
#define FN_IE_SPRINTF 0x8011BA20u      /* sprintf */
/* sound helpers (game_sound_*): positions are guest addresses */
#define FN_SND_PICKUP_OTHER 0x80049180u /* (owner, player): a pick-up released by another player */
#define FN_SND_GOLD 0x8004B69Cu        /* (player, amount) */
#define FN_SND_KEY 0x8004B8A4u         /* (player) */
#define FN_SND_POTION 0x8004B64Cu      /* (player); also called from modules outside this one */
#define FN_SND_FOOD 0x80048FECu        /* (player, kind 0..3) */
#define FN_SND_BAD_FOOD 0x800490CCu    /* (player); also the burn sound of PlayerDamage */
#define FN_SND_POWERUP 0x8004B76Cu     /* (player, subtype, flags) */
#define FN_SND_RUNESTONE 0x8004B830u   /* (player) */
#define FN_SND_RUNES 0x800489E0u       /* (runestones held by the players in play) */
#define FN_SND_CHEST 0x8004B624u       /* (pos) */
#define FN_SND_DOOR 0x8004B5D4u        /* (pos, subtype) */
#define FN_SND_TRAP 0x80049AE8u        /* (pos, kind) */
#define FN_SND_DECOR31 0x8004AB58u     /* (pos) */
#define FN_SND_TRANSFORM 0x80047C0Cu   /* (pos); also called by enemy_80027220 */
#define FN_SND_BARREL 0x8004A9CCu      /* (pos) */
#define FN_SND_GEN_DEAD 0x8004BD38u    /* (pos) */
#define FN_SND_GEN_HIT 0x8004BD8Cu     /* (pos) */
#define FN_SND_DECOR2A 0x8004BC60u     /* (pos, strength) */
#define FN_SND_BAREXP 0x8004AA54u      /* (pos) */
#define FN_SND_BARPOI 0x8004AA10u      /* (pos) */
#define FN_SND_DECOR_HIT 0x80049C9Cu   /* (pos) */

/* functions */
float ItemTraceMesh(gaddr item, const float *from, const float *to, float radius, float *hit, float *normal); /* 0x800408C0 */
int32_t ItemLineBlocker(const float *from, const float *to, const float *target, float radius, int32_t first); /* 0x80040AAC */
float ItemTraceDist(gaddr item, const float *from, const float *to, float *hit, float radius);      /* 0x80040D38 */
gaddr ItemTraceNearest(const float *from, const float *to, float *hit, float radius, int32_t first); /* 0x800416B8 */
int32_t GeneratorIsSpecial(gaddr item);                                                              /* 0x800417C0 */
int32_t ItemIsHittable(gaddr item, int32_t attacker);                                                /* 0x80041848 */
gaddr ItemTraceNearestHittable(const float *from, const float *to, float *hit, float radius, int32_t first, int32_t attacker); /* 0x8004197C */
int32_t ItemPotionIndex(gaddr item);                                                                 /* 0x80041AA0 */
void ItemReleaseContents(gaddr item, gaddr tag);                                                    /* 0x80041B0C */
void PlayerCollectItem(gaddr player, gaddr item);                                                    /* 0x80041D70 */
int32_t PlayerTouchItem(gaddr player, gaddr item);                                                   /* 0x800426BC */
int32_t CreatureTouchItem(int32_t creature, gaddr item);                                             /* 0x80042CEC */
int32_t CreatureBlockingItem(int32_t creature, const float *from, const float *to, int32_t refresh); /* 0x80042EB4 */
float ItemDamage(gaddr item, float damage, uint32_t element);                                        /* 0x80043058 */
int32_t PlayerUseKey(gaddr player);                                                                  /* 0x80043648 */
void ItemsUpdate(void);                                                                              /* 0x80043674 */
int32_t PlayerHeldPost(gaddr player);                                                                /* 0x80043730 */
gaddr PlayerTransporter(gaddr player);                                                               /* 0x800437C0 */
float ItemAimAssist(const float *pos, const float *dir, float angle, float range, float *out_dir, gaddr *out_item); /* 0x8004382C */
float ItemNearestOnScreen(const float *pos, gaddr *out_item, float radius);                          /* 0x80043BAC */
void ItemDefDescribe(gaddr def, int32_t *type, int32_t *subtype, int32_t *amount, uint32_t *flags, gaddr *name); /* 0x80043CDC */
void ItemDebugLabel(const float *pos);                                                               /* 0x80043EF8 */
void SoundSlotsReset(void);                                                                          /* 0x80044218 */
int32_t SoundIndex(int32_t id);                                                                      /* 0x8004426C */
void SoundSlotStart(int32_t slot, int32_t id, int32_t arg, int32_t volume, int32_t arg2);            /* 0x800442A4 */

#endif
