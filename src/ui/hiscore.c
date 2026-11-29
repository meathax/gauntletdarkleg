/* Module "hiscore" (0x8006194C .. 0x80063640): the Heroes and Legends
 * high-score tables, their attract-mode screens, the table-reset EEPROM
 * counters, and the byte packers / checksum / copy helpers of the passport
 * records.  See hiscore.h. */
#include "gdl_fp.h"
#include "hiscore.h"
#include "text.h"
#include "engine/mb_tree.h"
#include "libc/gdl_libc.h"
#include "game/frame_misc.h" /* G_PLAYERS */
#include "game/gdl_game.h"   /* G_GAME_TIME */

#define BLIT(a) GPTR(MBBlit, a)
#define HERO(i) (GPTR(HiscoreEntry, G_HS_HERO) + (i))
#define LEGEND(i) (GPTR(HiscoreEntry, G_HS_LEGEND) + (i))
#define SLOT(base, i) GVAR(gaddr, (base) + (uint32_t)(i) * 4u)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

static gaddr player_record(int32_t player) { return G_PLAYERS + (uint32_t)player * HS_PLAYER_STRIDE; }

static void entry_copy(HiscoreEntry *dst, const HiscoreEntry *src)
{
    const uint32_t *s = (const uint32_t *)src;
    uint32_t *d = (uint32_t *)dst;

    d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
}

static void ee_write(uint32_t record, uint32_t value) { gdl_call_i4(FN_HS_EE_WRITE, record, value, 0, 0); }

/* sprintf(buf, fmt, arg) of the original (guest code) */
static void hs_sprintf(gaddr buf, gaddr fmt, uint32_t arg) { gdl_call_i4(FN_HS_SPRINTF, buf, fmt, arg, 0); }

/* sprintf(buf, "%c%c%c", the three initials) inside a frame: the third one is a stack argument */
static void hs_sprintf_initials(gaddr buf, const HiscoreEntry *e)
{
    gdl_guest_regs r = { { buf, STR_HS_3C, (uint32_t)(int32_t)e->initials[0], (uint32_t)(int32_t)e->initials[1] } };

    r.stack[0] = (uint32_t)(int32_t)e->initials[2];
    r.stack_words = 1;
    gdl_guest_call(FN_HS_SPRINTF, &r);
}

/* The text calls take their trailing arguments from the stack argument area of the caller's frame; the
 * original writes them there and the printf of TextPrintf / TextPrintfScaled reads on from that area, so the
 * same words are written here. */
static void print_scaled(gaddr frame, int32_t x, int32_t y, uint32_t font, uint32_t colour, float scale, gaddr fmt)
{
    GVAR(uint32_t, frame + 0x10) = gdl_fbits(scale);
    GVAR(gaddr, frame + 0x14) = fmt;
    TextPrintfScaled(x, y, font, colour, scale, fmt);
}

static void print_plain(gaddr frame, int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt)
{
    GVAR(gaddr, frame + 0x10) = fmt;
    TextPrintf(x, y, font, colour, fmt);
}

static void draw_title(gaddr frame, int32_t msg)
{
    GVAR(int32_t, frame + 0x10) = msg;
    GVAR(int32_t, frame + 0x14) = 0;
    DrawStringText(-0x100, 0x10, 6, 0xBFEC38u, msg, 0);
}

/* 0x8006194C  Build the 13-character code "III-XXXX-XXXX" for a player: the
 * initials (a character that is not A..Z becomes '_', and '2' in the text
 * that is encoded), a dash, and the code frame_misc_80061748 makes from the
 * board serial number, bits 8..15 of EEPROM record 0x4D and "GAUNT" + the
 * initials.  Record 0x4D is advanced by 0x100 on every call. */
void HiscoreMakeCode(gaddr out, gaddr player)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    char *initials = GPTR(char, frame + 0x10); /* char[5] */
    char *text = GPTR(char, frame + 0x18);     /* char[9]: "GAUNT" + three letters */
    int32_t serial = (int32_t)(gdl_call_i4(FN_HS_EE_READ, EE_CODE_SERIAL, 0, 0, 0) & 0xFF00u) >> 8;
    int i;

    gdl_call_i4(FN_HS_EE_ADD, EE_CODE_SERIAL, 0x100, 0, 0);
    gdl_strncpy(text, GPTR(char, STR_HS_GAUNT), 5);
    gdl_strncpy(initials, GPTR(char, player + PLR_HS_INITIALS), 3);
    initials[4] = 0;
    for (i = 0; i < 3; i++) {
        uint8_t c = (uint8_t)initials[i];

        if ((uint32_t)c - 'A' < 26u) {
            text[5 + i] = (char)c;
        } else {
            initials[i] = '_';
            text[5 + i] = '2';
        }
    }
    text[8] = 0;
    gdl_strncpy(GPTR(char, out), initials, 3);
    GPTR(char, out)[3] = '-';
    gdl_call_i4(FN_HS_SCRAMBLE, out + 4, frame + 0x18, (uint32_t)serial, 0);
    gdl_guest_frame_release();
}

