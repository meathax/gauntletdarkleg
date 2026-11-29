/* Module viewers (0x80067B70 .. 0x8006A7E0), part 1: the list helpers of the texture and animation viewers and the sound
 * viewer (the "sound test": a sound index sent to the sound board and played).  The viewers are developer screens: the
 * debug controller (not read in play) steps their selection. */
#include <string.h>
#include "gdl_fp.h"
#include "debug_a.h"

#define G_VW_STEP_LOCK   0x80157BCCu /* int: non-zero while a debug page holds the controller */
#define G_VW_GAME_FLAGS  0x8021CCF0u /* u32: bit 0 hides the viewers */
#define G_VW_TEX_SEL     0x8019EAF0u /* int: kind selector of the texture list */
#define G_VW_TEX_ROWS    0x8019EB40u /* int[]: selected row per list kind (texture viewer) */
#define G_VW_ANIM_SEL    0x8019EAF8u /* int: kind selector of the animation list */
#define G_VW_ANIM_ROWS   0x8019EB80u /* int[]: selected row per list kind (animation viewer) */
#define G_VW_FRAME_SEL   0x8019EC78u /* int: selected row of the frame list */
#define G_VW_SND_BANK    0x8019ECD0u /* int: selected sound bank */
#define G_VW_SND_GROUP   0x8019ECD4u /* int: selected group */
#define G_VW_SND_FLAGS   0x8019ECD8u /* int: low half of the sound id */
#define G_VW_SND_INDEX   0x8019ECDCu /* int: selected entry */
#define G_VW_SND_VOLUME  0x8019ECE8u /* int: volume, 127 */
#define G_VW_SND_PAN     0x8019ECECu /* int: pan, 127 */
#define G_VW_SND_LAST    0x8019ECF0u /* int: last sound number sent to the board, -1 = none */
#define G_VW_SND_HANDLE  0x8019ECF4u /* int: handle of the sound being played, -1 = none */
#define G_VW_SND_PITCH   0x8019ECF8u /* int: pitch */
#define G_VW_SOUNDS      0x8021CDDCu /* gaddr: sound tables (+0x0C: bank records of 9364 bytes) */
#define G_VW_LOADING     0x8021CDD0u /* int: a level is loading */
#define G_VW_LOCK        0x8021CDD4u /* int: 1 while the sound board is being written */

#define FN_VW_ROW_TEXT    0x800C4098u /* game_services_800c4098(selection, column, line, format, ...): one debug list row */
#define FN_VW_TEXTURE_NAME 0x800A6CA0u /* MBTextureNameByIdOrUnknown(id): name of a texture */
#define FN_VW_STRLEN      0x8011C110u /* strlen */
#define FN_VW_IOASIC_SEND 0x800D3224u /* ioasic_800d3224(buffer, count): write halfwords to the sound board */
#define FN_VW_PLAY_SOUND  0x800461A8u /* AudioPlaySound(handle, id | param << 16, volume, 0, pan, pitch) */
#define FN_VW_AUDIO_INIT  0x80044B00u /* AudioInit() */
#define FN_VW_EEPROM_WORD 0x800CAF68u /* eeprom_800caf68(index) */

/* The visible window of a list of `count` rows: all of them when there are fewer than 39, otherwise the 39 rows that end
 * 19 rows below the selected one (at least 39, at most the count).  Returns the first row; *last gets one past the
 * last row. */
static int32_t list_window(int32_t count, int32_t selected, int32_t *last)
{
    int32_t end;

    if (count < 39) {
        *last = count;
        return 0;
    }
    end = selected + 19;
    if (end < 39)
        end = 39;
    if (!(end < count))
        end = count;
    *last = end;
    return end - 39;
}

/* 0x80068310
 * The texture list of the texture viewer: rows of "%04d %s" (index, texture name) from line 3, the selected row of
 * G_VW_TEX_ROWS[G_VW_TEX_SEL] highlighted (selection 0x1800 against 0x1C00).  `view` holds the row count at +100,
 * `high` is the id high half. */
