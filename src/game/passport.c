/* Module "passport" (0x80063640 .. 0x8006720C): index files, character
 * blocks, the class tables of the players and the default characters.  The
 * name / code entry is in passport_entry.c.  See passport.h. */
#include "gdl_fp.h"
#include "passport.h"
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "player.h"          /* LevelXp, PlayerStatsReload, G_PLAYERS */
#include "libc/gdl_libc.h"
#include "engine/gdl_engine.h" /* gdl_hw_write8 */

#define REC(slot) (G_PP_RECORDS + (uint32_t)(slot) * PP_RECORD_BYTES)
#define ENTRY_AT(slot, e) (REC(slot) + PP_IX_ENTRIES + (uint32_t)(e) * PP_ENTRY_BYTES)
#define BLOCK(slot) (G_PP_BLOCKS + ((uint32_t)(slot) << 9))
#define PP_WORD(slot) GVAR(uint32_t, G_PP_WORD + (uint32_t)(slot) * 4u)
#define PP_USED(slot) GVAR(uint16_t, G_PP_HALF_A + (uint32_t)(slot) * 2u)
#define PP_COUNT(slot) GVAR(uint16_t, G_PP_HALF_B + (uint32_t)(slot) * 2u)
#define PP_ENTRY(slot) GVAR(int32_t, G_PP_ENTRY + (uint32_t)(slot) * 4u)
#define SLOT_ID(slot) GVAR(int8_t, G_PP_SLOT_ID + (uint32_t)(slot))
#define P32(p, off) GVAR(int32_t, (p) + (off))
#define P16(p, off) GVAR(int16_t, (p) + (off))
#define P8(p, off) GVAR(int8_t, (p) + (off))
#define B(a) GPTR(uint8_t, a)

#define HW_KEEP_ALIVE 0xA4207000u /* write-only keep-alive byte (modelled store) */

static gaddr player_at(int32_t slot) { return G_PLAYERS + (uint32_t)slot * PP_PLAYER_STRIDE; }
/* class table of the slot a player record names (its first word) */
static PassportClasses *classes_of(gaddr player)
{
    return GPTR(PassportClasses, G_PP_CLASSES + (uint32_t)P32(player, PLR_INDEX) * 0x140u);
}
static int32_t ee_read(uint32_t record) { return (int32_t)gdl_call_i4(FN_PP_EE_READ, record, 0, 0, 0); }

/* 0x2B00-byte record copy of the original: 16 bytes per step (the compiled copy also has an unaligned
 * variant, dead: every record is 0x80193618 + n * 0x2B00) */
static void record_copy(gaddr dst, gaddr src)
{
    uint32_t k;

    for (k = 0; k < PP_RECORD_BYTES; k += 16) {
        uint32_t w0 = GVAR(uint32_t, src + k), w1 = GVAR(uint32_t, src + k + 4);
        uint32_t w2 = GVAR(uint32_t, src + k + 8), w3 = GVAR(uint32_t, src + k + 12);

        GVAR(uint32_t, dst + k) = w0;
        GVAR(uint32_t, dst + k + 4) = w1;
        GVAR(uint32_t, dst + k + 8) = w2;
        GVAR(uint32_t, dst + k + 12) = w3;
    }
}

/* ---- index files ---- */

/* 0x80063640  Load the index file of a first initial into a slot: copied
 * from another slot that already holds the same letter, else read from
 * /passport/index<letter>.rom.  Then the slot's stamp is set to EEPROM
 * record 0x4B and its two counts are taken from the file. */
void PassportIndexLoad(int32_t slot, int32_t letter)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr rec = REC(slot);
    int found = 0;
    int32_t t;

    SLOT_ID(slot) = (int8_t)letter;
    for (t = 0; t < 4; t++) {
        if (t == slot || SLOT_ID(slot) != SLOT_ID(t))
            continue;
        record_copy(rec, REC(t));
        found = 1;
        break;
    }
    if (!found) {
        gdl_call_i4(FN_PP_SPRINTF, frame + 0x10, STR_PP_INDEX, (uint32_t)(int32_t)(int8_t)letter, 0);
        gdl_call_i4(FN_PP_FILE_LOAD, STR_PP_DIR, frame + 0x10, PP_RECORD_BYTES, rec);
    }
    PP_WORD(slot) = (uint32_t)ee_read(EE_PP_STAMP);
    PP_USED(slot) = (uint16_t)ByteGetBE16(B(rec + PP_IX_USED));
    PP_COUNT(slot) = (uint16_t)ByteGetBE16(B(rec + PP_IX_COUNT));
    gdl_guest_frame_release();
}

/* 0x8006382C  Number of passports in the index file of a letter (loaded into
 * slot 0; slots 1..3 forget their letters first). */
uint32_t PassportIndexCount(int32_t letter)
{
    uint32_t n;

    gdl_guest_frame(0x18);
    SLOT_ID(3) = 0;
    SLOT_ID(2) = 0;
    SLOT_ID(1) = 0;
    PassportIndexLoad(0, (int8_t)letter);
    n = PP_COUNT(0);
    gdl_guest_frame_release();
    return n;
}

/* 0x8006386C  Passports on the disk: the counts of the 27 index files A..Z
 * and _. */