/* 0x80061A48  Read both tables from the disk (/hstable/hstable_e.rom and
 * hstable_j.rom, 0x3C0 bytes each). */
void HiscoreTablesRead(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_call_i4(FN_HS_FILE_READ, STR_HS_DIR, STR_HS_FILE_HERO, HS_TABLE_BYTES, G_HS_HERO);
    gdl_call_i4(FN_HS_FILE_READ, STR_HS_DIR, STR_HS_FILE_LEGEND, HS_TABLE_BYTES, G_HS_LEGEND);
}

/* 0x80061AA4  Write both tables to the disk. */
void HiscoreTablesWrite(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_call_i4(FN_HS_FILE_WRITE, STR_HS_DIR, STR_HS_FILE_HERO, HS_TABLE_BYTES, G_HS_HERO);
    gdl_call_i4(FN_HS_FILE_WRITE, STR_HS_DIR, STR_HS_FILE_LEGEND, HS_TABLE_BYTES, G_HS_LEGEND);
}

/* 0x80061B00  Start-up (GameInit): read the tables; when a clear is
 * requested (G_MAIN_OPTIONS bit 0x20000000) or due (HiscoreClearDue), reset the
 * two EEPROM counters, drop the request (and store the flags in EEPROM record
 * 0x1E) and restore both tables to their defaults; otherwise restore only a
 * table whose header is not "H002" / "L002".  The tables are then written
 * back. */
void HiscoreInit(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int hero_reset, legend_reset;
    uint32_t i;

    HiscoreTablesRead();
    if ((GVAR(uint32_t, G_MAIN_OPTIONS) & 0x20000000u) != 0 || HiscoreClearDue() != 0) {
        uint32_t flags;

        hero_reset = 1;
        HiscoreCountAReset();
        HiscoreCountBReset();
        flags = GVAR(uint32_t, G_MAIN_OPTIONS) & ~0x20000000u;
        GVAR(uint32_t, G_MAIN_OPTIONS) = flags;
        ee_write(EE_CLEAR_FLAGS, flags);
        legend_reset = 1;
    } else {
        hero_reset = gdl_strncmp(GPTR(char, G_HS_HERO), GPTR(char, STR_HS_MAGIC_HERO), 4) != 0;
        legend_reset = gdl_strncmp(GPTR(char, G_HS_LEGEND), GPTR(char, STR_HS_MAGIC_LEGEND), 4) != 0;
    }
    if (hero_reset)
        for (i = 0; i < 2; i++)
            entry_copy(HERO(i), GPTR(HiscoreEntry, G_HS_HERO_DEFAULT) + i);
    if (legend_reset)
        for (i = 0; i < 14; i++)
            entry_copy(LEGEND(i), GPTR(HiscoreEntry, G_HS_LEGEND_DEFAULT) + i);
    HiscoreTablesWrite();
}

/* Remove the entry of the player (same initials and code) from a table: the
 * ranks below move up one place and the last rank is emptied.  Only the
 * first such entry. */
static void table_remove_player(HiscoreEntry *t, gaddr p)
{
    uint32_t i, k;

    for (i = 1; i < HS_ENTRIES; i++) {
        if (t[i].initials[0] == 0)
            return;
        if (gdl_strncmp(t[i].initials, GPTR(char, p + PLR_HS_INITIALS), 3) != 0)
            continue;
        if (gdl_strncmp(t[i].code, GPTR(char, p + PLR_HS_CODE), 3) != 0)
            continue;
        for (k = i; k < HS_ENTRIES - 1; k++)
            entry_copy(&t[k], &t[k + 1]);
        t[HS_ENTRIES - 1].initials[0] = 0;
        return;
    }
}

/* Make room at rank `pos`: ranks pos..58 move down one place (rank 59 is lost). */
static void table_open(HiscoreEntry *t, int32_t pos)
{
    int32_t k;

    for (k = HS_ENTRIES - 1; pos < k; k--)
        entry_copy(&t[k], &t[k - 1]);
}