void DebugTextureViewer_helper_8310(gaddr view, uint32_t high)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t count, first, last, row, line = 3;
    uint32_t id_high = high << 16;

    if (DBG_I32(G_VW_STEP_LOCK) != 0)
        return;
    if (DBG_U32(G_VW_GAME_FLAGS) & 1u)
        return;
    count = DBG_I32(view + 100);
    first = list_window(count, DBG_I32(DBG_U32(G_VW_TEX_SEL) * 4u + G_VW_TEX_ROWS), &last);
    for (row = first; row < last; row++) {
        gdl_guest_regs r = { { 0 } };
        uint32_t name = gdl_call_i4(FN_VW_TEXTURE_NAME, ((uint32_t)row & 0xFFFFu) | id_high, 0, 0, 0);
        uint32_t selected = DBG_U32(DBG_U32(G_VW_TEX_SEL) * 4u + G_VW_TEX_ROWS);

        r.a[0] = ((uint32_t)row ^ selected) == 0 ? 0x1800u : 0x1C00u;
        r.a[1] = 1;
        r.a[2] = (uint32_t)line;
        line++;
        r.a[3] = 0x8012C128u;
        r.stack[0] = (uint32_t)row;
        r.stack[1] = name;
        r.stack_words = 2;
        gdl_guest_call(FN_VW_ROW_TEXT, &r);
    }
}

/* 0x80068D48
 * The animation list: the names (36 bytes each, table at +4 of `list`, row count at +0) of the visible rows from line 3 at
 * column 1, the selected row of G_VW_ANIM_ROWS[G_VW_ANIM_SEL] highlighted (selection 0x1800; the length of its
 * name is taken and unused). */
void DebugAnimViewer_helper_8d48(gaddr list)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t count = DBG_I32(list), first, last, row, line = 3;
    uint32_t off;

    if (DBG_I32(G_VW_STEP_LOCK) != 0)
        return;
    if (DBG_U32(G_VW_GAME_FLAGS) & 1u)
        return;
    first = list_window(count, DBG_I32(DBG_U32(G_VW_ANIM_SEL) * 4u + G_VW_ANIM_ROWS), &last);
    if (list == 0 || DBG_U32(list + 4) == 0)
        return;
    row = first;
    if (!(row < last))
        return;
    off = (uint32_t)row * 36u;
    do {
        uint32_t selected = DBG_U32(DBG_U32(G_VW_ANIM_SEL) * 4u + G_VW_ANIM_ROWS);
        gdl_guest_regs r = { { 0 } };

        r.a[1] = 1;
        r.a[2] = (uint32_t)line;
        r.a[3] = DBG_U32(list + 4) + off;
        if ((uint32_t)row == selected) {
            r.a[0] = 0x1800;
            gdl_guest_call(FN_VW_ROW_TEXT, &r);
            gdl_call_i4(FN_VW_STRLEN, DBG_U32(list + 4) + off, 0, 0, 0);
            line++;
        } else {
            r.a[0] = 0x1C00;
            gdl_guest_call(FN_VW_ROW_TEXT, &r);
            line++;
        }
        row++;
        off += 36u;
    } while (row < last);
}

/* 0x80068EB4
 * The frame list: rows of 48 bytes (table at +0 of `list`, row count at +0x14) from line 3 at column 18, the row selected
 * by G_VW_FRAME_SEL highlighted; hidden by the same two conditions. */
void DebugAnimViewer_helper_8eb4(gaddr list)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t count = DBG_I32(list + 0x14), first, last, row, line = 3;
    uint32_t off;

    if (DBG_I32(G_VW_STEP_LOCK) != 0)
        return;
    if (DBG_U32(G_VW_GAME_FLAGS) & 1u)
        return;
    first = list_window(count, DBG_I32(G_VW_FRAME_SEL), &last);
    row = first;
    if (!(row < last))
        return;
    off = (uint32_t)row * 48u;
    do {
        gdl_guest_regs r = { { 0 } };

        r.a[0] = row == DBG_I32(G_VW_FRAME_SEL) ? 0x1800u : 0x1C00u;
        r.a[1] = 18;
        r.a[2] = (uint32_t)line;
        r.a[3] = DBG_U32(list) + off;
        gdl_guest_call(FN_VW_ROW_TEXT, &r);
        line++;
        row++;
        off += 48u;
    } while (row < last);
}