int32_t PassportCountAll(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t total = 0, i;
    int32_t letter = 'A';

    gdl_guest_frame(0x28);
    for (i = 0; i < 27; i++, letter++) {
        if (i == 26)
            letter = '_';
        total += (int32_t)PassportIndexCount((int8_t)letter);
    }
    gdl_guest_frame_release();
    return total;
}

/* 0x800638DC  Stamp a slot's index with the current EEPROM record 0x4B (also
 * the copies in the slots of the same letter). */
void PassportStampRefresh(int32_t slot)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr rec = REC(slot);
    uint32_t stamp;

    gdl_guest_frame(0x20);
    stamp = (uint32_t)ee_read(EE_PP_STAMP);
    PP_WORD(slot) = stamp;
    BytePutBE32s(B(rec), (int32_t)stamp);
    PassportCopyToTwins(slot);
    gdl_guest_frame_release();
}

/* 0x8006395C  One more entry handed out (index +4). */
void PassportUsedInc(int32_t slot)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr at = REC(slot) + PP_IX_USED;
    uint32_t n;

    gdl_guest_frame(0x20);
    n = ByteGetBE16(B(at)) + 1u;
    PP_USED(slot) = (uint16_t)n;
    BytePutBE16(B(at), n & 0xFFFFu);
    PassportCopyToTwins(slot);
    gdl_guest_frame_release();
}

/* 0x800639E8  One more entry in the table (index +6). */
void PassportCountInc(int32_t slot)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr at = REC(slot) + PP_IX_COUNT;
    uint32_t n;

    gdl_guest_frame(0x20);
    n = ByteGetBE16(B(at)) + 1u;
    PP_COUNT(slot) = (uint16_t)n;
    BytePutBE16(B(at), n & 0xFFFFu);
    PassportCopyToTwins(slot);
    gdl_guest_frame_release();
}

/* 0x80063A74  Write a slot's index file back to the disk: new stamp, the
 * stamp also into the entry in use (G_PP_ENTRY, when >= 0), then the file,
 * then the record into the other slots of the same letter (record only). */
void PassportIndexSave(int32_t slot, int32_t letter)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x88);
    gaddr rec = REC(slot);
    int32_t e, t;

    PassportStampRefresh(slot);
    e = PP_ENTRY(slot);
    if (e >= 0)
        BytePutBE32s(B(ENTRY_AT(slot, e) + PP_EN_STAMP), (int32_t)PP_WORD(slot));
    gdl_call_i4(FN_PP_SPRINTF, frame + 0x10, STR_PP_INDEX, (uint32_t)(int32_t)(int8_t)letter, 0);
    gdl_call_i4(FN_PP_FILE_SAVE, STR_PP_DIR, frame + 0x10, PP_RECORD_BYTES, rec);
    for (t = 0; t < 4; t++)
        if (t != slot && SLOT_ID(slot) == SLOT_ID(t))
            record_copy(REC(t), rec);
    gdl_guest_frame_release();
}

/* 0x80063C34  Stamp and both counts of a slot into its index header. */
void PassportIndexHeaderPut(int32_t slot)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr rec = REC(slot);

    gdl_guest_frame(0x20);
    BytePutBE32s(B(rec), (int32_t)PP_WORD(slot));
    BytePutBE16(B(rec + PP_IX_USED), PP_USED(slot));
    BytePutBE16(B(rec + PP_IX_COUNT), PP_COUNT(slot));
    gdl_guest_frame_release();
}

/* 0x80063CCC  Fill index entry `entry` of the player's slot: initials 2 and
 * 3, the code (first character + 0x11 when record +0x214 is set), a new
 * stamp and the checksum of the player's block; the entry becomes the
 * slot's entry in use. */
void PassportEntryPut(gaddr player, int32_t entry)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr e;
    int8_t c0;

    gdl_guest_frame(0x20);
    e = ENTRY_AT(P32(player, PLR_INDEX), entry);
    GVAR(uint8_t, e + 0) = GVAR(uint8_t, player + PLR_INITIALS + 1);
    GVAR(uint8_t, e + 1) = GVAR(uint8_t, player + PLR_INITIALS + 2);
    c0 = P8(player, PLR_CODE);
    if (P16(player, PLR_CODE_FLAG) != 0)
        c0 = (int8_t)(c0 + 0x11);
    GVAR(int8_t, e + 2) = c0;
    GVAR(uint8_t, e + 3) = GVAR(uint8_t, player + PLR_CODE + 1);
    GVAR(uint8_t, e + 4) = GVAR(uint8_t, player + PLR_CODE + 2);
    PassportStampRefresh(P32(player, PLR_INDEX));
    BytePutBE32s(B(e + PP_EN_STAMP), (int32_t)PP_WORD(P32(player, PLR_INDEX)));
    BytePutBE16(B(e + PP_EN_SUM), PassportBlockSum(P32(player, PLR_INDEX)) & 0xFFFFu);
    PP_ENTRY(P32(player, PLR_INDEX)) = entry;
    PassportIndexHeaderPut(P32(player, PLR_INDEX));
    PassportCopyToTwins(P32(player, PLR_INDEX));
    gdl_guest_frame_release();
}

/* 0x80063DDC  Read block `entry` of /passport/passport<first initial>.rom into
 * the slot's block buffer. */