static void entry_set_name(HiscoreEntry *e, gaddr p)
{
    gdl_strncpy(e->initials, GPTR(char, p + PLR_HS_INITIALS), 3);
    e->initials[3] = 0;
    gdl_strncpy(e->code, GPTR(char, p + PLR_HS_CODE), 3);
    e->code[3] = 0;
}

/* 0x80061C84  Enter a player in the Heroes table, unless it has no Garm and
 * no Skorne kill or is barred (+0xD0): its old entry is removed, the new one
 * goes in front of the first rank with fewer Garm kills, or as many Garm
 * kills and no more Skorne kills (rank 59 at most), and the tables are
 * written to the disk. */
void HiscoreHeroAdd(int32_t player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr p = player_record(player);
    int16_t skorne = GVAR(int16_t, p + PLR_HS_SKORNE);
    int16_t garm = GVAR(int16_t, p + PLR_HS_GARM);
    HiscoreEntry *t = HERO(0);
    HiscoreEntry *e;
    uint32_t pos;

    if (skorne == 0 && garm == 0)
        return;
    if (GVAR(int32_t, p + PLR_HS_BARRED) != 0)
        return;
    table_remove_player(t, p);
    for (pos = 1; pos < HS_ENTRIES - 1; pos++) {
        e = &t[pos];
        if (e->initials[0] == 0 || e->key_a < garm)
            break;
        if (garm == e->key_a && !(skorne < e->key_b))
            break;
    }
    table_open(t, (int32_t)pos);
    e = &t[pos];
    entry_set_name(e, p);
    e->key_a = garm;
    e->key_b = skorne;
    *(uint16_t *)&e->extra = GVAR(uint16_t, p + PLR_HS_CLASS);
    HiscoreTablesWrite();
}

/* 0x80061F04  Enter a player in the Legends table, unless none of its classes
 * reached level 99 or it is barred (+0xD0; both return -1): its old entry is
 * removed, the new one goes in front of the first rank with fewer classes at
 * level 99, or as many and no more experience (rank 59 at most), the tables
 * are written to the disk and the rank is returned. */
int32_t HiscoreLegendAdd(int32_t player)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr p = player_record(player);
    int32_t count = (int32_t)gdl_call_i4(FN_PP_CLASSES_99, (uint32_t)player, frame + 0x10, 0, 0);
    uint32_t xp = gdl_call_i4(FN_PP_TOTAL_XP, (uint32_t)player, 0, 0, 0);
    HiscoreEntry *t = LEGEND(0);
    HiscoreEntry *e;
    uint32_t pos;

    if (count == 0 || GVAR(int32_t, p + PLR_HS_BARRED) != 0) {
        gdl_guest_frame_release();
        return -1;
    }
    table_remove_player(t, p);
    for (pos = 1; pos < HS_ENTRIES - 1; pos++) {
        e = &t[pos];
        if (e->initials[0] == 0 || e->key_b < count)
            break;
        if (count == e->key_b && !(xp < e->extra))
            break;
    }
    table_open(t, (int32_t)pos);
    e = &t[pos];
    entry_set_name(e, p);
    e->key_b = (int16_t)count;
    e->extra = xp;
    e->key_a = (int16_t)GVAR(uint16_t, frame + 0x10); /* mask of the classes at level 99 */
    HiscoreTablesWrite();
    gdl_guest_frame_release();
    return (int32_t)pos;
}

/* 0x80062158  Enter a player in both tables; returns the Legends rank (-1: not entered). */
int32_t HiscoreAddPlayer(int32_t player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    HiscoreHeroAdd(player);
    return HiscoreLegendAdd(player);
}

static uint32_t table_count(const HiscoreEntry *t)
{
    uint32_t i = 1;

    while (t[i].initials[0] != 0) {
        i++;
        if (i >= HS_ENTRIES)
            break;
    }
    return i - 1;
}

/* 0x80062184  Number of ranks in the Heroes table (0..59). */
uint32_t HiscoreHeroCount(void) { return table_count(HERO(0)); }

/* 0x800621B8  Number of ranks in the Legends table (0..59). */
uint32_t HiscoreLegendCount(void) { return table_count(LEGEND(0)); }

/* 0x800621EC  Set up a high-score screen for `duration` seconds and return
 * its mode.  mode < 0: the mode that is due (G_HS_NEXT_MODE); Heroes with an
 * empty Heroes table becomes Legends.  Loads the atree "hiscore/heros" or
 * "hiscore/legends" and creates, hidden: four backgrounds, per row two
 * panels and sixteen class faces (Heroes: the first face is the big one at
 * the left, 48x48) and on the Heroes screen ten Garm and ten Skorne skulls,
 * plus the two scroll arrows. */
