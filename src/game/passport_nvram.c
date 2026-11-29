/* Module "passport" (0x80063640 .. 0x8006720C): the copy of the last
 * passports in the cabinet's NVRAM (0x800662F0 .. 0x8006720C).  See
 * passport.h.
 *
 * The NVRAM (timekeeper RAM, 0xA4600000) holds the magic "pas4" at 0x910 and
 * up to 271 records of 0x70 bytes from 0x914; EEPROM record 0x4C counts the
 * records in use.  A record (PassportNvRecord layout below, big-endian) is
 * built in the buffer G_PP_NV_BUF and written byte by byte through
 * timekeeper_800db2a4; reading copies a record into the same buffer.  When the
 * NVRAM is full the record with the lowest "age" score is replaced: a score
 * from the levels (or the experience) and the stamp distance. */
#include "gdl_fp.h"
#include "passport.h"
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "player.h"
#include "libc/gdl_libc.h"
#include "engine/gdl_engine.h" /* gdl_hw_write8 */

#define P32(p, off) GVAR(int32_t, (p) + (off))
#define P16(p, off) GVAR(int16_t, (p) + (off))
#define P8(p, off) GVAR(int8_t, (p) + (off))
#define B(a) GPTR(uint8_t, a)
#define BUF(off) (G_PP_NV_BUF + (off))
#define PP_ENTRY(slot) GVAR(int32_t, G_PP_ENTRY + (uint32_t)(slot) * 4u)

static gaddr player_at(int32_t slot) { return G_PLAYERS + (uint32_t)slot * PP_PLAYER_STRIDE; }
static gaddr nv_record(int32_t n) { return PP_NV_RECORDS + (uint32_t)n * PP_NV_RECORD_BYTES; }
static int32_t ee_read(uint32_t record) { return (int32_t)gdl_call_i4(FN_PP_EE_READ, record, 0, 0, 0); }
static void nv_write(gaddr at, uint32_t value) { gdl_call_i4(FN_PP_NV_WRITE, at, PP_NV_UNLOCK, value, 0); }

/* record n of the NVRAM into the buffer */
static void nv_fetch(int32_t n)
{
    gaddr src = nv_record(n);
    int i;

    for (i = 0; i < (int)PP_NV_RECORD_BYTES; i++)
        GVAR(uint8_t, G_PP_NV_BUF + (uint32_t)i) = gdl_hw_read8(src + (uint32_t)i);
}

/* the score of a record: the higher, the more worth keeping (levels or experience ~ playing time, minus the
 * passports saved since) */
static int32_t level_score(int32_t sum)
{
    float f = (float)sum;

    f = f * gdl_bits_float(0x46A8C000u); /* 21600 */
    f = f * 3.0f;
    f = f / 100.0f;
    return (int32_t)f;
}

/* 0x800662F0  Record n of the NVRAM into the buffer (debug list). */
void PassportNvFetch(int32_t n) { nv_fetch(n); }

/* 0x8006633C  The initials of the buffer as a string (G_PP_NV_INITIALS). */
void PassportNvInitials(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int i;

    gdl_guest_frame(0x20);
    for (i = 0; i < 3; i++)
        GVAR(uint8_t, G_PP_NV_INITIALS + (uint32_t)i) = (uint8_t)ByteGet8(B(BUF(PP_NV_INITIALS) + (uint32_t)i));
    GVAR(uint8_t, G_PP_NV_INITIALS + 3) = 0;
    gdl_guest_frame_release();
}

/* 0x800663A4  The code of the buffer as a string (G_PP_NV_CODE). */
void PassportNvCode(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int i;

    gdl_guest_frame(0x20);
    for (i = 0; i < 3; i++)
        GVAR(uint8_t, G_PP_NV_CODE + (uint32_t)i) = (uint8_t)ByteGet8(B(BUF(PP_NV_CODE) + (uint32_t)i));
    GVAR(uint8_t, G_PP_NV_CODE + 3) = 0;
    gdl_guest_frame_release();
}

/* 0x8006640C  The stamp of the buffer (the value of ByteGetBE32 passes through). */
uint32_t PassportNvStamp(void)
{
    uint32_t v;

    gdl_guest_frame(0x18);
    v = ByteGetBE32(B(BUF(PP_NV_STAMP)));
    gdl_guest_frame_release();
    return v;
}

