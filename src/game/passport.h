/* Module "passport" (0x80063640 .. 0x8006720C, link order): the saved
 * characters ("passports") of the players.
 *
 * A passport is a player name (three initials) and a three-character code
 * (the PIN the player enters).  Its data lives on the game disk:
 *   /passport/index<L>.rom     one index file per first initial L (A..Z and _),
 *                              0x2B00 bytes, loaded into one of the four index
 *                              slots G_PP_RECORDS[slot] (slot = player number);
 *   /passport/passport<L>.rom  the character blocks of that letter, 0x200 bytes
 *                              each, entry n at offset n * 0x200; the block of
 *                              the player in play is G_PP_BLOCKS[slot].
 * Index file (PassportIndex below): big-endian stamp, entries used, entries
 * in the table, then 1000 entries of 11 bytes (initials 2 and 3, code, stamp,
 * checksum of the block).  The stamp is EEPROM record 0x4B (a running count
 * the game advances); the entry with the oldest stamp is reused when the file
 * is full.  A code whose first character is moved up by 0x11 marks a
 * passport made while the game ran with two or more passports in use (shown
 * as player record +0x214 = 1).
 *
 * Each player also has a class table in RAM (PassportClasses, one per player
 * slot): level, item bits, experience, plays and the four statistics of each
 * of the 16 character classes.  PassportPlayerSave packs it with the player
 * record into the 0x200-byte block (PassportBlock) and writes it back.
 *
 * The NVRAM (timekeeper RAM at 0xA4600000) keeps a copy of the last 271
 * passports used on this cabinet (0x70-byte records from 0xA4600914, magic
 * "pas4" at 0xA4600910); its routines are at the end of the module.
 *
 * Name and code entry on the player's panel: PassportNameEntry* and
 * PassportCodeEntry* (one letter at a time, up/down cycles the letter, a
 * button takes it, '<' deletes, '@' ends with no passport).
 *
 * [C] = used by the verified code of this module, [I] = inferred from its use
 * elsewhere or from the data. */
#ifndef GDL_GAME_PASSPORT_H
#define GDL_GAME_PASSPORT_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"
#include "ui/hiscore.h" /* G_PP_RECORDS, G_PP_BLOCKS, ... and the byte packers */

/* ---- index file, one per first initial (G_PP_RECORDS[slot], 0x2B00 bytes) ---- */
#define PP_INDEX_ENTRIES 1000          /* entries in an index file */
#define PP_IX_STAMP 0x00u              /* BE32 [C]: EEPROM record 0x4B when the file was last written */
#define PP_IX_USED 0x04u               /* BE16 [C]: entries handed out so far (< 1000: the next free one) */
#define PP_IX_COUNT 0x06u              /* BE16 [C]: entries searched by PassportEntryFind */
#define PP_IX_ENTRIES 0x08u            /* 11-byte entries: */
#define PP_EN_INITIALS 0u              /*   initials 2 and 3 (the first one is the letter of the file) [C] */
#define PP_EN_CODE 2u                  /*   code, 3 bytes; the first + 0x11 when made with passports > 1 [C] */
#define PP_EN_STAMP 5u                 /*   BE32 stamp of the last save [C] */
#define PP_EN_SUM 9u                   /*   BE16 checksum of the block (PassportBlockSum) [C] */

/* ---- character block (G_PP_BLOCKS[slot], 0x200 bytes, big-endian) ---- */
#define PP_BLOCK_MAGIC 0x2001          /* BE16 at +0 [C] */
#define PP_BL_MAGIC 0x00u
#define PP_BL_CHAR4 0x02u              /* BE16: player +0x004 [C] */
#define PP_BL_GOLD 0x04u               /* BE32: player +0x7B0 [C] */
#define PP_BL_7B8 0x08u                /* BE32: player +0x7B8 [C] */
#define PP_BL_1BC 0x0Cu                /* BE32: player +0x1BC .. +0x1C0, +0x1C8 (float, truncated; not read back), +0x1CC .. +0x1DC */
#define PP_BL_ITEMS 0x2Cu              /* BE32: player +0x7BC, +0x7C0 [C] */
#define PP_BL_SKORNE 0x34u             /* BE16: player +0x1E0 [C] */
#define PP_BL_GARM 0x36u               /* BE16: player +0x1E2 [C] (PassportPlayerLoad reads +0x34 for it: original bug) */
#define PP_BL_CLASSES 0x40u            /* 16 entries of 0x14: level, items, xp, plays, four statistics */
#define PP_BL_CLASS_BYTES 0x14u