int32_t HiscoreScreenLoad(int32_t mode, float duration)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x88);
    gaddr buf = frame + 0x10; /* char[0x20] */
    gaddr name, b;
    int32_t i, row, k;

    if (mode < 0)
        mode = GVAR(int32_t, G_HS_NEXT_MODE);
    if (mode == 0)
        mode = HERO(1)->initials[0] == 0;
    GVAR(int32_t, frame + 0x88) = mode; /* the original keeps the mode in its caller's home slot of a0 */
    name = G_HS_MODE_NAMES + (uint32_t)mode * 8u;

    hs_sprintf(buf, STR_HS_ATREE, name);
    gdl_call_i4(FN_HS_ATREE_LOAD, buf, 0, 1, 0xFFFFFFFFu);

    for (i = 0; i < 4; i++) {
        hs_sprintf(buf, STR_HS_BG, (uint32_t)i);
        b = MBAddBlitByName(buf, (int16_t)GVAR(int32_t, G_HS_BG_POS + (uint32_t)i * 8u),
                            GVAR(int32_t, G_HS_BG_POS + (uint32_t)i * 8u + 4u));
        SLOT(G_HS_BG, i) = b;
        BLIT(b)->z = 255.0f;
    }

    for (row = 0; row < HS_ROWS; row++) {
        int32_t y = 0x40 + 0x40 * row;
        int32_t panel_y = -0x40 - 0x40 * row;
        gaddr panels = G_HS_PANELS + (uint32_t)row * 8u;
        gaddr faces = G_HS_FACES + (uint32_t)row * 0x40u;

        hs_sprintf(buf, STR_HS_PANEL_L, name);
        b = MBAddBlitByName(buf, 0, panel_y);
        SLOT(panels, 0) = b;
        BLIT(b)->hidden = 1;
        BLIT(SLOT(panels, 0))->z = 128.0f;
        hs_sprintf(buf, STR_HS_PANEL_R, name);
        b = MBAddBlitByName(buf, 0x100, panel_y);
        SLOT(panels, 1) = b;
        BLIT(b)->hidden = 1;
        BLIT(SLOT(panels, 1))->z = 128.0f;

        for (k = 0; k < HS_FACES; k++) {
            int32_t x, fy;

            if (mode == 0 && k == 0) {
                x = 0x20;
                fy = y + 6;
            } else if (k < 8) {
                x = 0x80 + 0x30 * k;
                fy = y + 8;
            } else {
                x = 0x88 + 0x30 * (k - 8);
                fy = y + 0x18;
            }
            hs_sprintf(buf, STR_HS_FACE, G_HS_CLASS_CODES + (uint32_t)k * 4u);
            b = MBAddBlitByName(buf, (int16_t)x, -fy);
            SLOT(faces, k) = b;
            BLIT(b)->hidden = 1;
            BLIT(SLOT(faces, k))->z = 16.0f;
            if (mode == 0 && k == 0) {
                BLIT(SLOT(faces, 0))->width = 0x30;
                BLIT(SLOT(faces, 0))->height = 0x30;
            }
        }

        if (mode == 0) {
            for (k = 0; k < HS_SKULLS; k++) {
                gaddr garm = G_HS_GARM_SKULLS + (uint32_t)row * 0x28u + (uint32_t)k * 4u;
                gaddr skorne = G_HS_SKORNE_SKULLS + (uint32_t)row * 0x28u + (uint32_t)k * 4u;
                int16_t x = (int16_t)(0x100 + 0x18 * k);

                b = MBAddBlitByName(STR_HS_GARM_SKULL, x, -(y + 8));
                GVAR(gaddr, garm) = b;
                BLIT(b)->hidden = 1;
                BLIT(GVAR(gaddr, garm))->z = 16.0f;
                b = MBAddBlitByName(STR_HS_SKORN_SKULL, x, -(y + 0x20));
                GVAR(gaddr, skorne) = b;
                BLIT(b)->hidden = 1;
                BLIT(GVAR(gaddr, skorne))->z = 16.0f;
            }
        }
    }

    GVAR(gaddr, G_HS_MORE_UP) = MBAddBlitByName(STR_HS_MORE_UP, 0x1C0, -0x3C);
    GVAR(gaddr, G_HS_MORE_DOWN) = MBAddBlitByName(STR_HS_MORE_DOWN, 0x1C0, 0x24);
    GVAR(int32_t, G_HS_MODE) = mode;
    GVAR(int32_t, G_HS_ACTIVE) = 1;
    GVAR(float, G_HS_TIMEOUT) = GVAR(float, G_GAME_TIME) + duration;
    if (mode == HS_MODE_HEROES)
        GVAR(int32_t, G_HS_COUNT) = (int32_t)HiscoreHeroCount();
    else if (mode == HS_MODE_LEGENDS)
        GVAR(int32_t, G_HS_COUNT) = (int32_t)HiscoreLegendCount();
    gdl_guest_frame_release();
    return mode;
}