/* 0x8006642C  Sum of the 16 class levels of the buffer. */
int32_t PassportNvLevels(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t sum = 0, i;

    gdl_guest_frame(0x20);
    for (i = 0; i < PP_CLASSES; i++)
        sum += (int32_t)(ByteGet8(B(BUF(PP_NV_CLASSES) + (uint32_t)i * 5u)) & 0xFFu);
    gdl_guest_frame_release();
    return sum;
}

/* 0x8006648C  Score of the buffer: level_score(levels) + 0x5460 minus the
 * stamps since it was saved. */
int32_t PassportNvAge(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t now, stamp, levels, r;

    gdl_guest_frame(0x20);
    now = ee_read(EE_PP_STAMP);
    stamp = (int32_t)ByteGetBE32(B(BUF(PP_NV_STAMP)));
    levels = PassportNvLevels();
    r = (int32_t)((uint32_t)level_score(levels) + 0x5460u - ((uint32_t)now - (uint32_t)stamp));
    gdl_guest_frame_release();
    return r;
}

/* 0x80066514  Records the NVRAM can hold. */
int32_t PassportNvCapacity(void) { return PP_NV_CAPACITY; }

/* 0x8006651C  Zero the record area of the NVRAM (0x76DC bytes; no callers). */
void PassportNvClear(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t i;

    gdl_guest_frame(0x20);
    for (i = 0; i < 0x76DCu; i++)
        nv_write(PP_NV_RECORDS + i, 0);
    gdl_guest_frame_release();
}

/* 0x80066570  Record of the NVRAM with these initials and code (3
 * characters each), -1 when there is none. */
int32_t PassportNvFind(gaddr initials, gaddr code)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x48);
    int32_t count, n, i;

    GVAR(uint8_t, frame + 0x1B) = 0;
    GVAR(uint8_t, frame + 0x13) = 0;
    count = ee_read(EE_PP_NV_COUNT);
    for (n = 0; n < count; n++) {
        nv_fetch(n);
        for (i = 0; i < 3; i++)
            GVAR(uint8_t, frame + 0x10 + (uint32_t)i) = GVAR(uint8_t, BUF(PP_NV_INITIALS) + (uint32_t)i);
        for (i = 0; i < 3; i++)
            GVAR(uint8_t, frame + 0x18 + (uint32_t)i) = GVAR(uint8_t, BUF(PP_NV_CODE) + (uint32_t)i);
        if (gdl_strncmp(GPTR(char, initials), GPTR(char, frame + 0x10), 3) != 0)
            continue;
        if (gdl_strncmp(GPTR(char, code), GPTR(char, frame + 0x18), 3) != 0)
            continue;
        gdl_guest_frame_release();
        return n;
    }
    gdl_guest_frame_release();
    return -1;
}

/* 0x800666BC  Record to replace with the player's passport when the NVRAM is
 * full: the one with the lowest score (first of equals), unless the player's
 * own score (experience of the first 8 classes, each at most that of level
 * 99) is lower than it: then -1. */
int32_t PassportNvOldest(gaddr player)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t best = 0x20F580, pick = -1, count, n, max_xp, i;
    uint32_t sum = 0;
    const PassportClasses *c;

    gdl_guest_frame(0x38);
    count = ee_read(EE_PP_NV_COUNT);
    ee_read(EE_PP_STAMP);
    c = GPTR(PassportClasses, G_PP_CLASSES + (uint32_t)P32(player, PLR_INDEX) * 0x140u);
    for (n = 0; n < count; n++) {
        int32_t age;

        nv_fetch(n);
        age = PassportNvAge();
        if (age < best) {
            best = age;
            pick = n;
        }
    }
    max_xp = LevelXp(99);
    for (i = 0; i < 8; i++) {
        int32_t x = c->xp[i];

        if (!(x < max_xp))
            x = max_xp;
        sum += (uint32_t)x;
    }
    gdl_guest_frame_release();
    return (int32_t)(0x5460u - (uint32_t)level_score((int32_t)sum)) < best ? -1 : pick;
}

/* 0x8006684C  Pack player `slot` (and its class table) into the buffer and
 * write it as NVRAM record n. */