/* ---- class table of a player slot (G_PP_CLASSES[slot]) ---- */
#define PP_CLASSES 16
typedef struct PassportClasses {
    int16_t level[16];   /* +000 [C] level of each character class (1..99) */
    uint16_t items[16];  /* +020 [C] item bits (OR of all classes = player +0x7BC) */
    int32_t xp[16];      /* +040 [C] experience */
    int32_t plays[16];   /* +080 [C] games played with the class (PassportClassPlayed) */
    int16_t stat[4][16]; /* +0C0 [C] the four statistics (player +0xD4.. as integers) */
} PassportClasses;
GDL_OFFSET(PassportClasses, items, 0x20); GDL_OFFSET(PassportClasses, xp, 0x40);
GDL_OFFSET(PassportClasses, plays, 0x80); GDL_OFFSET(PassportClasses, stat, 0xC0);
GDL_SIZE(PassportClasses, 0x140);

/* ---- default characters (table G_PP_DEFAULTS, 0x24 bytes per entry, ends at level <= 0) ---- */
typedef struct PassportDefault {
    char initials[4];  /* +00 [C] */
    char code[4];      /* +04 [C] */
    int32_t first;     /* +08 [C] first class set */
    int32_t last;      /* +0C [C] last class set */
    int32_t step;      /* +10 [C] class step */
    int32_t level;     /* +14 [C] level; <= 0 ends the table */
    int32_t w7b8;      /* +18 [C] player +0x7B8 */
    int32_t items;     /* +1C [C] item bits */
    int32_t gold;      /* +20 [C] gold */
} PassportDefault;
GDL_OFFSET(PassportDefault, first, 0x08); GDL_OFFSET(PassportDefault, level, 0x14);
GDL_OFFSET(PassportDefault, gold, 0x20); GDL_SIZE(PassportDefault, 0x24);

/* ---- globals ---- */
#define G_PP_CLASSES 0x80193110u       /* PassportClasses[4] [C] */
#define G_PP_DEFAULTS 0x80154E6Cu      /* PassportDefault[] [C]: "KEY", "SJB", ... */
#define G_PP_STATUS_MSG 0x80154F20u    /* int32[] [C]: message of a code-entry result (player +0x20E) */
#define G_PP_LETTER_X 0x8012BFC8u      /* uint16[4] [C]: x of the first letter of each player's panel */
#define G_PP_COLOURS 0x8012BEA0u       /* uint32[4] [C]: text colour of each player */
#define G_PASSPORTS_ON 0x8021CC64u     /* int32 [C]: > 0: passports in use (g_passport_8021cc64) */
#define G_GAME_STATE 0x8021CC00u       /* int32 [C] */
#define G_FRAME_COUNT 0x8021CC18u      /* int32 [C]: frames of GameStateUpdate (+1 at 0x80013A34) */
#define G_PLAYERS_IN_GAME 0x8021CC44u  /* u32 [C]: bit n = player n present */
#define G_LOWRES 0x8021CC7Cu           /* int32 [C]: 1 = low-resolution models (512x256) */
#define G_FIELDS_THIS_FRAME 0x8021CC98u /* int32 [C]: video fields of this logic frame (lhu: low half) */
#define G_ITEM_ICON_TIMER 0x8021CD20u  /* int32 [C]: 300 fields of item icons */
#define G_PLAYER_FLAGS_D454 0x8021D454u /* uint32 [C]: bit 0: no name entry (PassportNameEntryUpdate) */
#define G_OPT_D458 0x8021D458u         /* int32 [C]: options bit 14; non-zero: no name entry */
#define G_PLAYER_REPEAT 0x8021D6E0u    /* u32[4]: G_PLAYER_SWITCHES_RAW plus the auto-repeat bits of the frame */
#define G_MAIN_OPTIONS 0x8021CBC8u    /* uint32 [C]: NVRAM word 0x1E options; 0x01000000: passport required */