void PassportBlockLoad(int32_t slot, int32_t entry)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    gdl_guest_regs r = { { STR_PP_DIR, frame + 0x18, (uint32_t)entry << 9, 0x200 } };

    gdl_call_i4(FN_PP_SPRINTF, frame + 0x18, STR_PP_FILE,
                (uint32_t)(int32_t)P8(player_at(slot), PLR_INITIALS), 0);
    r.stack[0] = BLOCK(slot);
    r.stack_words = 1;
    gdl_guest_call(FN_PP_FILE_READ, &r);
    gdl_guest_frame_release();
}

/* 0x80063E70  Write the slot's block as entry `entry` (nothing for a negative
 * entry), record it in the index (PassportEntryPut), write the index and,
 * when `nvram` is set, keep a copy in the NVRAM (PassportNvSave). */
void PassportBlockSave(int32_t slot, int32_t entry, int32_t nvram)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x90);
    gaddr p = player_at(slot);

    if (entry >= 0) {
        gdl_guest_regs r = { { STR_PP_DIR, frame + 0x18, (uint32_t)entry << 9, 0x200 } };

        gdl_call_i4(FN_PP_SPRINTF, frame + 0x18, STR_PP_FILE, (uint32_t)(int32_t)P8(p, PLR_INITIALS), 0);
        r.stack[0] = BLOCK(slot);
        r.stack_words = 1;
        gdl_guest_call(FN_PP_FILE_WRITE, &r);
        PassportEntryPut(p, entry);
        PassportIndexSave(slot, P8(p, PLR_INITIALS));
        if (nvram != 0)
            PassportNvSave(p);
    }
    gdl_guest_frame_release();
}

/* 0x80063F44  Format the passport files: for each letter A..Z, _ an empty
 * index is written (stamp, counts 0, no entry in use); with `defaults` the
 * default characters of the letter are created as well.  The original keeps
 * `defaults` in its caller's home slot of a0 and reads it from there. */
void PassportFormatAll(int32_t defaults)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    int32_t i, letter = 'A';

    GVAR(int32_t, frame + 0x38) = defaults;
    for (i = 0; i < 27; i++, letter++) {
        if (i == 26)
            letter = '_';
        PassportIndexLoad(0, (int8_t)letter);
        PP_WORD(0) = 0;
        PP_COUNT(0) = 0;
        PP_USED(0) = 0;
        PassportIndexHeaderPut(0);
        PP_ENTRY(0) = -1;
        PassportIndexSave(0, (int8_t)letter);
        if (GVAR(int32_t, frame + 0x38) != 0)
            PassportDefaultsCreate((int8_t)letter);
        gdl_hw_write8(HW_KEEP_ALIVE, 0);
    }
    gdl_guest_frame_release();
}

/* ---- class tables ---- */

/* 0x80064034  Empty class table: every class at level 1, nothing else. */
void PassportClassesClear(gaddr player)
{
    PassportClasses *c = classes_of(player);
    int i;

    for (i = 0; i < PP_CLASSES; i++) {
        c->level[i] = 1;
        c->xp[i] = 0;
        c->items[i] = 0;
        c->plays[i] = 0;
        c->stat[0][i] = 0;
        c->stat[1][i] = 0;
        c->stat[2][i] = 0;
        c->stat[3][i] = 0;
    }
}

/* 0x80064098  Empty class table and the saved counters of the record. */
void PassportPlayerClear(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    PassportClassesClear(player);
    P32(player, PLR_GOLD) = 0;
    P32(player, PLR_7B8) = 0;
    P32(player, PLR_ITEMS) = 0;
    P32(player, PLR_ITEMS_ALL) = 0;
    P32(player, PLR_1BC) = 0;
    P32(player, PLR_1C0) = 0;
    P32(player, PLR_1CC) = 0;
    P32(player, PLR_1CC + 4) = 0;
    P32(player, PLR_1CC + 8) = 0;
    P32(player, PLR_1CC + 12) = 0;
    P32(player, PLR_1CC + 16) = 0;
    P16(player, PLR_SKORNE) = 0;
    gdl_guest_frame_release();
}

/* 0x800640EC  Level, experience and the four statistics (truncated) of the
 * player's class into its class table. */
void PassportClassStore(gaddr player)
{
    PassportClasses *c = classes_of(player);
    int32_t k = P32(player, PLR_CHARACTER);

    c->level[k] = (int16_t)GVAR(uint16_t, player + PLR_LEVEL);
    c->xp[k] = P32(player, PLR_XP);
    c->stat[0][k] = (int16_t)(int32_t)GVAR(float, player + PLR_STATS + 0);
    c->stat[1][k] = (int16_t)(int32_t)GVAR(float, player + PLR_STATS + 4);
    c->stat[2][k] = (int16_t)(int32_t)GVAR(float, player + PLR_STATS + 8);
    c->stat[3][k] = (int16_t)(int32_t)GVAR(float, player + PLR_STATS + 12);
}

/* 0x80064170  The player's class from its class table into the record:
 * level, experience, experience of the next level, statistics; with
 * `reload` the statistics are re-derived (PlayerStatsReload).  The
 * experience is also copied to +0x1C4 and +0x1F0. */