void PassportNvStore(int32_t n, int32_t slot)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr p = player_at(slot);
    gaddr nv = nv_record(n);
    const PassportClasses *c;
    int32_t i;

    GVAR(gaddr, frame + 0x10) = nv;
    c = GPTR(PassportClasses, G_PP_CLASSES + (uint32_t)P32(p, PLR_INDEX) * 0x140u);
    BytePut8(B(BUF(0x00)), (GVAR(uint8_t, p + PLR_CHAR4) & 0xFu) | (uint32_t)((P32(p, PLR_ITEMS) & 0xF00) >> 4));
    BytePut8(B(BUF(0x01)), GVAR(uint8_t, p + PLR_ITEMS));
    BytePutBE16(B(BUF(0x02)), (uint32_t)(P32(p, PLR_GOLD) / 10) & 0xFFu);
    BytePutBE16(B(BUF(0x04)), GVAR(uint16_t, p + PLR_7B8));
    BytePut8(B(BUF(0x06)), GVAR(uint8_t, p + PLR_ITEMS_ALL));
    BytePutBE24(B(BUF(0x07)), GVAR(uint32_t, p + PLR_1C0) / 60u);
    BytePutBE16(B(BUF(0x0A)), GVAR(uint16_t, p + PLR_1BC));
    BytePutBE16(B(BUF(0x0C)), GVAR(uint16_t, p + PLR_1CC));
    BytePutBE16(B(BUF(0x0E)), GVAR(uint16_t, p + PLR_1CC + 4));
    BytePutBE16(B(BUF(0x10)), GVAR(uint16_t, p + PLR_1CC + 8));
    BytePutBE16(B(BUF(0x12)), GVAR(uint16_t, p + PLR_GARM));
    BytePutBE16(B(BUF(0x14)), GVAR(uint16_t, p + PLR_SKORNE));
    for (i = 0; i < PP_CLASSES; i++) {
        gaddr e = BUF(PP_NV_CLASSES) + (uint32_t)i * 5u;

        BytePut8(B(e + 0), (uint8_t)c->level[i]);
        BytePut8(B(e + 1), (uint32_t)(c->stat[0][i] / 5) & 0xFFu);
        BytePut8(B(e + 2), (uint32_t)(c->stat[1][i] / 5) & 0xFFu);
        BytePut8(B(e + 3), (uint32_t)(c->stat[3][i] / 5) & 0xFFu);
        BytePut8(B(e + 4), (uint32_t)(c->stat[2][i] / 5) & 0xFFu);
    }
    for (i = 0; i < 3; i++)
        BytePut8(B(BUF(PP_NV_INITIALS) + (uint32_t)i), GVAR(uint8_t, p + PLR_INITIALS + (uint32_t)i));
    for (i = 0; i < 3; i++) {
        uint32_t ch = GVAR(uint8_t, p + PLR_CODE + (uint32_t)i);

        if (i == 0 && P16(p, PLR_CODE_FLAG) != 0)
            ch = (ch + 0x11u) & 0xFFu;
        BytePut8(B(BUF(PP_NV_CODE) + (uint32_t)i), ch);
    }
    BytePutBE32(B(BUF(PP_NV_STAMP)), (uint32_t)ee_read(EE_PP_STAMP));
    for (i = 0; i < (int32_t)PP_NV_RECORD_BYTES; i++)
        nv_write(GVAR(gaddr, frame + 0x10) + (uint32_t)i, GVAR(uint8_t, G_PP_NV_BUF + (uint32_t)i));
    gdl_guest_frame_release();
}

/* 0x80066BB0  NVRAM record n into player `slot`: class (bits 0..3), items,
 * gold, counters, the 16 class levels with their minimum experience and one
 * play each, the statistics, initials and code (a code with the +0x11 mark is
 * stored back without it).  Original quirks kept: only classes 0..7 get the
 * items, and record +0x214 always ends 0 (the code loop clears it again for
 * characters 2 and 3). */