/* Rank of the player's entry (the last one with its initials and code), -1
 * when absent; it becomes the highlighted rank, the list scrolls to show it
 * as the fourth row, and the screen is kept up for at least 5 more seconds. */
static int32_t table_find(const HiscoreEntry *t, int32_t player)
{
    gaddr p = player_record(player);
    int32_t top;
    uint32_t i;

    GVAR(int32_t, G_HS_HIGHLIGHT) = -1;
    for (i = 1; i < HS_ENTRIES; i++) {
        if (t[i].initials[0] == 0)
            break;
        if (gdl_strncmp(t[i].initials, GPTR(char, p + PLR_HS_INITIALS), 3) != 0)
            continue;
        if (gdl_strncmp(t[i].code, GPTR(char, p + PLR_HS_CODE), 3) == 0)
            GVAR(int32_t, G_HS_HIGHLIGHT) = (int32_t)i;
    }
    top = GVAR(int32_t, G_HS_HIGHLIGHT) - 3;
    GVAR(int32_t, G_HS_TOP) = top;
    if (top < 0)
        GVAR(int32_t, G_HS_TOP) = 0;
    return GVAR(int32_t, G_HS_HIGHLIGHT);
}

static void keep_up(float seconds)
{
    if (GVAR(float, G_HS_TIMEOUT) < GVAR(float, G_GAME_TIME) + seconds)
        GVAR(float, G_HS_TIMEOUT) = GVAR(float, G_GAME_TIME) + seconds;
}

/* 0x80062658  Look the player up in the Heroes table (no callers); the next screen is Heroes. */
int32_t HiscoreHeroFind(int32_t player)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t rank = table_find(HERO(0), player);

    GVAR(int32_t, G_HS_NEXT_MODE) = HS_MODE_HEROES;
    keep_up(5.0f);
    GVAR(int32_t, G_HS_ACTIVE) = 1;
    return rank;
}

/* 0x80062790  Look the player up in the Legends table; the next screen is Legends. */
int32_t HiscoreLegendFind(int32_t player)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t rank = table_find(LEGEND(0), player);

    GVAR(int32_t, G_HS_NEXT_MODE) = HS_MODE_LEGENDS;
    keep_up(5.0f);
    GVAR(int32_t, G_HS_ACTIVE) = 1;
    return rank;
}

/* Hide the blits of rows row..4. */
static void hide_rows(int32_t row, int faces_all)
{
    int32_t k;

    for (; row < HS_ROWS; row++) {
        BLIT(SLOT(G_HS_PANELS, row * 2))->hidden = 1;
        BLIT(SLOT(G_HS_PANELS, row * 2 + 1))->hidden = 1;
        for (k = 0; k < (faces_all ? HS_FACES : 1); k++)
            BLIT(SLOT(G_HS_FACES, row * HS_FACES + k))->hidden = 1;
        for (k = 0; k < HS_SKULLS; k++) {
            BLIT(SLOT(G_HS_GARM_SKULLS, row * HS_SKULLS + k))->hidden = 1;
            BLIT(SLOT(G_HS_SKORNE_SKULLS, row * HS_SKULLS + k))->hidden = 1;
        }
    }
}

/* 0x800628C8  Draw the Heroes screen: title, then five rows from rank
 * G_HS_TOP + 1: rank number, initials, class face, "Garm" and "Skorne" with
 * one skull per kill (ten at most).  Rows past the end of the table are
 * hidden. */