/* player record fields used here (Player in player.h, stride 0x964) */
#define PP_PLAYER_STRIDE 0x964u
#define PLR_INDEX 0x000u      /* int32 [C] player slot 0..3 */
#define PLR_CHAR4 0x004u      /* int32 [C] class & 3 (saved as BE16) */
#define PLR_CHARACTER 0x008u  /* int32 [C] character class 0..15 */
#define PLR_STATE 0x0C8u      /* int32 [C] 0 = not in the game */
#define PLR_BARRED 0x0D0u     /* int32 [C] non-zero: may play without a passport */
#define PLR_STATS 0x0D4u      /* float[4] [C] */
#define PLR_1BC 0x1BCu        /* int32 [C] credits used, summed by PassportPlayerCommit */
#define PLR_1C0 0x1C0u        /* int32 [C] summed from +0x89C by PassportPlayerCommit */
#define PLR_XP_COPY 0x1C4u    /* int32 [C] experience (PassportClassFetch) */
#define PLR_1C8 0x1C8u        /* float [C] saved truncated (pace_1c8) */
#define PLR_1CC 0x1CCu        /* int32[5] [C] +0x1CC .. +0x1DC */
#define PLR_SKORNE 0x1E0u     /* int16 [C] Skorne kills */
#define PLR_GARM 0x1E2u       /* int16 [C] Garm kills */
#define PLR_1E4 0x1E4u        /* int32 [C] gold at load */
#define PLR_1E8 0x1E8u        /* int32 [C] +0x1CC at load */
#define PLR_1EC 0x1ECu        /* int32 [C] +0x1D0 at load */
#define PLR_XP_COPY2 0x1F0u   /* int32 [C] experience (PassportClassFetch) */
#define PLR_1F4 0x1F4u        /* uint8 [C] cleared by PassportNameEntryStart */
#define PLR_1F6 0x1F6u        /* int16[4] [C] set to 10 by PassportNameEntryStart */
#define PLR_NAME_TIME 0x1FEu  /* int16 [C] fields left for the whole name entry (3600) */
#define PLR_NAME_TIMER 0x200u /* int16 [C] fields left for the next letter (900) */
#define PLR_NAME_LEN 0x202u   /* int16 [C] letters entered */
#define PLR_NAME_CHAR 0x204u  /* int16 [C] letter under the cursor ('@' = no passport, '<' = delete) */
#define PLR_NAME_RPT 0x206u   /* int16 [C] fields to the next accepted button press (30, then 5) */
#define PLR_INITIALS 0x208u   /* char[4] [C] */
#define PLR_ENTRY_DONE 0x20Cu /* int8 [C] 1: entry finished, result shown */
#define PLR_PP_STATUS 0x20Eu  /* int16 [C] code-entry result: 0 found, 1 bad checksum, 2 new, 3 timed out, 4 in use */
#define PLR_MSG_TIMER 0x210u  /* int16 [C] fields the result is shown (90 / 120) */
#define PLR_RESULT 0x212u     /* int16 [C] result returned when the timer runs out */
#define PLR_CODE_FLAG 0x214u  /* int16 [C] 1: the code was made with passports > 1 (first character + 0x11) */
#define PLR_CODE_TIME 0x216u  /* int16 [C] as PLR_NAME_TIME for the code */
#define PLR_CODE_TIMER 0x218u /* int16 [C] */
#define PLR_CODE_LEN 0x21Au   /* int16 [C] */
#define PLR_CODE_CHAR 0x21Cu  /* int16 [C] '0'..'9', '<' delete, '@' */
#define PLR_CODE_RPT 0x21Eu   /* int16 [C] */
#define PLR_CODE 0x220u       /* char[4] [C] */
#define PLR_CREDITS 0x76Cu    /* int32 [C] */
#define PLR_CREDITS_LAST 0x770u /* int32 [C] */
#define PLR_774 0x774u        /* int32 [C] cleared by PassportPlayerLoad */
#define PLR_778 0x778u        /* int32 [C] cleared by PassportPlayerLoad */
#define PLR_LEVEL 0x7A0u      /* int32 [C] */
#define PLR_XP 0x7A4u         /* int32 [C] */
#define PLR_XP_NEXT 0x7A8u    /* int32 [C] */
#define PLR_7AC 0x7ACu        /* int32 [C] */
#define PLR_GOLD 0x7B0u       /* int32 [C] */
#define PLR_7B8 0x7B8u        /* uint32 [C] argument of character_select_80084478 */
#define PLR_ITEMS 0x7BCu      /* int32 [C] item bits of the class in play */
#define PLR_ITEMS_ALL 0x7C0u  /* int32 [C] item bits of all classes */
#define PLR_7C4 0x7C4u        /* int32 [C] cleared by PassportNameEntryStart */
#define PLR_89C 0x89Cu        /* int32 [C] */

/* ---- strings (.rodata) ---- */
#define STR_PP_INDEX 0x8012BF9Cu       /* "index%c.rom" */
#define STR_PP_DIR 0x8012BFA8u         /* "passport" */
#define STR_PP_FILE 0x8012BFB4u        /* "passport%c.rom" */
#define STR_PP_NONE 0x8012BFC4u        /* "___" */
#define STR_PP_BLANK 0x8012BFD0u       /* "_" */
#define STR_PP_PCT_C 0x8012BFD4u       /* "%c" */
#define STR_PP_NV_MAGIC 0x8012BFD8u    /* "pas4" */