void PassportClassFetch(gaddr player, int32_t reload)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    PassportClasses *c;
    int32_t k, lv, xp;
    saved_width sw; /* s3..s6 come back sign-extended iff PlayerStatsReload (it saves them) ran */

    gdl_guest_frame(0x20);
    c = classes_of(player);
    k = P32(player, PLR_CHARACTER);
    lv = c->level[k];
    P32(player, PLR_LEVEL) = lv;
    P32(player, PLR_XP) = c->xp[k];
    P32(player, PLR_XP_NEXT) = LevelXp(lv + 1);
    GVAR(float, player + PLR_STATS + 0) = (float)c->stat[0][k];
    GVAR(float, player + PLR_STATS + 4) = (float)c->stat[1][k];
    GVAR(float, player + PLR_STATS + 8) = (float)c->stat[2][k];
    GVAR(float, player + PLR_STATS + 12) = (float)c->stat[3][k];
    saved_width_begin(&sw, 0x00780000u);
    if (reload != 0) {
        PlayerStatsReload(player);
        saved_width_sext(&sw, 0x00780000u);
    }
    saved_width_end(&sw);
    xp = P32(player, PLR_XP);
    P32(player, PLR_XP_COPY) = xp;
    P32(player, PLR_XP_COPY2) = xp;
    gdl_guest_frame_release();
}

/* 0x80064250  Classes of a slot at level 99: their number, and their bit
 * mask into *mask (when mask is not 0). */
int32_t PassportClasses99(int32_t slot, gaddr mask)
{
    const PassportClasses *c = GPTR(PassportClasses, G_PP_CLASSES + (uint32_t)slot * 0x140u);
    uint32_t bits = 0;
    int32_t n = 0, i;

    for (i = 0; i < PP_CLASSES; i++)
        if (c->level[i] >= 99) {
            bits |= 1u << i;
            n++;
        }
    if (mask != 0)
        GVAR(uint16_t, mask) = (uint16_t)bits;
    return n;
}

/* 0x800642B4  Experience of all classes of a slot. */
int32_t PassportTotalXp(int32_t slot)
{
    const PassportClasses *c = GPTR(PassportClasses, G_PP_CLASSES + (uint32_t)slot * 0x140u);
    uint32_t sum = 0;
    int i;

    for (i = 0; i < PP_CLASSES; i++)
        sum += (uint32_t)c->xp[i];
    return (int32_t)sum;
}

/* 0x800642F4  One more game with the player's class. */
void PassportClassPlayed(gaddr player)
{
    PassportClasses *c = classes_of(player);
    int32_t k = P32(player, PLR_CHARACTER);

    c->plays[k] = (int32_t)((uint32_t)c->plays[k] + 1u);
}

/* 0x8006432C  Games played with class `cls` (no list entry; no callers). */
int32_t PassportClassPlays(gaddr player, int32_t cls)
{
    return classes_of(player)->plays[cls];
}

/* 0x8006435C  Games played with all classes (no list entry; no callers). */
int32_t PassportTotalPlays(gaddr player)
{
    const PassportClasses *c = classes_of(player);
    uint32_t sum = 0;
    int i;

    for (i = 0; i < PP_CLASSES; i++)
        sum += (uint32_t)c->plays[i];
    return (int32_t)sum;
}

/* 0x800643A0  No items in any class, none in play. */
void PassportItemsClear(gaddr player)
{
    PassportClasses *c = classes_of(player);
    int i;

    for (i = PP_CLASSES - 1; i >= 0; i--)
        c->items[i] = 0;
    P32(player, PLR_ITEMS) = 0;
}

/* 0x800643DC  Item bits of the character-select choices (record +0x7B8,
 * character_select_80084478) into every class played so far; also the
 * items in play, added to all items, and the item icons shown (no callers). */
void PassportItemsFromSelect(gaddr player)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    PassportClasses *c;
    uint32_t bits;
    int i;

    gdl_guest_frame(0x20);
    c = classes_of(player);
    bits = gdl_call_i4(FN_PP_SELECT_ITEMS, (uint32_t)P32(player, PLR_7B8), 0, 0, 0);
    for (i = 0; i < PP_CLASSES; i++)
        if (c->plays[i] != 0)
            c->items[i] = (uint16_t)bits;
    P32(player, PLR_ITEMS) = (int32_t)bits;
    P32(player, PLR_ITEMS_ALL) = (int32_t)((uint32_t)P32(player, PLR_ITEMS_ALL) | bits);
    GVAR(int32_t, G_ITEM_ICON_TIMER) = 300;
    gdl_guest_frame_release();
}

/* 0x80064470  Items gained by the player's class (and in play, and among all
 * items); the item icons are shown. */
void PassportItemsAdd(gaddr player, uint32_t bits)
{
    PassportClasses *c = classes_of(player);
    int32_t k = P32(player, PLR_CHARACTER);
    uint16_t had = c->items[k];

    GVAR(int32_t, G_ITEM_ICON_TIMER) = 300;
    c->items[k] = (uint16_t)(had | bits);
    P32(player, PLR_ITEMS) = (int32_t)((uint32_t)P32(player, PLR_ITEMS) | bits);
    P32(player, PLR_ITEMS_ALL) = (int32_t)((uint32_t)P32(player, PLR_ITEMS_ALL) | bits);
}

/* 0x800644CC  Items lost by every class (and in play, and among all items). */
void PassportItemsRemove(gaddr player, uint32_t bits)
{
    PassportClasses *c = classes_of(player);
    int i;

    for (i = 0; i < PP_CLASSES; i++)
        c->items[i] = (uint16_t)(c->items[i] & ~bits);
    GVAR(int32_t, G_ITEM_ICON_TIMER) = 300;
    P32(player, PLR_ITEMS) = (int32_t)((uint32_t)P32(player, PLR_ITEMS) & ~bits);
    P32(player, PLR_ITEMS_ALL) = (int32_t)((uint32_t)P32(player, PLR_ITEMS_ALL) & ~bits);
}