void PassportNvLoad(int32_t n, int32_t slot)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr p = player_at(slot);
    gaddr src = nv_record(n);
    PassportClasses *c;
    uint32_t v;
    int32_t i;

    gdl_guest_frame(0x38);
    c = GPTR(PassportClasses, G_PP_CLASSES + (uint32_t)P32(p, PLR_INDEX) * 0x140u);
    for (i = 0; i < (int32_t)PP_NV_RECORD_BYTES; i++)
        GVAR(uint8_t, G_PP_NV_BUF + (uint32_t)i) = gdl_hw_read8(src + (uint32_t)i);
    v = ByteGet8(B(BUF(0x00))) & 0xFu;
    P32(p, PLR_CHAR4) = (int32_t)v;
    P32(p, PLR_CHARACTER) = (int32_t)v;
    P32(p, PLR_ITEMS) = (int32_t)(ByteGet8(B(BUF(0x01))) & 0xFFu);
    v = ByteGet8(B(BUF(0x00)));
    P32(p, PLR_ITEMS) = (int32_t)((uint32_t)P32(p, PLR_ITEMS) | (v & 0xF0u) << 4);
    P32(p, PLR_GOLD) = (int32_t)((ByteGetBE16(B(BUF(0x02))) & 0xFFFFu) * 10u);
    P32(p, PLR_7B8) = (int32_t)(ByteGetBE16(B(BUF(0x04))) & 0x1FFFu);
    P32(p, PLR_ITEMS_ALL) = (int32_t)(ByteGet8(B(BUF(0x06))) & 0xFFu);
    for (i = 0; i < 8; i++)
        c->items[i] = GVAR(uint16_t, p + PLR_ITEMS);
    P32(p, PLR_1C0) = (int32_t)(ByteGetBE24(B(BUF(0x07))) * 60u);
    P32(p, PLR_1BC) = (int32_t)(ByteGetBE16(B(BUF(0x0A))) & 0xFFFFu);
    P32(p, PLR_1CC) = (int32_t)(ByteGetBE16(B(BUF(0x0C))) & 0xFFFFu);
    P32(p, PLR_1CC + 4) = (int32_t)(ByteGetBE16(B(BUF(0x0E))) & 0xFFFFu);
    P32(p, PLR_1CC + 8) = (int32_t)(ByteGetBE16(B(BUF(0x10))) & 0xFFFFu);
    P16(p, PLR_GARM) = (int16_t)ByteGetBE16(B(BUF(0x12)));
    P16(p, PLR_SKORNE) = (int16_t)ByteGetBE16(B(BUF(0x14)));
    for (i = 0; i < PP_CLASSES; i++) {
        gaddr e = BUF(PP_NV_CLASSES) + (uint32_t)i * 5u;
        uint32_t lv = ByteGet8(B(e)) & 0xFFu;

        c->level[i] = (int16_t)lv;
        c->xp[i] = LevelXp((int32_t)lv);
        c->plays[i] = 1;
        c->stat[0][i] = (int16_t)(int32_t)(float)(int32_t)((ByteGet8(B(e + 1)) & 0xFFu) * 5u);
        c->stat[1][i] = (int16_t)(int32_t)(float)(int32_t)((ByteGet8(B(e + 2)) & 0xFFu) * 5u);
        c->stat[3][i] = (int16_t)(int32_t)(float)(int32_t)((ByteGet8(B(e + 3)) & 0xFFu) * 5u);
        c->stat[2][i] = (int16_t)(int32_t)(float)(int32_t)((ByteGet8(B(e + 4)) & 0xFFu) * 5u);
    }
    for (i = 0; i < 3; i++)
        GVAR(uint8_t, p + PLR_INITIALS + (uint32_t)i) = (uint8_t)ByteGet8(B(BUF(PP_NV_INITIALS) + (uint32_t)i));
    for (i = 0; i < 3; i++) {
        GVAR(uint8_t, p + PLR_CODE + (uint32_t)i) = (uint8_t)ByteGet8(B(BUF(PP_NV_CODE) + (uint32_t)i));
        if (i != 0)
            P16(p, PLR_CODE_FLAG) = 0;
        else if (P8(p, PLR_CODE) < 0x3A)
            P16(p, PLR_CODE_FLAG) = 0;
        else {
            uint8_t ch = GVAR(uint8_t, p + PLR_CODE);

            P16(p, PLR_CODE_FLAG) = 1;
            GVAR(uint8_t, p + PLR_CODE) = (uint8_t)(ch - 0x11u);
        }
    }
    PassportClassFetch(p, 0);
    PassportItemsGet(p);
    {
        int32_t gold = P32(p, PLR_GOLD), a = P32(p, PLR_1CC), b = P32(p, PLR_1CC + 4);

        P32(p, PLR_774) = 0;
        P32(p, PLR_778) = 0;
        P32(p, PLR_1E4) = gold;
        P32(p, PLR_1E8) = a;
        P32(p, PLR_1EC) = b;
    }
    gdl_guest_frame_release();
}