/* ---- guest routines that have no C version yet ---- */
#define FN_PP_SPRINTF 0x8011BA20u      /* sprintf(buf, fmt, ...) */
#define FN_PP_EE_READ 0x800CAF68u      /* eeprom_800caf68(record) (RAM image) */
#define FN_PP_EE_WRITE 0x800CB050u     /* eeprom_800cb050(record, value) */
#define FN_PP_EE_ADD 0x800CB19Cu       /* eeprom_800cb19c(record, delta) */
#define FN_PP_FILE_LOAD 0x800C4F8Cu    /* FileLoadInto(dir, name, size, buffer) */
#define FN_PP_FILE_SAVE 0x800C51D0u    /* game_services_800c51d0(dir, name, size, buffer) */
#define FN_PP_FILE_READ 0x800C4D58u    /* FileRead(dir, name, offset, size, buffer on the stack) */
#define FN_PP_FILE_WRITE 0x800C5038u   /* FileWrite(dir, name, offset, size, buffer on the stack) */
#define FN_PP_SOUND_KEY 0x80049CC4u    /* game_sound_80049cc4(player, 0 move / 1 take) */
#define FN_PP_SOUND_NAME 0x80048B3Cu   /* game_sound_80048b3c(player): name entry starts */
#define FN_PP_SOUND_CODE 0x80048BA8u   /* game_sound_80048ba8(player): code entry starts */
#define FN_PP_SOUND_FAIL 0x80048C14u   /* game_sound_80048c14(player): no passport / timed out */
#define FN_PP_SOUND_OK 0x80048C80u     /* game_sound_80048c80(player): passport found or made */
#define FN_PP_SELECT_ITEMS 0x80084478u /* character_select_80084478(bits): item bits of the selections */
#define FN_PP_NV_WRITE 0x800DB2A4u     /* timekeeper_800db2a4(address, unlock register, byte): one NVRAM byte */

#define EE_PP_STAMP 0x4B              /* EEPROM record: running stamp of the passports */
#define EE_PP_NV_COUNT 0x4C           /* EEPROM record: NVRAM passports stored */

/* ---- NVRAM copy (timekeeper RAM; read with gdl_hw_read8, written through timekeeper_800db2a4) ---- */
#define PP_NV_MAGIC 0xA4600910u        /* char[4] [C] "pas4" when the copy is set up */
#define PP_NV_RECORDS 0xA4600914u      /* records of 0x70 bytes [C] */
#define PP_NV_RECORD_BYTES 0x70u
#define PP_NV_CAPACITY 271             /* records (PassportNvCapacity) */
#define PP_NV_UNLOCK 0xA4206000u       /* unlock register passed to timekeeper_800db2a4 [C] */
#define G_PP_NV_BUF 0x8019EA28u        /* uint8[0x70] [C]: a record being built or read: */
/*   +00 class & 0xF | item bits 8..11 << 4, +01 item bits 0..7, +02 BE16 (gold / 10) & 0xFF, +04 BE16 player
 *   +0x7B8, +06 all items (low byte), +07 BE24 player +0x1C0 / 60, +0A..+14 BE16 player +0x1BC, +0x1CC,
 *   +0x1D0, +0x1D4, Garm, Skorne kills; +16 16 classes x 5 bytes (level, statistics 0, 1, 3, 2 / 5);
 *   +66 initials, +69 code (first + 0x11 with the mark), +6C BE32 stamp */
#define PP_NV_CLASSES 0x16u
#define PP_NV_INITIALS 0x66u
#define PP_NV_CODE 0x69u
#define PP_NV_STAMP 0x6Cu
#define G_PP_NV_INITIALS 0x8019EA98u   /* char[4] [C]: initials of the buffer as a string (debug list) */
#define G_PP_NV_CODE 0x8019EA9Cu       /* char[4] [C]: code of the buffer as a string (debug list) */

/* gdl_hw_read8 (the NVRAM byte loads) is declared in engine/gdl_engine.h */

