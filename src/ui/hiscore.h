/* Module "hiscore" (0x8006194C .. 0x80063640, link order): the two high-score
 * tables ("Heroes" and "Legends"), their file on the disk, the attract-mode
 * screens that show them, a few EEPROM counters of the table reset, the
 * big-endian byte packers of the passport (saved player) records, and the
 * checksum and copy helpers of those records.
 *
 * Tables: two arrays of 60 HiscoreEntry of 16 bytes (0x3C0 bytes each), read
 * from and written to the disk file /hstable/hstable_e.rom and
 * hstable_j.rom.  Entry 0 is a header ("H002" / "L002" + "000"); entries
 * 1..59 are the ranks, ordered best first; an entry whose first initial is
 * NUL ends the table.
 *   Heroes  (G_HS_HERO):   ordered by Garm kills, then Skorne kills; +0x0C is
 *                          the character class (index into G_HS_CLASS_CODES).
 *   Legends (G_HS_LEGEND): ordered by the number of character classes that
 *                          reached level 99, then total experience; +0x08 is the
 *                          bit mask of those classes.
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_UI_HISCORE_H
#define GDL_UI_HISCORE_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* ---- table entry, 16 bytes ---- */
typedef struct HiscoreEntry {
    char initials[4];  /* +00 [C] three letters + NUL (player +0x208); initials[0] == 0 ends the table */
    char code[4];      /* +04 [C] three characters + NUL (player +0x220) [I: the passport PIN] */
    int16_t key_a;     /* +08 [C] Heroes: Garm kills.  Legends: uint16 mask of the classes at level 99 */
    int16_t key_b;     /* +0A [C] Heroes: Skorne kills.  Legends: number of classes at level 99 */
    uint32_t extra;    /* +0C [C] Heroes: int16 class at +0x0C (+0x0E untouched).  Legends: total experience (unsigned) */
} HiscoreEntry;
GDL_OFFSET(HiscoreEntry, code, 0x04); GDL_OFFSET(HiscoreEntry, key_a, 0x08);
GDL_OFFSET(HiscoreEntry, key_b, 0x0A); GDL_OFFSET(HiscoreEntry, extra, 0x0C);
GDL_SIZE(HiscoreEntry, 0x10);

#define HS_ENTRIES 60          /* entry 0 = header, 1..59 = ranks */
#define HS_TABLE_BYTES 0x3C0u
#define HS_ROWS 5              /* rows shown on a screen */
#define HS_FACES 16            /* face blits per row (one per character class) */
#define HS_SKULLS 10           /* skull blits per row and kind (Heroes screen) */

/* screen modes (G_HS_MODE, argument of HiscoreScreenLoad) */
#define HS_MODE_HEROES 0
#define HS_MODE_LEGENDS 1

/* ---- globals (guest addresses) ---- */
#define G_HS_HERO 0x80192650u          /* HiscoreEntry[60] [C] */
#define G_HS_LEGEND 0x80192A10u        /* HiscoreEntry[60] [C] */
#define G_HS_HERO_DEFAULT 0x80154D4Cu  /* HiscoreEntry[2] [C]: header "H002000" + an empty rank (data, unaligned copy) */
#define G_HS_LEGEND_DEFAULT 0x80154D6Cu /* HiscoreEntry[14] [C]: header "L002000" + 13 default ranks */
#define G_HS_MODE 0x80154E4Cu          /* int32 [C]: mode of the screen on show */
#define G_HS_NEXT_MODE 0x80154E50u     /* int32 [C]: mode HiscoreScreenLoad(-1) shows; toggles 0/1 */
#define G_HS_TOP 0x80154E54u           /* int32 [C]: rank shown in the first row, minus 1 (scroll position) */
#define G_HS_HIGHLIGHT 0x80154E58u     /* int32 [C]: rank of the player looked for (blinks on the Legends screen), -1 none */
#define G_HS_MODE_NAMES 0x80154E5Cu    /* char[2][8] [C]: "hero", "legend" */
#define G_HS_BG_POS 0x8015569Cu        /* int32[4][2] [C]: x, y of the four background blits */
#define G_HS_ACTIVE 0x80192DD0u        /* int32 [C]: 1 while a screen is up (HiscoreScreenUpdate returns 1 once it is 0) */
#define G_HS_COUNT 0x80192DD4u         /* int32 [C]: ranks in the table on show */
#define G_HS_BG 0x80192DD8u            /* gaddr[4] [C]: MBBlit, background */
#define G_HS_PANELS 0x80192DE8u        /* gaddr[5][2] [C]: MBBlit, left and right panel of each row */
#define G_HS_FACES 0x80192E10u         /* gaddr[5][16] [C]: MBBlit, class faces of each row */
#define G_HS_SKORNE_SKULLS 0x80192F50u /* gaddr[5][10] [C]: MBBlit "skorn_skull" */
#define G_HS_GARM_SKULLS 0x80193018u   /* gaddr[5][10] [C]: MBBlit "garm_skull" */
#define G_HS_MORE_UP 0x801930E0u       /* gaddr [C]: MBBlit "HS_MORE_UP" */
#define G_HS_MORE_DOWN 0x801930E4u     /* gaddr [C]: MBBlit "HS_MORE_DOWN" */
#define G_HS_CLASS_CODES 0x801270E8u   /* char[16][4] [C]: "WAR" "VAL" "WIZ" "ARC" "DWF" "KNI" "SOR" "JES" "MIN" "FAL" "JAC" "TIG" "OGR" "UNI" "MED" "YEH" */
#define G_MAIN_OPTIONS 0x8021CBC8u       /* uint32 [C]: 0x20000000 = clear the tables at start-up, 0x40000000 = automatic clear enabled */
#define G_HS_TIMEOUT 0x8021CF48u       /* float [C]: game time at which the screen ends */
#define G_GAME_TIME_MS 0x8021CF60u     /* uint32 [C]: game time in milliseconds (bit 0x100: blink phase) */
#define G_SWITCH_EDGES 0x8021CCD0u     /* uint32 [C]: switches pressed this frame; 0x8 scrolls down, 0x2 up */
/* passport (saved player) records, module passport */
#define G_PP_SLOT_ID 0x80193610u       /* int8[4] [C]: record identity per slot; slots with the same identity are copies */
#define G_PP_RECORDS 0x80193618u       /* uint8[4][0x2B00] [C] */
#define PP_RECORD_BYTES 0x2B00u
#define G_PP_WORD 0x801930E8u          /* uint32[4] [C] copied with the record */
#define G_PP_HALF_A 0x801930F8u        /* uint16[4] [C] copied with the record */
#define G_PP_HALF_B 0x80193100u        /* uint16[4] [C] copied with the record */
#define G_PP_BLOCKS 0x8019E218u        /* uint8[4][0x200] [C]: block whose byte sum is the checksum */
#define G_PP_ENTRY 0x8019EA18u         /* int32[4] [C]: entry (11 bytes each) of the record that holds the checksum */
#define PP_ENTRY_BYTES 11u