/* 0x8006A05C
 * Send a sound number to the sound board: when it differs from the last one sent and no level is loading, remember it,
 * lock the board and write the two halfwords 0x55AA and (number << 8 | ~number & 0xFF) with ioasic_800d3224, then
 * unlock. */
void viewers_8006a05c(int32_t number)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr buffer;
    uint32_t value;

    if (number == DBG_I32(G_VW_SND_LAST))
        return;
    if (DBG_I32(G_VW_LOADING) != 0)
        return;
    buffer = gdl_guest_alloca(4);
    DBG_I32(G_VW_SND_LAST) = number;
    GVAR(uint16_t, buffer) = 0x55AA;
    value = (uint32_t)GVAR(uint16_t, G_VW_SND_LAST);
    DBG_I32(G_VW_LOCK) = 1;
    GVAR(uint16_t, buffer + 2) = (uint16_t)((value << 8) | (~value & 0xFFu));
    gdl_call_i4(FN_VW_IOASIC_SEND, buffer, 2, 0, 0);
    DBG_I32(G_VW_LOCK) = 0;
}

/* 0x8006A0D0
 * Play the selected sound of the viewer: the record of the selected bank / group / index (bank records of 9364 bytes,
 * groups of 292, entries of 4) gives a word that goes into the upper half of the id; AudioPlaySound is called with the
 * handle, id, volume, 0, pan and pitch.  Returns the low 16 bits of its result. */
uint32_t viewers_8006a0d0(void)
{
    uint32_t bank = DBG_U32(G_VW_SND_BANK), group = DBG_U32(G_VW_SND_GROUP), index = DBG_U32(G_VW_SND_INDEX);
    uint32_t table = DBG_U32(DBG_U32(G_VW_SOUNDS) + 12);
    uint32_t record = table + bank * 9364u + (group * 73u + index) * 4u;
    uint32_t word = DBG_U32(record + 48);
    gdl_guest_regs r = { { 0 } };

    r.a[0] = DBG_U32(G_VW_SND_HANDLE);
    r.a[1] = DBG_U32(G_VW_SND_FLAGS) | (word << 16);
    r.a[2] = DBG_U32(G_VW_SND_VOLUME);
    r.a[3] = 0;
    r.stack[0] = DBG_U32(G_VW_SND_PAN);
    r.stack[1] = DBG_U32(G_VW_SND_PITCH);
    r.stack_words = 2;
    gdl_guest_call(FN_VW_PLAY_SOUND, &r);
    return r.v0 & 0xFFFFu;
}

/* 0x8006A18C
 * Open the sound viewer: clear its indices, volume and pan 127, handle and last sound -1, start the sound system and send
 * the sound number stored in EEPROM word 74. */
void viewers_8006a18c(void)
{
    uint32_t number;

    DBG_U32(G_VW_SND_INDEX) = 0;
    DBG_U32(G_VW_SND_FLAGS) = 0;
    DBG_U32(G_VW_SND_GROUP) = 0;
    DBG_U32(G_VW_SND_BANK) = 0;
    DBG_U32(0x8019ECE0u) = 2;
    DBG_U32(0x8019ECE4u) = 0;
    DBG_U32(G_VW_SND_VOLUME) = 127;
    DBG_U32(G_VW_SND_PAN) = 127;
    DBG_U32(G_VW_SND_LAST) = 0xFFFFFFFFu;
    DBG_U32(G_VW_SND_HANDLE) = 0xFFFFFFFFu;
    DBG_U32(G_VW_SND_PITCH) = 0;
    DBG_U32(0x8019ECFCu) = 0;
    DBG_U32(0x8019ED00u) = 0;
    gdl_call_i4(FN_VW_AUDIO_INIT, 0, 0, 0, 0);
    number = gdl_call_i4(FN_VW_EEPROM_WORD, 74, 0, 0, 0);
    viewers_8006a05c((int32_t)number);
}