void HiscoreHeroDraw(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr buf = frame + 0x18; /* char[0x20] */
    float scale = from_bits(0x3F2AC083u); /* 0.667 */
    int32_t row, k;

    draw_title(frame, HS_MSG_HEROES_TITLE);
    for (row = 0; row < HS_ROWS; row++) {
        int32_t rank = GVAR(int32_t, G_HS_TOP) + row + 1;
        HiscoreEntry *e = GPTR(HiscoreEntry, G_HS_HERO + (uint32_t)rank * 16u);
        int32_t dy = 0x40 * row;
        gaddr face = G_HS_FACES + (uint32_t)row * 0x40u;

        if (e->initials[0] == 0)
            break;
        BLIT(SLOT(G_HS_PANELS, row * 2))->hidden = 0;
        BLIT(SLOT(G_HS_PANELS, row * 2 + 1))->hidden = 0;
        hs_sprintf(buf, STR_HS_PCT_D, (uint32_t)rank);
        print_scaled(frame, -0x10, 0x55 + dy, 7, 0xFFFFFFu, scale, buf);
        hs_sprintf_initials(buf, e);
        print_plain(frame, -0x76, 0x52 + dy, 7, 0xFFFFFFu, buf);
        BLIT(GVAR(gaddr, face))->hidden = 0;
        hs_sprintf(buf, STR_HS_FACE, G_HS_CLASS_CODES + (uint32_t)(int32_t)*(int16_t *)&e->extra * 4u);
        MBBlitSetTextureByName(GVAR(gaddr, face), buf);
        print_scaled(frame, 0xA4, 0x48 + dy, 6, 0xFFFFFFu, scale, STR_HS_GARM);
        print_scaled(frame, 0xA4, 0x60 + dy, 6, 0xFFFFFFu, scale, STR_HS_SKORNE);
        for (k = 0; k < HS_SKULLS; k++) {
            BLIT(SLOT(G_HS_GARM_SKULLS, row * HS_SKULLS + k))->hidden = k < e->key_a ? 0 : 1;
            BLIT(SLOT(G_HS_SKORNE_SKULLS, row * HS_SKULLS + k))->hidden = k < e->key_b ? 0 : 1;
        }
    }
    hide_rows(row, 0);
    gdl_guest_frame_release();
}

/* 0x80062C14  Draw the Legends screen: title, then five rows from rank
 * G_HS_TOP + 1: rank number, initials, "XP:" and the experience (the
 * highlighted rank blinks with bit 0x100 of the millisecond clock), and the
 * sixteen class boxes: the class face for a class at level 99, an empty box
 * otherwise.  Rows past the end of the table are hidden, with the skull
 * blits of the Heroes screen (stale pointers on this screen). */
void HiscoreLegendDraw(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
    gaddr buf = frame + 0x18; /* char[0x20] */
    int32_t row, k;

    draw_title(frame, HS_MSG_LEGENDS_TITLE);
    for (row = 0; row < HS_ROWS; row++) {
        int32_t rank = GVAR(int32_t, G_HS_TOP) + row + 1;
        HiscoreEntry *e = GPTR(HiscoreEntry, G_HS_LEGEND + (uint32_t)rank * 16u);
        int32_t dy = 0x40 * row;

        if (e->initials[0] == 0)
            break;
        BLIT(SLOT(G_HS_PANELS, row * 2))->hidden = 0;
        BLIT(SLOT(G_HS_PANELS, row * 2 + 1))->hidden = 0;
        if (rank != GVAR(int32_t, G_HS_HIGHLIGHT) || (GVAR(uint32_t, G_GAME_TIME_MS) & 0x100u) != 0) {
            hs_sprintf(buf, STR_HS_PCT_D, (uint32_t)rank);
            print_scaled(frame, -0x10, 0x4E + dy, 7, 0xFFFFFFu, from_bits(0x3F2AC083u), buf); /* 0.667 */
            hs_sprintf_initials(buf, e);
            print_plain(frame, -0x4A, 0x4A + dy, 7, 0xFFFFFFu, buf);
            print_scaled(frame, 4, 0x6C + dy, 7, 0xFF0000u, 0.5f, STR_HS_XP);
            hs_sprintf(buf, STR_HS_PCT_D, e->extra);
            print_scaled(frame, 0x28, 0x6C + dy, 8, 0xFF0000u, 1.25f, buf);
        }
        for (k = 0; k < HS_FACES; k++) {
            gaddr face = G_HS_FACES + (uint32_t)row * 0x40u + (uint32_t)k * 4u;

            if (((int32_t)(uint16_t)e->key_a >> k & 1) != 0) {
                hs_sprintf(buf, STR_HS_FACE, G_HS_CLASS_CODES + (uint32_t)k * 4u);
                MBBlitSetTextureByName(GVAR(gaddr, face), buf);
                BLIT(GVAR(gaddr, face))->hidden = 0;
                BLIT(GVAR(gaddr, face))->z = 16.0f;
            } else {
                MBBlitSetTextureByName(GVAR(gaddr, face), STR_HS_EMPTY_BOX);
                BLIT(GVAR(gaddr, face))->hidden = 0;
                BLIT(GVAR(gaddr, face))->z = k < 8 ? 64.0f : 96.0f;
            }
        }
    }
    hide_rows(row, 1);
    gdl_guest_frame_release();
}