/* player record fields (G_PLAYERS 0x8021E3F0, stride 0x964) */
#define HS_PLAYER_STRIDE 0x964u
#define PLR_HS_CLASS 0x008u     /* uint16 [C]: character class */
#define PLR_HS_BARRED 0x0D0u    /* int32 [C]: non-zero = not entered in the tables */
#define PLR_HS_SKORNE 0x1E0u    /* int16 [C]: Skorne kills */
#define PLR_HS_GARM 0x1E2u      /* int16 [C]: Garm kills */
#define PLR_HS_INITIALS 0x208u  /* char[3] [C] */
#define PLR_HS_CODE 0x220u      /* char[3] [C] */

/* ---- strings (.rodata) ---- */
#define STR_HS_GAUNT 0x8012BEBCu      /* "GAUNT" */
#define STR_HS_DIR 0x8012BEC4u        /* "hstable" */
#define STR_HS_FILE_HERO 0x8012BECCu  /* "hstable_e.rom" */
#define STR_HS_FILE_LEGEND 0x8012BEDCu /* "hstable_j.rom" */
#define STR_HS_MAGIC_HERO 0x8012BEECu /* "H002" */
#define STR_HS_MAGIC_LEGEND 0x8012BEF4u /* "L002" */
#define STR_HS_ATREE 0x8012BEFCu      /* "hiscore/%ss" */
#define STR_HS_BG 0x8012BF08u         /* "hiscore_bg%02d" */
#define STR_HS_PANEL_L 0x8012BF18u    /* "%s_panel_l" */
#define STR_HS_PANEL_R 0x8012BF24u    /* "%s_panel_r" */
#define STR_HS_FACE 0x8012BF30u       /* "%s_FACE_HS" */
#define STR_HS_GARM_SKULL 0x8012BF3Cu /* "garm_skull" */
#define STR_HS_SKORN_SKULL 0x8012BF48u /* "skorn_skull" */
#define STR_HS_MORE_UP 0x8012BF54u    /* "HS_MORE_UP" */
#define STR_HS_MORE_DOWN 0x8012BF60u  /* "HS_MORE_DOWN" */
#define STR_HS_PCT_D 0x8012BF70u      /* "%d" */
#define STR_HS_3C 0x8012BF74u         /* "%c%c%c" */
#define STR_HS_GARM 0x8012BF7Cu       /* "Garm" */
#define STR_HS_SKORNE 0x8012BF84u     /* "Skorne" */
#define STR_HS_XP 0x8012BF8Cu         /* "XP:" */
#define STR_HS_EMPTY_BOX 0x8012BF90u  /* "empty_box" */

/* messages of DrawStringText */
#define HS_MSG_HEROES_TITLE 0xBF
#define HS_MSG_LEGENDS_TITLE 0xC0