/* 0x80066F68  Keep the player's passport in the NVRAM: over its own record,
 * else in a new one while there is room (EEPROM 0x4C + 1), else over the
 * record PassportNvOldest picks (none: not kept). */
void PassportNvSave(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t n;
    saved_width sw; /* fp comes back sign-extended iff PassportNvStore (it saves fp) ran */

    saved_width_begin(&sw, 0x40000000u);
    gdl_guest_frame(0x18);
    n = PassportNvFind(player + PLR_INITIALS, player + PLR_CODE);
    if (n < 0) {
        n = ee_read(EE_PP_NV_COUNT);
        if (n < PP_NV_CAPACITY) {
            PassportNvStore(n, P32(player, PLR_INDEX));
            saved_width_sext(&sw, 0x40000000u);
            gdl_call_i4(FN_PP_EE_ADD, EE_PP_NV_COUNT, 1, 0, 0);
            saved_width_end(&sw);
            gdl_guest_frame_release();
            return;
        }
        n = PassportNvOldest(player);
        if (n < 0) {
            saved_width_end(&sw);
            gdl_guest_frame_release();
            return;
        }
    }
    PassportNvStore(n, P32(player, PLR_INDEX));
    saved_width_sext(&sw, 0x40000000u);
    saved_width_end(&sw);
    gdl_guest_frame_release();
}

/* 0x80066FF0  Start-up: when the NVRAM carries the magic, every passport in
 * it is put back on the disk through player record 0 (into its own entry when
 * the index has it, else a new one), then the default characters of every
 * letter are created.  Returns the passports restored, -1 without the magic. */
int32_t PassportNvRestore(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr p = G_PLAYERS;
    int32_t count, restored = 0, n, i, letter;

    gdl_guest_frame(0x30);
    count = ee_read(EE_PP_NV_COUNT);
    for (i = 0; i < 4; i++)
        if (gdl_hw_read8(PP_NV_MAGIC + (uint32_t)i) != GVAR(uint8_t, STR_PP_NV_MAGIC + (uint32_t)i)) {
            gdl_guest_frame_release();
            return -1;
        }
    P32(p, PLR_INDEX) = 0;
    P32(player_at(3), PLR_STATE) = 0;
    P32(player_at(2), PLR_STATE) = 0;
    P32(player_at(1), PLR_STATE) = 0;
    for (n = 0; n < count; n++) {
        int32_t e;

        PassportNvLoad(n, 0);
        if (P8(p, PLR_INITIALS) < 0x30)
            continue;
        PassportIndexLoad(0, P8(p, PLR_INITIALS));
        e = PassportEntryFind(0);
        PP_ENTRY(0) = e;
        if (e >= 0) {
            P16(p, PLR_CODE_FLAG) = (e & 0x10000) ? 1 : 0;
            e = GVAR(uint16_t, G_PP_ENTRY);
            PP_ENTRY(0) = e;
            PassportBlockLoad(0, e);
            PassportPlayerSave(p, 0);
        } else {
            P16(p, PLR_CODE_FLAG) = 0;
            PassportEntryNewKeep(p);
        }
        restored++;
    }
    for (i = 0, letter = 'A'; i < 27; i++, letter++) {
        if (i == 26)
            letter = '_';
        PassportIndexLoad(0, (int8_t)letter);
        PassportDefaultsCreate((int8_t)letter);
        gdl_hw_write8(0xA4207000u, 0);
    }
    gdl_guest_frame_release();
    return restored;
}

/* 0x80067198  Empty NVRAM copy: EEPROM 0x4C = 0 and the magic "pas4". */
void PassportNvFormat(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int i;

    gdl_guest_frame(0x20);
    gdl_call_i4(FN_PP_EE_WRITE, EE_PP_NV_COUNT, 0, 0, 0);
    for (i = 0; i < 4; i++)
        nv_write(PP_NV_MAGIC + (uint32_t)i, (uint32_t)(int32_t)GVAR(int8_t, STR_PP_NV_MAGIC + (uint32_t)i));
    gdl_guest_frame_release();
}