/* 0x8006453C  Items of all classes (each sign-extended from 16 bits) become
 * the items in play; returned. */
int32_t PassportItemsGet(gaddr player)
{
    const PassportClasses *c = classes_of(player);
    int32_t bits = 0;
    int i;

    for (i = 0; i < PP_CLASSES; i++)
        bits |= (int16_t)c->items[i];
    GVAR(int32_t, G_ITEM_ICON_TIMER) = 300;
    P32(player, PLR_ITEMS) = bits;
    return bits;
}

/* 0x80064590  Level of class `cls` in the player's table. */
int32_t PassportClassLevel(gaddr player, int32_t cls)
{
    return classes_of(player)->level[cls];
}

/* 0x800645C0  Copy the player's class entry to class ^ 8 (no list entry; no
 * callers). */
void PassportClassCopyTwin(gaddr player)
{
    PassportClasses *c = classes_of(player);
    int32_t k = P32(player, PLR_CHARACTER), t = k ^ 8;

    c->level[t] = c->level[k];
    c->xp[t] = c->xp[k];
    c->items[t] = c->items[k];
    c->plays[t] = c->plays[k];
    c->stat[0][t] = c->stat[0][k];
    c->stat[1][t] = c->stat[1][k];
    c->stat[2][t] = c->stat[2][k];
    c->stat[3][t] = c->stat[3][k];
}

/* ---- the character block ---- */

/* 0x80064648  Pack the player record and its class table into the slot's
 * block and save it (PassportBlockSave with the slot's entry in use). */
void PassportPlayerSave(gaddr player, int32_t nvram)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr blk;
    const PassportClasses *c;
    int i;

    gdl_guest_frame(0x38);
    blk = BLOCK(P32(player, PLR_INDEX));
    c = classes_of(player);
    BytePutBE16u(B(blk + PP_BL_MAGIC), PP_BLOCK_MAGIC);
    BytePutBE16u(B(blk + PP_BL_CHAR4), (uint32_t)(int32_t)P16(player, PLR_CHAR4));
    BytePutBE32s(B(blk + PP_BL_GOLD), P32(player, PLR_GOLD));
    BytePutBE32(B(blk + PP_BL_7B8), (uint32_t)P32(player, PLR_7B8));
    BytePutBE32s(B(blk + 0x0C), P32(player, PLR_1BC));
    BytePutBE32s(B(blk + 0x10), P32(player, PLR_1C0));
    BytePutBE32s(B(blk + 0x14), (int32_t)GVAR(float, player + PLR_1C8));
    BytePutBE32s(B(blk + 0x18), P32(player, PLR_1CC));
    BytePutBE32s(B(blk + 0x1C), P32(player, PLR_1CC + 4));
    BytePutBE32s(B(blk + 0x20), P32(player, PLR_1CC + 8));
    BytePutBE32s(B(blk + 0x24), P32(player, PLR_1CC + 12));
    BytePutBE32s(B(blk + 0x28), P32(player, PLR_1CC + 16));
    BytePutBE32s(B(blk + PP_BL_ITEMS), P32(player, PLR_ITEMS));
    BytePutBE32s(B(blk + PP_BL_ITEMS + 4), P32(player, PLR_ITEMS_ALL));
    BytePutBE16u(B(blk + PP_BL_SKORNE), (uint32_t)(int32_t)P16(player, PLR_SKORNE));
    BytePutBE16u(B(blk + PP_BL_GARM), (uint32_t)(int32_t)P16(player, PLR_GARM));
    for (i = 0; i < PP_CLASSES; i++) {
        gaddr e = blk + PP_BL_CLASSES + (uint32_t)i * PP_BL_CLASS_BYTES;

        BytePutBE16u(B(e + 0x00), (uint32_t)(int32_t)c->level[i]);
        BytePutBE16u(B(e + 0x02), (uint32_t)(int32_t)(int16_t)c->items[i]);
        BytePutBE32s(B(e + 0x04), c->xp[i]);
        BytePutBE32s(B(e + 0x08), c->plays[i]);
        BytePutBE16u(B(e + 0x0C), (uint32_t)(int32_t)c->stat[0][i]);
        BytePutBE16u(B(e + 0x0E), (uint32_t)(int32_t)c->stat[1][i]);
        BytePutBE16u(B(e + 0x10), (uint32_t)(int32_t)c->stat[2][i]);
        BytePutBE16u(B(e + 0x12), (uint32_t)(int32_t)c->stat[3][i]);
    }
    PassportBlockSave(P32(player, PLR_INDEX), PP_ENTRY(P32(player, PLR_INDEX)), nvram);
    gdl_guest_frame_release();
}

/* 0x80064848  Unpack the slot's block into the player record and class
 * table: 1 when the block is valid (magic 0x2001), else the record is
 * cleared and 0 returned.  Experience below the class level's minimum is
 * raised to it.  Original bug kept: the Garm kills are read from the Skorne
 * field (+0x34; they are saved at +0x36). */