/* EEPROM records used here (module eeprom) */
#define EE_CLEAR_FLAGS 0x1E     /* written with G_MAIN_OPTIONS after a clear */
#define EE_COUNT_A 0x1F         /* saturates at 2000 */
#define EE_COUNT_B 0x20         /* saturates at 200 */
#define EE_CODE_SERIAL 0x4D     /* bits 8..15: running number of HiscoreMakeCode, +0x100 per call */

/* ---- guest routines that have no C version yet ---- */
#define FN_HS_EE_READ 0x800CAF68u      /* eeprom_800caf68(record): value, -1 for a bad record (RAM image only) */
#define FN_HS_EE_WRITE 0x800CB050u     /* eeprom_800cb050(record, value): store and mark dirty (RAM image only) */
#define FN_HS_EE_ADD 0x800CB19Cu       /* eeprom_800cb19c(record, delta): read + delta, store; returns the new value */
#define FN_HS_FILE_READ 0x800C4F8Cu    /* game_services_800c4f8c(dir, name, size, buffer): read a disk file (FileRead) */
#define FN_HS_FILE_WRITE 0x800C51D0u   /* game_services_800c51d0(dir, name, size, buffer): write a disk file */
#define FN_HS_SCRAMBLE 0x80061748u     /* frame_misc_80061748(out, text, number): 9-character code from the
                                        * board serial number, `number` and 8 characters of `text` */
#define FN_HS_ATREE_LOAD 0x8004E708u   /* world_Anim_e708(name, out, 1, -1): load an atree (textures of the screen) */
#define FN_HS_SPRINTF 0x8011BA20u      /* sprintf(buf, fmt, ...) */
#define FN_PP_CLASSES_99 0x80064250u   /* passport_80064250(player, uint16 *mask): classes at level 99 (count, mask) */
#define FN_PP_TOTAL_XP 0x800642B4u     /* passport_800642b4(player): experience of all classes */

/* ---- functions ---- */
void HiscoreMakeCode(gaddr out, gaddr player);              /* 0x8006194C */
void HiscoreTablesRead(void);                               /* 0x80061A48 */
void HiscoreTablesWrite(void);                              /* 0x80061AA4 */
void HiscoreInit(void);                                     /* 0x80061B00 */
void HiscoreHeroAdd(int32_t player);                        /* 0x80061C84 */
int32_t HiscoreLegendAdd(int32_t player);                   /* 0x80061F04 */
int32_t HiscoreAddPlayer(int32_t player);                   /* 0x80062158 */
uint32_t HiscoreHeroCount(void);                            /* 0x80062184 */
uint32_t HiscoreLegendCount(void);                          /* 0x800621B8 */
int32_t HiscoreScreenLoad(int32_t mode, float duration);    /* 0x800621EC */
int32_t HiscoreHeroFind(int32_t player);                    /* 0x80062658 */
int32_t HiscoreLegendFind(int32_t player);                  /* 0x80062790 */
void HiscoreHeroDraw(void);                                 /* 0x800628C8 */
void HiscoreLegendDraw(void);                               /* 0x80062C14 */
int32_t HiscoreScreenUpdate(int32_t finish);                /* 0x80062FCC */
int32_t HiscoreClearDue(void);                              /* 0x80063190 */
void HiscoreCountAReset(void);                              /* 0x800631E4 */
void HiscoreCountBReset(void);                              /* 0x80063204 */
void HiscoreCountAStep(void);                               /* 0x80063224 */
void HiscoreCountBStep(void);                               /* 0x80063258 */
void BytePut8(uint8_t *p, uint32_t v);                      /* 0x8006328C */
uint32_t ByteGet8(const uint8_t *p);                        /* 0x80063294 */
void BytePutBE16(uint8_t *p, uint32_t v);                   /* 0x8006329C */
uint32_t ByteGetBE16(const uint8_t *p);                     /* 0x800632AC */
void BytePutBE16u(uint8_t *p, uint32_t v);                  /* 0x800632C0 */
int32_t ByteGetBE16s(const uint8_t *p);                     /* 0x800632DC */
void BytePutBE24(uint8_t *p, uint32_t v);                   /* 0x80063300 */
uint32_t ByteGetBE24(const uint8_t *p);                     /* 0x80063318 */
void BytePutBE32(uint8_t *p, uint32_t v);                   /* 0x80063338 */
uint32_t ByteGetBE32(const uint8_t *p);                     /* 0x80063358 */
void BytePutBEFloat(uint8_t *p, float v);                   /* 0x80063384 */
float ByteGetBEFloat(const uint8_t *p);                     /* 0x800633A0 */
void BytePutBE32s(uint8_t *p, int32_t v);                   /* 0x800633C0 */
int32_t ByteGetBE32s(const uint8_t *p);                     /* 0x800633DC */
uint32_t PassportBlockSum(int32_t slot);                    /* 0x800633F8 */
int32_t PassportBlockCheck(int32_t slot);                   /* 0x80063434 */
void PassportCopyToTwins(int32_t slot);                     /* 0x800634C8 */

#endif