/* 0x80062FCC  Per-frame update of a high-score screen: switch 0x8 scrolls
 * down and 0x2 up one rank (and keeps the screen up for at least 3 more
 * seconds), the scroll position is limited to 0..count-5, the arrows show
 * whether there is more above or below, the screen is drawn.  Returns 1 when
 * the screen is over: no screen is up, or `finish` is set or the time is up
 * (then the next mode is due, nothing is highlighted and the screen ends). */
int32_t HiscoreScreenUpdate(int32_t finish)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t edges = GVAR(uint32_t, G_SWITCH_EDGES);
    int32_t step = 0;
    int32_t last;

    if ((edges & 0x8u) != 0) {
        step = 1;
        keep_up(3.0f);
    } else if ((edges & 0x2u) != 0) {
        step = -1;
        keep_up(3.0f);
    }
    GVAR(int32_t, G_HS_TOP) = GVAR(int32_t, G_HS_TOP) + step;
    last = GVAR(int32_t, G_HS_COUNT) - HS_ROWS;
    if (last < GVAR(int32_t, G_HS_TOP))
        GVAR(int32_t, G_HS_TOP) = last;
    if (GVAR(int32_t, G_HS_TOP) < 0)
        GVAR(int32_t, G_HS_TOP) = 0;
    BLIT(GVAR(gaddr, G_HS_MORE_DOWN))->hidden = GVAR(int32_t, G_HS_TOP) < last ? 0 : 1;
    BLIT(GVAR(gaddr, G_HS_MORE_UP))->hidden = GVAR(int32_t, G_HS_TOP) > 0 ? 0 : 1;

    if (GVAR(int32_t, G_HS_MODE) == HS_MODE_HEROES)
        HiscoreHeroDraw();
    else if (GVAR(int32_t, G_HS_MODE) == HS_MODE_LEGENDS)
        HiscoreLegendDraw();

    if (GVAR(int32_t, G_HS_ACTIVE) == 0)
        return 1;
    if (finish == 0 && !(GVAR(float, G_HS_TIMEOUT) <= GVAR(float, G_GAME_TIME)))
        return 0;
    GVAR(int32_t, G_HS_HIGHLIGHT) = -1;
    GVAR(int32_t, G_HS_TOP) = 0;
    GVAR(int32_t, G_HS_NEXT_MODE) = GVAR(int32_t, G_HS_NEXT_MODE) + 1;
    if (!(GVAR(int32_t, G_HS_NEXT_MODE) < 2))
        GVAR(int32_t, G_HS_NEXT_MODE) = 0;
    GVAR(int32_t, G_HS_ACTIVE) = 0;
    return 1;
}

/* 0x80063190  An automatic clear of the tables is due: enabled (G_MAIN_OPTIONS
 * bit 0x40000000) and EEPROM counters 0x1F >= 2000 and 0x20 >= 200. */
int32_t HiscoreClearDue(void)
{
    if ((GVAR(uint32_t, G_MAIN_OPTIONS) & 0x40000000u) == 0)
        return 0;
    if ((int32_t)gdl_call_i4(FN_HS_EE_READ, EE_COUNT_A, 0, 0, 0) < 2000)
        return 0;
    return (int32_t)gdl_call_i4(FN_HS_EE_READ, EE_COUNT_B, 0, 0, 0) >= 200;
}

/* 0x800631E4  Reset EEPROM counter 0x1F. */
void HiscoreCountAReset(void) { ee_write(EE_COUNT_A, 0); }

/* 0x80063204  Reset EEPROM counter 0x20. */
void HiscoreCountBReset(void) { ee_write(EE_COUNT_B, 0); }

/* 0x80063224  Count one on EEPROM counter 0x1F, saturating at 2000 (no callers). */
void HiscoreCountAStep(void)
{
    if ((int32_t)gdl_call_i4(FN_HS_EE_ADD, EE_COUNT_A, 1, 0, 0) > 2000)
        ee_write(EE_COUNT_A, 2000);
}

/* 0x80063258  Count one on EEPROM counter 0x20, saturating at 200 (no callers). */
void HiscoreCountBStep(void)
{
    if ((int32_t)gdl_call_i4(FN_HS_EE_ADD, EE_COUNT_B, 1, 0, 0) > 200)
        ee_write(EE_COUNT_B, 200);
}