int32_t PassportPlayerLoad(gaddr player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr blk;
    PassportClasses *c;
    int32_t v;
    int i;

    gdl_guest_frame(0x60);
    blk = BLOCK(P32(player, PLR_INDEX));
    c = classes_of(player);
    if ((int16_t)ByteGetBE16s(B(blk + PP_BL_MAGIC)) != PP_BLOCK_MAGIC) {
        PassportPlayerClear(player);
        gdl_guest_frame_release();
        return 0;
    }
    v = (int16_t)ByteGetBE16s(B(blk + PP_BL_CHAR4));
    P32(player, PLR_CHAR4) = v;
    P32(player, PLR_CHARACTER) = v;
    P32(player, PLR_GOLD) = ByteGetBE32s(B(blk + PP_BL_GOLD));
    P32(player, PLR_7B8) = (int32_t)ByteGetBE32(B(blk + PP_BL_7B8));
    P32(player, PLR_1BC) = ByteGetBE32s(B(blk + 0x0C));
    P32(player, PLR_1C0) = ByteGetBE32s(B(blk + 0x10));
    P32(player, PLR_1CC) = ByteGetBE32s(B(blk + 0x18));
    P32(player, PLR_1CC + 4) = ByteGetBE32s(B(blk + 0x1C));
    P32(player, PLR_1CC + 8) = ByteGetBE32s(B(blk + 0x20));
    P32(player, PLR_1CC + 12) = ByteGetBE32s(B(blk + 0x24));
    P32(player, PLR_1CC + 16) = ByteGetBE32s(B(blk + 0x28));
    P32(player, PLR_ITEMS) = ByteGetBE32s(B(blk + PP_BL_ITEMS));
    P32(player, PLR_ITEMS_ALL) = ByteGetBE32s(B(blk + PP_BL_ITEMS + 4));
    P16(player, PLR_SKORNE) = (int16_t)ByteGetBE16s(B(blk + PP_BL_SKORNE));
    P16(player, PLR_GARM) = (int16_t)ByteGetBE16s(B(blk + PP_BL_SKORNE)); /* sic: +0x34 again */
    for (i = 0; i < PP_CLASSES; i++) {
        gaddr e = blk + PP_BL_CLASSES + (uint32_t)i * PP_BL_CLASS_BYTES;

        c->level[i] = (int16_t)ByteGetBE16s(B(e + 0x00));
        c->items[i] = (uint16_t)ByteGetBE16s(B(e + 0x02));
        c->xp[i] = ByteGetBE32s(B(e + 0x04));
        if (c->xp[i] < LevelXp(c->level[i]))
            c->xp[i] = LevelXp(c->level[i]);
        c->plays[i] = ByteGetBE32s(B(e + 0x08));
        c->stat[0][i] = (int16_t)ByteGetBE16s(B(e + 0x0C));
        c->stat[1][i] = (int16_t)ByteGetBE16s(B(e + 0x0E));
        c->stat[2][i] = (int16_t)ByteGetBE16s(B(e + 0x10));
        c->stat[3][i] = (int16_t)ByteGetBE16s(B(e + 0x12));
    }
    PassportClassFetch(player, 1);
    PassportItemsGet(player);
    {
        int32_t gold = P32(player, PLR_GOLD), a = P32(player, PLR_1CC), b = P32(player, PLR_1CC + 4);

        P32(player, PLR_774) = 0;
        P32(player, PLR_778) = 0;
        P32(player, PLR_1E4) = gold;
        P32(player, PLR_1E8) = a;
        P32(player, PLR_1EC) = b;
    }
    gdl_guest_frame_release();
    return 1;
}

/* 0x80064A8C  Store the player's class into the table; with `add_credits`
 * the credits of the game (+0x76C, kept in +0x770) and +0x89C are added to
 * the totals +0x1BC / +0x1C0 and cleared.  The block is saved (with the NVRAM
 * copy) unless two or more passports are in use and the code carries the
 * +0x11 mark.  Returns 1. */
int32_t PassportPlayerCommit(gaddr player, int32_t add_credits)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    PassportClassStore(player);
    if (add_credits != 0) {
        int32_t credits = P32(player, PLR_CREDITS), other = P32(player, PLR_89C);
        uint32_t a = (uint32_t)P32(player, PLR_1BC), b = (uint32_t)P32(player, PLR_1C0);

        P32(player, PLR_89C) = 0;
        P32(player, PLR_CREDITS) = 0;
        P32(player, PLR_1BC) = (int32_t)(a + (uint32_t)credits);
        P32(player, PLR_CREDITS_LAST) = credits;
        P32(player, PLR_1C0) = (int32_t)(b + (uint32_t)other);
    }
    if (GVAR(int32_t, G_PASSPORTS_ON) < 2 || P16(player, PLR_CODE_FLAG) == 0)
        PassportPlayerSave(player, 1);
    gdl_guest_frame_release();
    return 1;
}

/* 0x80064B20  PassportPlayerLoad (its result passes through). */
int32_t PassportPlayerReload(gaddr player)
{
    int32_t r;

    gdl_guest_frame(0x18);
    r = PassportPlayerLoad(player);
    gdl_guest_frame_release();
    return r;
}

/* 0x80064B3C  Empty passport for the player, saved without the NVRAM copy. */
void PassportPlayerReset(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    PassportPlayerClear(player);
    PassportPlayerSave(player, 0);
    gdl_guest_frame_release();
}

/* 0x80064B6C  Create the default characters (G_PP_DEFAULTS) whose initials
 * start with `letter`, through player record 0, when two or more passports
 * are in use.  Each one not already on the disk gets a new entry and a class
 * table with the default level (statistics 999 at level 99, else 0) in the
 * classes first, first + step, ... last (always in slot 0's table). */