/* ---- functions ---- */
void PassportIndexLoad(int32_t slot, int32_t letter);          /* 0x80063640 */
uint32_t PassportIndexCount(int32_t letter);                   /* 0x8006382C */
int32_t PassportCountAll(void);                                /* 0x8006386C */
void PassportStampRefresh(int32_t slot);                       /* 0x800638DC */
void PassportUsedInc(int32_t slot);                            /* 0x8006395C */
void PassportCountInc(int32_t slot);                           /* 0x800639E8 */
void PassportIndexSave(int32_t slot, int32_t letter);          /* 0x80063A74 */
void PassportIndexHeaderPut(int32_t slot);                     /* 0x80063C34 */
void PassportEntryPut(gaddr player, int32_t entry);            /* 0x80063CCC */
void PassportBlockLoad(int32_t slot, int32_t entry);           /* 0x80063DDC */
void PassportBlockSave(int32_t slot, int32_t entry, int32_t nvram); /* 0x80063E70 */
void PassportFormatAll(int32_t defaults);                      /* 0x80063F44 */
void PassportClassesClear(gaddr player);                       /* 0x80064034 */
void PassportPlayerClear(gaddr player);                        /* 0x80064098 */
void PassportClassStore(gaddr player);                         /* 0x800640EC */
void PassportClassFetch(gaddr player, int32_t reload);         /* 0x80064170 */
int32_t PassportClasses99(int32_t slot, gaddr mask);           /* 0x80064250 */
int32_t PassportTotalXp(int32_t slot);                         /* 0x800642B4 */
void PassportClassPlayed(gaddr player);                        /* 0x800642F4 */
int32_t PassportClassPlays(gaddr player, int32_t cls);         /* 0x8006432C */
int32_t PassportTotalPlays(gaddr player);                      /* 0x8006435C */
void PassportItemsClear(gaddr player);                         /* 0x800643A0 */
void PassportItemsFromSelect(gaddr player);                    /* 0x800643DC */
void PassportItemsAdd(gaddr player, uint32_t bits);            /* 0x80064470 */
void PassportItemsRemove(gaddr player, uint32_t bits);         /* 0x800644CC */
int32_t PassportItemsGet(gaddr player);                        /* 0x8006453C */
int32_t PassportClassLevel(gaddr player, int32_t cls);         /* 0x80064590 */
void PassportClassCopyTwin(gaddr player);                      /* 0x800645C0 */
void PassportPlayerSave(gaddr player, int32_t nvram);          /* 0x80064648 */
int32_t PassportPlayerLoad(gaddr player);                      /* 0x80064848 */
int32_t PassportPlayerCommit(gaddr player, int32_t add_credits); /* 0x80064A8C */
int32_t PassportPlayerReload(gaddr player);                     /* 0x80064B20 */
void PassportPlayerReset(gaddr player);                        /* 0x80064B3C */
void PassportDefaultsCreate(int32_t letter);                   /* 0x80064B6C */
int32_t PassportNameInUse(int32_t slot);                       /* 0x80064E18 */
int32_t PassportEntryFind(int32_t slot);                       /* 0x80064EEC */
int32_t PassportMissing(gaddr player);                         /* 0x80065048 */
gaddr PassportCode(gaddr player);                              /* 0x800650BC */
void PassportEntryCreate(gaddr player, int32_t nvram);         /* 0x800650C4 */
void PassportEntryNew(gaddr player, int32_t nvram);            /* 0x80065154 */
void PassportEntryNewKeep(gaddr player);                       /* 0x8006527C */
int32_t PlayersInGameCount(void);                              /* 0x800653F0 */
void PassportNameEntryStart(int32_t slot);                     /* 0x8006542C */
int32_t PassportNameEntryInput(int32_t slot);                  /* 0x80065528 */
int32_t PassportNameEntryUpdate(int32_t slot);                 /* 0x8006594C */
void PassportCodeEntryStart(int32_t slot);                     /* 0x80065B98 */
int32_t PassportCodeEntryInput(int32_t slot);                  /* 0x80065C40 */
int32_t PassportCodeEntryUpdate(int32_t slot);                 /* 0x80066048 */
void PassportNvFetch(int32_t n);                               /* 0x800662F0 */
void PassportNvInitials(void);                                 /* 0x8006633C */
void PassportNvCode(void);                                     /* 0x800663A4 */
uint32_t PassportNvStamp(void);                                /* 0x8006640C */
int32_t PassportNvLevels(void);                                /* 0x8006642C */
int32_t PassportNvAge(void);                                   /* 0x8006648C */
int32_t PassportNvCapacity(void);                              /* 0x80066514 */
void PassportNvClear(void);                                    /* 0x8006651C */
int32_t PassportNvFind(gaddr initials, gaddr code);            /* 0x80066570 */
int32_t PassportNvOldest(gaddr player);                        /* 0x800666BC */
void PassportNvStore(int32_t n, int32_t slot);                 /* 0x8006684C */
void PassportNvLoad(int32_t n, int32_t slot);                  /* 0x80066BB0 */
void PassportNvSave(gaddr player);                             /* 0x80066F68 */
int32_t PassportNvRestore(void);                               /* 0x80066FF0 */
void PassportNvFormat(void);                                   /* 0x80067198 */

#endif