/* ---- big-endian byte packers of the passport records ---- */

/* 0x8006328C */
void BytePut8(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; }

/* 0x80063294 */
uint32_t ByteGet8(const uint8_t *p) { return p[0]; }

/* 0x8006329C */
void BytePutBE16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* 0x800632AC */
uint32_t ByteGetBE16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

/* 0x800632C0  BytePutBE16 of the low 16 bits. */
void BytePutBE16u(uint8_t *p, uint32_t v) { BytePutBE16(p, v & 0xFFFFu); }

/* 0x800632DC  Signed 16-bit value. */
int32_t ByteGetBE16s(const uint8_t *p) { return (int16_t)ByteGetBE16(p); }

/* 0x80063300 */
void BytePutBE24(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 16);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)v;
}

/* 0x80063318 */
uint32_t ByteGetBE24(const uint8_t *p) { return ((uint32_t)p[0] << 16) + ((uint32_t)p[1] << 8) | p[2]; }

/* 0x80063338 */
void BytePutBE32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* 0x80063358 */
uint32_t ByteGetBE32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) + ((uint32_t)p[1] << 16) + ((uint32_t)p[2] << 8) | p[3];
}

/* 0x80063384  A float as its 32-bit pattern (no callers). */
void BytePutBEFloat(uint8_t *p, float v) { BytePutBE32(p, gdl_fbits(v)); }

/* 0x800633A0  A float from its 32-bit pattern (no callers). */
float ByteGetBEFloat(const uint8_t *p) { return gdl_bits_float(ByteGetBE32(p)); }

/* 0x800633C0 */
void BytePutBE32s(uint8_t *p, int32_t v) { BytePutBE32(p, (uint32_t)v); }

/* 0x800633DC */
int32_t ByteGetBE32s(const uint8_t *p) { return (int32_t)ByteGetBE32(p); }

/* ---- passport record helpers ---- */

/* 0x800633F8  Sum of the 512 bytes of a slot's block, low 16 bits. */
uint32_t PassportBlockSum(int32_t slot)
{
    const uint8_t *block = GPTR(uint8_t, G_PP_BLOCKS + ((uint32_t)slot << 9));
    uint32_t sum = 0;
    int i;

    for (i = 0; i < 0x200; i++)
        sum += block[i];
    return sum & 0xFFFFu;
}

/* 0x80063434  0 when the checksum stored in the slot's record (big-endian
 * halfword at +9 of entry G_PP_ENTRY[slot], entries of 11 bytes from +8)
 * equals the block sum, -1 otherwise. */
int32_t PassportBlockCheck(int32_t slot)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr entry = G_PP_RECORDS + 8u + (uint32_t)slot * PP_RECORD_BYTES
                + (uint32_t)GVAR(int32_t, G_PP_ENTRY + (uint32_t)slot * 4u) * PP_ENTRY_BYTES;
    uint32_t stored = ByteGetBE16(GPTR(uint8_t, entry + 9u));

    return ((stored ^ PassportBlockSum(slot)) & 0xFFFFu) == 0 ? 0 : -1;
}

/* 0x800634C8  Copy a slot's record (0x2B00 bytes and its three side values)
 * to every other slot with the same identity byte.  (The compiled copy has an
 * unaligned variant as well; the records are always word aligned.) */
void PassportCopyToTwins(int32_t slot)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr src = G_PP_RECORDS + (uint32_t)slot * PP_RECORD_BYTES;
    int32_t t;

    for (t = 0; t < 4; t++) {
        gaddr dst = G_PP_RECORDS + (uint32_t)t * PP_RECORD_BYTES;
        uint32_t k;

        if (t == slot)
            continue;
        if (GVAR(int8_t, G_PP_SLOT_ID + (uint32_t)t) != GVAR(int8_t, G_PP_SLOT_ID + (uint32_t)slot))
            continue;
        for (k = 0; k < PP_RECORD_BYTES; k += 4)
            GVAR(uint32_t, dst + k) = GVAR(uint32_t, src + k);
        GVAR(uint32_t, G_PP_WORD + (uint32_t)t * 4u) = GVAR(uint32_t, G_PP_WORD + (uint32_t)slot * 4u);
        GVAR(uint16_t, G_PP_HALF_A + (uint32_t)t * 2u) = GVAR(uint16_t, G_PP_HALF_A + (uint32_t)slot * 2u);
        GVAR(uint16_t, G_PP_HALF_B + (uint32_t)t * 2u) = GVAR(uint16_t, G_PP_HALF_B + (uint32_t)slot * 2u);
    }
}