void PassportDefaultsCreate(int32_t letter)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr p = G_PLAYERS;
    PassportClasses *c0 = GPTR(PassportClasses, G_PP_CLASSES);
    gaddr d = G_PP_DEFAULTS;
    int32_t i;

    gdl_guest_frame(0x30);
    if (GVAR(int32_t, G_PASSPORTS_ON) < 2) {
        gdl_guest_frame_release();
        return;
    }
    for (i = 1; i < 4; i++)
        P32(player_at(i), PLR_STATE) = 0;
    P32(p, PLR_1BC) = 0;
    P32(p, PLR_1C0) = 0;
    P32(p, PLR_1CC) = 0;
    P32(p, PLR_1CC + 4) = 0;
    P32(p, PLR_1CC + 8) = 0;
    P16(p, PLR_SKORNE) = 0;
    P16(p, PLR_GARM) = 0;
    P32(p, PLR_7AC) = 0;
    P16(p, PLR_CODE_FLAG) = 1;
    if (GVAR(int32_t, d + 0x14) > 0) {
        do {
            const PassportDefault *def = GPTR(PassportDefault, d);
            int32_t k;

            if (def->initials[0] != (int8_t)letter)
                continue;
            gdl_strcpy(GPTR(char, p + PLR_INITIALS), def->initials);
            gdl_strcpy(GPTR(char, p + PLR_CODE), def->code);
            if (PassportEntryFind(0) >= 0)
                continue;
            PassportEntryNew(p, 0);
            gdl_hw_write8(HW_KEEP_ALIVE, 0);
            PassportPlayerClear(p);
            P32(p, PLR_LEVEL) = def->level;
            P32(p, PLR_XP) = LevelXp(def->level);
            P32(p, PLR_XP_NEXT) = LevelXp(def->level + 1);
            P32(p, PLR_ITEMS) = def->items;
            P32(p, PLR_ITEMS_ALL) = def->items;
            P32(p, PLR_7B8) = def->w7b8;
            P32(p, PLR_GOLD) = def->gold;
            GVAR(float, p + PLR_STATS + 0) = P32(p, PLR_LEVEL) == 99 ? gdl_bits_float(0x4479C000u) : 0.0f;
            GVAR(float, p + PLR_STATS + 4) = P32(p, PLR_LEVEL) == 99 ? gdl_bits_float(0x4479C000u) : 0.0f;
            GVAR(float, p + PLR_STATS + 8) = P32(p, PLR_LEVEL) == 99 ? gdl_bits_float(0x4479C000u) : 0.0f;
            GVAR(float, p + PLR_STATS + 12) = P32(p, PLR_LEVEL) == 99 ? gdl_bits_float(0x4479C000u) : 0.0f;
            for (k = def->first; !(def->last < k); k += def->step) {
                P32(p, PLR_CHAR4) = k & 3;
                P32(p, PLR_CHARACTER) = k;
                c0->level[k] = (int16_t)GVAR(uint16_t, p + PLR_LEVEL);
                c0->xp[k] = P32(p, PLR_XP);
                c0->items[k] = GVAR(uint16_t, p + PLR_ITEMS);
                c0->stat[0][k] = (int16_t)(int32_t)GVAR(float, p + PLR_STATS + 0);
                c0->stat[1][k] = (int16_t)(int32_t)GVAR(float, p + PLR_STATS + 4);
                c0->stat[2][k] = (int16_t)(int32_t)GVAR(float, p + PLR_STATS + 8);
                c0->stat[3][k] = (int16_t)(int32_t)GVAR(float, p + PLR_STATS + 12);
            }
            P32(p, PLR_CHARACTER) = def->first;
            P32(p, PLR_CHAR4) = def->first & 3;
            PassportPlayerSave(p, 0);
            gdl_hw_write8(HW_KEEP_ALIVE, 0);
        } while (d += sizeof(PassportDefault), GVAR(int32_t, d + 0x14) > 0);
    }
    P16(p, PLR_CODE_FLAG) = 0;
    gdl_guest_frame_release();
}

/* ---- finding a passport ---- */

/* 0x80064E18  -1 when another player in the game has the same initials and
 * code as the slot's player, else 0. */
int32_t PassportNameInUse(int32_t slot)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr me = player_at(slot);
    int32_t i;

    gdl_guest_frame(0x28);
    for (i = 0; i < 4; i++) {
        gaddr q = player_at(i);

        if (i == slot || P32(q, PLR_STATE) == 0)
            continue;
        if (gdl_strncmp(GPTR(char, me + PLR_INITIALS), GPTR(char, q + PLR_INITIALS), 3) != 0)
            continue;
        if (gdl_strncmp(GPTR(char, me + PLR_CODE), GPTR(char, q + PLR_CODE), 3) != 0)
            continue;
        gdl_guest_frame_release();
        return -1;
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x80064EEC  Entry of the slot's index that holds the player's initials and
 * code: its number (| 0x10000 when the stored code carries the +0x11 mark of
 * passports > 1, which is then compared without it), -1 when there is none,
 * -2 when another player in the game uses the same passport.  The player's
 * bytes are compared as signed chars with the unsigned stored bytes. */
int32_t PassportEntryFind(int32_t slot)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr p = player_at(slot);
    gaddr e = REC(slot) + PP_IX_ENTRIES;
    int32_t n, count, i, k;
    int marked_ok;

    gdl_guest_frame(0x20);
    if (PassportNameInUse(slot) != 0) {
        gdl_guest_frame_release();
        return -2;
    }
    count = PP_COUNT(slot);
    if (count != 0) {
        marked_ok = !(GVAR(int32_t, G_PASSPORTS_ON) < 2);
        for (n = 0; n < count; n++, e += PP_ENTRY_BYTES) {
            uint32_t flag = 0;

            for (i = 0; i < 2; i++)
                if (P8(p, PLR_INITIALS + 1 + i) != (int32_t)GVAR(uint8_t, e + i))
                    break;
            if (i != 2)
                continue;
            for (k = 0; k < 3; k++) {
                uint32_t ch = GVAR(uint8_t, e + 2 + k);

                if (k == 0 && ch >= 0x41 && marked_ok) {
                    ch -= 0x11;
                    flag = 0x10000;
                }
                if (P8(p, PLR_CODE + k) != (int32_t)(ch & 0xFF))
                    break;
            }
            if (k == 3) {
                gdl_guest_frame_release();
                return (int32_t)((uint32_t)n | flag);
            }
        }
    }
    gdl_guest_frame_release();
    return -1;
}

/* 0x80065048  -1 when the operator requires passports (flag 0x01000000), the
 * game is not in a 0x8000 state, the player has a code and is not excused
 * (+0xD0); else 0. */
int32_t PassportMissing(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t r = 0;

    gdl_guest_frame(0x18);
    if ((GVAR(uint32_t, G_MAIN_OPTIONS) & 0x01000000u) != 0 && (GVAR(uint32_t, G_GAME_STATE) & 0x8000u) == 0
        && gdl_strncmp(GPTR(char, player + PLR_CODE), GPTR(char, STR_PP_NONE), 3) != 0)
        r = P32(player, PLR_BARRED) != 0 ? 0 : -1;
    gdl_guest_frame_release();
    return r;
}

/* 0x800650BC  The player's code. */
gaddr PassportCode(gaddr player) { return player + PLR_CODE; }

/* 0x800650C4  Make a new passport in the slot's entry in use: empty block
 * saved, index entry filled, the table count raised, the index written, the
 * block read back and saved again from the record. */
void PassportEntryCreate(gaddr player, int32_t nvram)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    PassportPlayerReset(player);
    PassportEntryPut(player, PP_ENTRY(P32(player, PLR_INDEX)));
    PassportCountInc(P32(player, PLR_INDEX));
    PassportIndexSave(P32(player, PLR_INDEX), P8(player, PLR_INITIALS));
    PassportBlockLoad(P32(player, PLR_INDEX), PP_ENTRY(P32(player, PLR_INDEX)));
    PassportPlayerSave(player, nvram);
    gdl_guest_frame_release();
}

/* the entry a new passport takes: the next free one while fewer than 1000
 * are used, else the one with the oldest stamp (signed compare, starting from
 * the slot's own stamp: entry 0 when none is older) */
static void entry_choose(gaddr player)
{
    int32_t slot = P32(player, PLR_INDEX);

    if (PP_USED(slot) < PP_INDEX_ENTRIES) {
        PP_ENTRY(slot) = PP_USED(slot);
        PassportUsedInc(P32(player, PLR_INDEX));
    } else {
        int32_t best = (int32_t)PP_WORD(slot), pick = 0, n;
        gaddr e = ENTRY_AT(slot, 0) + PP_EN_STAMP;

        for (n = 0; n < PP_INDEX_ENTRIES; n++, e += PP_ENTRY_BYTES) {
            int32_t s = (int32_t)(((uint32_t)GVAR(uint8_t, e) << 24) + ((uint32_t)GVAR(uint8_t, e + 1) << 16)
                                  + ((uint32_t)GVAR(uint8_t, e + 2) << 8) + GVAR(uint8_t, e + 3));

            if (s < best) {
                best = s;
                pick = n;
            }
        }
        PP_ENTRY(P32(player, PLR_INDEX)) = pick;
    }
}

/* 0x80065154  New passport for the player (entry_choose, PassportEntryCreate). */
void PassportEntryNew(gaddr player, int32_t nvram)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    entry_choose(player);
    PassportEntryCreate(player, nvram);
    gdl_guest_frame_release();
}

/* 0x8006527C  New passport that keeps the record's class table: as
 * PassportEntryNew without emptying the block first. */
void PassportEntryNewKeep(gaddr player)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    entry_choose(player);
    PassportEntryPut(player, PP_ENTRY(P32(player, PLR_INDEX)));
    PassportCountInc(P32(player, PLR_INDEX));
    PassportIndexSave(P32(player, PLR_INDEX), P8(player, PLR_INITIALS));
    PassportBlockLoad(P32(player, PLR_INDEX), PP_ENTRY(P32(player, PLR_INDEX)));
    PassportPlayerSave(player, 0);
    gdl_guest_frame_release();
}

/* 0x800653F0  Players in the game (bits 0..3 of G_PLAYERS_IN_GAME). */
int32_t PlayersInGameCount(void)
{
    uint32_t mask = GVAR(uint32_t, G_PLAYERS_IN_GAME);
    int32_t n = 0, i;

    for (i = 0; i < 4; i++)
        if (mask & (1u << i))
            n++;
    return n;
}
