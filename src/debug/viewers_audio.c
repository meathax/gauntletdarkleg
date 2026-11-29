/* Module viewers, part 2: the "Audio" viewer (sound test): the three-column list screen (0x8006A228) and the controller
 * (0x8006A7E0).  Developer screens: the debug controller (not read in play) steps their selections.  The sound number sent to
 * the sound board, the opening of the viewer and the playing of the selected sound are in viewers_menu.c.
 *
 * The sound tables (list at 0x8021CDDC): +0 number of banks, +0xC the banks (0x2494 bytes each: +0x10 number of groups, groups
 * of 0x124 bytes from +0x14 with their name at +0, the number of entries at +0x18 and the entry numbers from +0x1C), +0x10 the
 * entry records (0x2C bytes: name at +0x10, +0x24 s16 number of rows, +0x26 s16 first row), +0x14 the rows (0x1C bytes: name at
 * +0, the length in seconds as a float at +0x14). */
#include "viewers_common.h"

#define VA_LIST          0x8021CDDCu /* gaddr: the sound tables */
#define VA_BANK          0x8019ECD0u /* int: selected bank */
#define VA_GROUP         0x8019ECD4u /* int: selected group of the bank */
#define VA_ROW           0x8019ECD8u /* int: selected row (the low half of the sound id) */
#define VA_ENTRY         0x8019ECDCu /* int: selected entry of the group */
#define VA_COLUMN        0x8019ECE0u /* int: column being edited: 0 bank / group, 1 group entries, 2 rows */
#define VA_FIELD         0x8019ECE4u /* int: field being edited in the lower rows: volume, pan, master volume, track, priority */
#define VA_VOLUME        0x8019ECE8u /* int */
#define VA_PAN           0x8019ECECu /* int */
#define VA_MASTER        0x8019ECF0u /* int */
#define VA_TRACK         0x8019ECF4u /* int: -1 = DYNAMIC, 0.. = track number */
#define VA_PRIORITY      0x8019ECF8u /* int */
#define VA_ACK_PARAM     0x8019ECFCu /* int: high byte of the last reply of the sound player */
#define VA_TEST_MODE     0x8019ED00u /* int: 0 off, 1..4 single / stepped, 0x10 and 0x40 random */
#define VA_PLAY_UNTIL    0x8019EAC4u /* float: game time at which the playing sound ends */
#define VA_ACK           0x8019EAC8u /* u16: last reply of the sound player */
#define VA_STEP_LOCK     0x8019EAE4u /* int: non-zero while the steppers wait */
#define VA_STEP_DELAY    0x8019EAE8u /* int: value loaded into the lock after a step */
#define VA_OPENED        0x8019EADCu /* int: set when the viewer was opened */
#define VA_OPEN_REQUEST  0x8019EAE0u /* int: differs from VA_OPENED while the viewer has to (re)open */
#define VA_GAME_TIME     0x8021CF58u /* float: game time in seconds */
#define VA_PAD_HELD      0x8021D6F0u /* u32: held buttons of pad 1: 0x8 / 0x2 step the entry, 0x400 plays */
#define VA_PAD_HELD2     0x8021D6F4u /* u32: held buttons: 0x400 plays repeatedly */
#define VA_PAD_NEW2      0x8021D794u /* u32: new buttons: 0x200 reset values, 0x400 play, 0x800 test mode */
#define VA_BOARD_LOCK    0x8021CDD4u /* int: 1 while the sound board is being written */
#define VA_PAD_STATE     VV_PAD_STATE /* u32: new buttons of pad 0: 0x400 play, 0x200 mask, 0x800 stop all, 0x100 exit */
#define VA_TRACKS        0x8012C31Cu /* gaddr[]: names of the tracks, DYNAMIC first */

#define FN_VA_RANDOM_INT   0x800C7E38u /* random number below the argument */
#define FN_VA_RANDOM_FLOAT 0x800C7DECu /* float random in 0 .. the argument */
#define FN_VA_STOP_NOTE    0x800450C4u /* stops the sound being played */
#define FN_VA_PLAY_ENTRY   0x8004573Cu /* starts the sound of an entry; the reply */
#define FN_VA_BANK_LOAD    0x800458B8u /* prepares the sound bank; the reply */
#define FN_VA_PLAY_MASK    0x80045B40u /* plays the sounds of a mask */
#define FN_VA_STOP_ALL     0x800465F0u /* stops all sounds */

/* 0x8006A228
 * The list screen: column 1 (column 2, lines 5 ..) the banks as "%-19s", column 2 (column 10) the groups ("%-19s") with their
 * entries ("  %-17s"), column 3 (column 25) the rows of the selected entry ("%-18s 0x%06x  %02d.%02d  ": name, sound id, length
 * in seconds and hundredths); the first two scroll so that the selection is the 15th line (29 lines visible), blank rows fill
 * the screen to line 34.  The column being edited is drawn in a different colour (0x1800 against 0x800; the others 0x1C00
 * on the selected row only). */
void viewers_8006a228(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xD8);
    gaddr text = frame + 0x18u;
    gaddr list, bank, group, entry, rows, group_rec, entry_rec, name;
    uint32_t marked = 0x800u;
    int32_t i, n, g, e, row, first, last, shown, best;
    uint32_t selection;

    if (DBG_U32(VA_COLUMN) == 0)
        marked = 0x1800u;
    list = DBG_U32(VA_LIST);
    i = 0;
    if (0 < DBG_I32(list)) {
        do {
            list = DBG_U32(VA_LIST);
            vv_sprintf(text, 0x8012C370u, DBG_U32(list + 0xC) + (uint32_t)i * 0x2494u);
            selection = ((uint32_t)i ^ DBG_U32(VA_BANK)) == 0 ? marked : 0x1C00u;
            vv_row(selection, 2, (uint32_t)i + 5u, text);
            i++;
        } while (i < DBG_I32(DBG_U32(VA_LIST)));
    }

    /* the groups and entries of the selected bank, scrolled around the selected entry */
    marked = 0x800u;
    best = -1;
    n = 0;
    g = 0;
    bank = DBG_U32(DBG_U32(VA_LIST) + 0xC) + DBG_U32(VA_BANK) * 0x2494u;
    if ((DBG_U32(VA_COLUMN) ^ 1u) == 0)
        marked = 0x1800u;
    if (0 < DBG_I32(bank + 0x10)) {
        group_rec = bank + 0x14u;
        do {
            e = 0;
            if (0 < DBG_I32(group_rec + 0x18)) {
                do {
                    if (g == DBG_I32(VA_GROUP) && (uint32_t)e == DBG_U32(VA_ENTRY))
                        best = n;
                    e++;
                    n++;
                } while (e < DBG_I32(group_rec + 0x18));
            }
            group_rec += 0x124u;
            g++;
            n++;
        } while (g < DBG_I32(bank + 0x10));
    }
    first = best - 0xF;
    if (!(-1 < first))
        first = 0;
    last = first + 0x1D;
    bank = DBG_U32(DBG_U32(VA_LIST) + 0xC) + DBG_U32(VA_BANK) * 0x2494u;
    if (!(last < n)) {
        last = n - 1;
        first = n - 0x1E;
        if (!(-1 < first))
            first = 0;
    }
    g = 0;
    if (0 < DBG_I32(bank + 0x10)) {
        int32_t base = first - 5; /* line of a row = row - first + 5 */

        group_rec = bank + 0x14u;
        i = 0;
        do {
            if (!(i < first) && !(last < i)) {
                vv_sprintf(text, 0x8012C370u, group_rec);
                selection = (uint32_t)g == DBG_U32(VA_GROUP) ? marked : 0x1C00u;
                vv_row(selection, 10, (uint32_t)(i - base), text);
            }
            i++;
            e = 0;
            if (0 < DBG_I32(group_rec + 0x18)) {
                do {
                    entry_rec = DBG_U32(DBG_U32(VA_LIST) + 0x10) + DBG_U32(group_rec + 0x1C + (uint32_t)e * 4u) * 0x2Cu;
                    if (!(i < first) && !(last < i)) {
                        vv_sprintf(text, 0x8012C378u, entry_rec + 0x10u);
                        selection = 0x1C00u;
                        if ((uint32_t)g == DBG_U32(VA_GROUP))
                            selection = ((uint32_t)e ^ DBG_U32(VA_ENTRY)) == 0 ? marked : 0x1C00u;
                        vv_row(selection, 10, (uint32_t)(i - base), text);
                    }
                    i++;
                    e++;
                } while (e < DBG_I32(group_rec + 0x18));
            }
            group_rec += 0x124u;
            g++;
        } while (g < DBG_I32(bank + 0x10));
    } else {
        i = 0;
    }
    while (i < 0x1E) {
        vv_row(0x1C00, 10, (uint32_t)i + 5u, 0x8012C380u);
        i++;
    }

    /* the rows of the selected entry */
    marked = 0x800u;
    if ((DBG_U32(VA_COLUMN) ^ 2u) == 0)
        marked = 0x1800u;
    first = (int32_t)DBG_U32(VA_ROW) - 0xF;
    bank = DBG_U32(DBG_U32(VA_LIST) + 0xC) + DBG_U32(VA_BANK) * 0x2494u;
    group = bank + DBG_U32(VA_GROUP) * 0x124u + 0x14u;
    entry = DBG_U32(group + DBG_U32(VA_ENTRY) * 4u + 0x1C);
    if (!(-1 < first))
        first = 0;
    entry_rec = DBG_U32(DBG_U32(VA_LIST) + 0x10) + entry * 0x2Cu;
    shown = (int32_t)GVAR(int16_t, entry_rec + 0x24);
    rows = DBG_U32(DBG_U32(VA_LIST) + 0x14) + (uint32_t)(int32_t)GVAR(int16_t, entry_rec + 0x26) * 0x1Cu;
    last = first + 0x1D;
    row = 0;
    if (!(last < shown)) {
        last = shown - 1;
        first = shown - 0x1E;
        if (!(-1 < first))
            first = 0;
    }
    i = 0;
    name = rows;
    if (0 < shown) {
        do {
            if (!(i < first) && !(last < i)) {
                float length = DBG_F32(name + 0x14);
                int32_t hundredths = (int32_t)(length * 100.0f);
                gdl_guest_regs r = { { text, 0x8012C398u, name,
                                       (((DBG_U32(group + DBG_U32(VA_ENTRY) * 4u + 0x1C) & 0x7FFFu) << 16) | (uint32_t)row) } };

                r.stack[0] = (uint32_t)(int32_t)length;
                r.stack[1] = (uint32_t)(hundredths % 100);
                r.stack_words = 2;
                gdl_guest_call(FN_VV_SPRINTF, &r);
                selection = (uint32_t)row == DBG_U32(VA_ROW) ? marked : 0x1C00u;
                vv_row(selection, 0x19, (uint32_t)(i - (first - 5)), text);
            }
            i++;
            row++;
            name += 0x1Cu;
        } while (row < (int32_t)GVAR(int16_t, entry_rec + 0x24));
    }
    while (i < 0x1E) {
        vv_row(0x1C00, 0x19, (uint32_t)i + 5u, 0x8012C3B4u);
        i++;
    }
    gdl_guest_frame_release();
}

/* The "play" part shared by the controller's play checks: the selected sound is played (viewers_8006a0d0), its reply and the
 * high byte of it are kept and the time at which it ends is set from the length of the row of the table `rows` (at most 10
 * seconds; 10 seconds when the row has none). */
static void audio_play_selected(gaddr rows)
{
    uint32_t reply = viewers_8006a0d0();
    float length, now;

    GVAR(uint16_t, VA_ACK) = (uint16_t)reply;
    DBG_U32(VA_ACK_PARAM) = (reply & 0xFFFFu) >> 8;
    length = DBG_F32(rows + DBG_U32(VA_ROW) * 0x1Cu + 0x14);
    now = DBG_F32(VA_GAME_TIME);
    if (0.0f < length) {
        if (gdl_bits_float(0x41200000u) < length)
            DBG_F32(VA_PLAY_UNTIL) = now + gdl_bits_float(0x41200000u);
        else
            DBG_F32(VA_PLAY_UNTIL) = now + length;
    } else {
        DBG_F32(VA_PLAY_UNTIL) = now + gdl_bits_float(0x41200000u);
    }
}

/* A play check of the controller: the button was pressed this frame, or it is held and the sound has ended. */
static int audio_play_due(uint32_t pressed, uint32_t held)
{
    return (pressed & 0x400u) != 0 || ((held & 0x400u) != 0 && DBG_F32(VA_PLAY_UNTIL) <= DBG_F32(VA_GAME_TIME));
}

/* 0x8006A7E0
 * The "Audio" viewer: opens the sound test when asked (viewers_8006a18c), prints the header (lines 1 and 4), draws the lists,
 * keeps the test mode running (the next row / a random row is played when the previous sound ended), prints VOL / PAN /
 * MASTERVOL / TESTMODE / TRACK / PRI on line 37 and 38 and handles the controller: column 0 steps the bank (loading it),
 * column 1 the entry (with the step lock), column 2 the row (played with the 0x400 button); the fields of the lower rows are
 * stepped with the second controller word; the 0x400 / 0x800 / 0x200 buttons play, step the test mode and silence.  Prints the
 * last reply of the sound player on line 39.  Returns 1 and stops all sounds on the exit button (0x100).  The record pointers
 * (bank, group, entry, rows) are kept in registers across the controller as in the original: they are refreshed only where it
 * refreshes them. */
uint32_t viewers_8006a7e0(void)
{
    gaddr frame = gdl_guest_frame(0x78);
    gaddr text = frame + 0x18u;
    gaddr list, bank, group, entry, rows;
    uint32_t mode, column, field, step, value;
    int32_t entry_index, at;
    int stepped;
    uint32_t exit_pressed;

    if (DBG_U32(VA_OPEN_REQUEST) != DBG_U32(VA_OPENED)) {
        viewers_8006a18c();
        DBG_U32(VA_PLAY_UNTIL) = 0;
        GVAR(uint16_t, VA_ACK) = 0;
    }
    vv_row(0x800, 0xFFFFFFFFu, 1, 0x8012C3DCu);
    vv_row(0x1000, 2, 4, 0x8012C3E8u);
    viewers_8006a228();
    list = DBG_U32(VA_LIST);
    bank = DBG_U32(list + 0xC) + DBG_U32(VA_BANK) * 0x2494u;
    group = bank + DBG_U32(VA_GROUP) * 0x124u + 0x14u;
    entry = DBG_U32(list + 0x10) + DBG_U32(group + DBG_U32(VA_ENTRY) * 4u + 0x1C) * 0x2Cu;
    rows = DBG_U32(list + 0x14) + (uint32_t)(int32_t)GVAR(int16_t, entry + 0x26) * 0x1Cu;
    mode = DBG_U32(VA_TEST_MODE);
    if (mode != 0 && DBG_F32(VA_PLAY_UNTIL) <= DBG_F32(VA_GAME_TIME)) {
        /* the sound ended: the test mode picks the next row (1: the same row again, 2 .. 4: the next row, more: a random step) */
        if (mode - 2u < 3u) {
            DBG_U32(VA_ROW) = DBG_U32(VA_ROW) + 1;
        } else if (!((int32_t)mode < 5)) {
            uint32_t r = gdl_call_i4(FN_VA_RANDOM_INT, mode, 0, 0, 0);

            DBG_U32(VA_ROW) = DBG_U32(VA_ROW) + 1 + r;
        }
        while (!((int32_t)DBG_U32(VA_ROW) < (int32_t)GVAR(int16_t, entry + 0x24))) {
            /* past the last row of the entry: on to the next entry, after the last one to the next group */
            DBG_U32(VA_ROW) = DBG_U32(VA_ROW) - (uint32_t)(int32_t)GVAR(int16_t, entry + 0x24);
            if (DBG_I32(VA_ENTRY) < DBG_I32(group + 0x18) - 1) {
                DBG_U32(VA_ENTRY) = DBG_U32(VA_ENTRY) + 1;
            } else {
                at = (int32_t)(DBG_U32(VA_GROUP) + 1u);
                DBG_U32(VA_ENTRY) = 0;
                DBG_U32(VA_GROUP) = (uint32_t)(at % DBG_I32(bank + 0x10));
            }
            group = bank + DBG_U32(VA_GROUP) * 0x124u + 0x14u;
            entry = DBG_U32(list + 0x10) + DBG_U32(group + DBG_U32(VA_ENTRY) * 4u + 0x1C) * 0x2Cu;
        }
        rows = DBG_U32(list + 0x14) + (uint32_t)(int32_t)GVAR(int16_t, entry + 0x26) * 0x1Cu;
        if (0.0f < DBG_F32(rows + DBG_U32(VA_ROW) * 0x1Cu + 0x14)) {
            if (DBG_U32(group + 0x11C) != DBG_U32(VA_ENTRY)) {
                gdl_call_i4(FN_VA_STOP_NOTE, 0, 0, 0, 0);
                GVAR(uint16_t, VA_ACK) = (uint16_t)gdl_call_i4(FN_VA_PLAY_ENTRY, group, entry + 0x10, 0, 0);
            }
            value = viewers_8006a0d0();
            GVAR(uint16_t, VA_ACK) = (uint16_t)value;
            DBG_U32(VA_ACK_PARAM) = (value & 0xFFFFu) >> 8;
            mode = DBG_U32(VA_TEST_MODE);
            if ((int32_t)mode < 3) {
                float length = DBG_F32(rows + DBG_U32(VA_ROW) * 0x1Cu + 0x14);

                if (gdl_bits_float(0x41200000u) < length)
                    DBG_F32(VA_PLAY_UNTIL) = DBG_F32(VA_GAME_TIME) + gdl_bits_float(0x41200000u);
                else
                    DBG_F32(VA_PLAY_UNTIL) = DBG_F32(VA_GAME_TIME) + length;
            } else if (mode == 4) {
                DBG_F32(VA_PLAY_UNTIL) = DBG_F32(VA_GAME_TIME) + gdl_bits_float(0x3DCCCCCDu);
            } else {
                gdl_guest_regs r = { { 0 } };

                r.f12 = 0x40000000u;
                gdl_guest_call(FN_VA_RANDOM_FLOAT, &r);
                DBG_F32(VA_PLAY_UNTIL) = (DBG_F32(VA_GAME_TIME) + gdl_bits_float(0x3F800000u)) + gdl_bits_float(r.f0);
            }
        }
    }

    /* the fields of the lower rows */
    vv_sprintf(text, 0x8012C424u, DBG_U32(VA_VOLUME));
    vv_row(DBG_U32(VA_FIELD) == 0 ? 0x800u : 0x1C00u, 2, 0x25, text);
    vv_sprintf(text, 0x8012C430u, DBG_U32(VA_PAN));
    vv_row(DBG_U32(VA_FIELD) == 1 ? 0x800u : 0x1C00u, 0x10, 0x25, text);
    vv_sprintf(text, 0x8012C43Cu, DBG_U32(VA_MASTER));
    vv_row(DBG_U32(VA_FIELD) == 2 ? 0x800u : 0x1C00u, 0x1A, 0x25, text);
    vv_sprintf(text, 0x8012C44Cu, DBG_U32(VA_TEST_MODE));
    vv_row(0x1000, 0x2D, 0x25, text);
    vv_sprintf(text, 0x8012C45Cu, DBG_U32(VA_TRACKS + (DBG_U32(VA_TRACK) + 1u) * 4u));
    vv_row(DBG_U32(VA_FIELD) == 3 ? 0x800u : 0x1C00u, 2, 0x26, text);
    vv_sprintf(text, 0x8012C468u, DBG_U32(VA_PRIORITY));
    vv_row(DBG_U32(VA_FIELD) == 4 ? 0x800u : 0x1C00u, 0x10, 0x26, text);

    column = (uint32_t)DebugStepInt(0, 0, DBG_I32(VA_COLUMN), 0, 3);
    DBG_U32(VA_COLUMN) = column;
    if (column == 1) {
        /* column 1: step the entry of the group (right / left) while the step lock is clear */
        if (DBG_U32(VA_STEP_LOCK) == 0) {
            step = DBG_U32(VA_PAD_HELD);
            stepped = 0;
            entry_index = 0;
            if (step & 8u) {
                DBG_U32(VA_STEP_LOCK) = DBG_U32(VA_STEP_DELAY);
                at = DBG_I32(VA_ENTRY);
                if (at < DBG_I32(group + 0x18) - 1) {
                    DBG_U32(VA_ENTRY) = (uint32_t)(at + 1);
                    entry_index = DBG_I32(group + (uint32_t)(at + 1) * 4u + 0x1C);
                } else {
                    at = (int32_t)(DBG_U32(VA_GROUP) + 1u) % DBG_I32(bank + 0x10);
                    DBG_U32(VA_ENTRY) = 0;
                    group = bank + (uint32_t)at * 0x124u + 0x14u;
                    DBG_U32(VA_GROUP) = (uint32_t)at;
                    entry_index = DBG_I32(group + 0x1C);
                }
                stepped = 1;
            } else if (step & 2u) {
                DBG_U32(VA_STEP_LOCK) = DBG_U32(VA_STEP_DELAY);
                at = DBG_I32(VA_ENTRY);
                if (0 < at) {
                    DBG_U32(VA_ENTRY) = (uint32_t)(at - 1);
                    entry_index = DBG_I32(group + (uint32_t)(at - 1) * 4u + 0x1C);
                } else {
                    DBG_U32(VA_GROUP) = DBG_U32(VA_GROUP) - 1;
                    if (DBG_I32(VA_GROUP) < 0)
                        DBG_U32(VA_GROUP) = DBG_U32(bank + 0x10) - 1;
                    group = bank + DBG_U32(VA_GROUP) * 0x124u + 0x14u;
                    at = DBG_I32(group + 0x18) - 1;
                    DBG_U32(VA_ENTRY) = (uint32_t)at;
                    entry_index = DBG_I32(group + (uint32_t)at * 4u + 0x1C);
                }
                stepped = 1;
            }
            if (stepped) {
                entry = DBG_U32(DBG_U32(VA_LIST) + 0x10) + (uint32_t)entry_index * 0x2Cu;
                DBG_U32(VA_ROW) = 0;
                if (DBG_U32(group + 0x11C) != DBG_U32(VA_ENTRY)) {
                    gdl_call_i4(FN_VA_STOP_NOTE, 0, 0, 0, 0);
                    GVAR(uint16_t, VA_ACK) = (uint16_t)gdl_call_i4(FN_VA_PLAY_ENTRY, group, entry + 0x10, 0, 0);
                }
            }
        }
    } else if (column == 0) {
        /* column 0: step the bank; a new bank restarts the group, entry and row and is prepared on the sound player */
        value = (uint32_t)DebugStepInt(1, 0, DBG_I32(VA_BANK), 0, DBG_I32(DBG_U32(VA_LIST)));
        if (value != DBG_U32(VA_BANK)) {
            DBG_U32(VA_ROW) = 0;
            DBG_U32(VA_ENTRY) = 0;
            DBG_U32(VA_GROUP) = 0;
            DBG_U32(VA_BANK) = value;
            GVAR(uint16_t, VA_ACK) =
                (uint16_t)gdl_call_i4(FN_VA_BANK_LOAD, DBG_U32(DBG_U32(VA_LIST) + 0xC) + value * 0x2494u, 0, 0, 0);
        }
    } else if (column == 2) {
        /* column 2: step the row; with the 0x400 button held the new row is played at once */
        value = (uint32_t)DebugStepInt(1, 0, DBG_I32(VA_ROW), 0, DBG_I32(group + 0x14));
        if (value != DBG_U32(VA_ROW)) {
            DBG_U32(VA_ROW) = value;
            if (DBG_U32(VA_PAD_HELD) & 0x400u)
                audio_play_selected(rows);
        }
    }

    if (audio_play_due(DBG_U32(VA_PAD_STATE), DBG_U32(VA_PAD_HELD)))
        audio_play_selected(rows);
    if (DBG_U32(VA_PAD_STATE) & 0x200u) {
        /* send the mask of the selected track (the mask of the last reply with the DYNAMIC track) to the sound player */
        gdl_call_i4(FN_VA_PLAY_MASK, DBG_I32(VA_TRACK) < 0 ? DBG_U32(VA_ACK_PARAM) : 1u << (DBG_U32(VA_TRACK) & 31u), 0, 0, 0);
        DBG_U32(VA_BOARD_LOCK) = 0;
        DBG_U32(VA_PLAY_UNTIL) = 0;
    }
    if (DBG_U32(VA_PAD_STATE) & 0x800u) {
        gdl_call_i4(FN_VA_STOP_ALL, 0, 0, 0, 0);
        DBG_U32(VA_TEST_MODE) = 0;
    }
    field = (uint32_t)DebugStepInt(0, 1, DBG_I32(VA_FIELD), 0, 5);
    DBG_U32(VA_FIELD) = field;
    switch (field) {
    case 0:
        DBG_U32(VA_VOLUME) = (uint32_t)DebugStepInt(1, 1, DBG_I32(VA_VOLUME), 0, 0xFF);
        break;
    case 1:
        DBG_U32(VA_PAN) = (uint32_t)DebugStepInt(1, 1, DBG_I32(VA_PAN), 0, 0xFF);
        break;
    case 2:
        viewers_8006a05c(DebugStepInt(1, 1, DBG_I32(VA_MASTER), 0, 0xFF));
        break;
    case 3:
        DBG_U32(VA_TRACK) = (uint32_t)DebugStepInt(1, 1, DBG_I32(VA_TRACK), -1, 5);
        break;
    case 4:
        DBG_U32(VA_PRIORITY) = (uint32_t)DebugStepInt(1, 1, DBG_I32(VA_PRIORITY), 0, 0x7F);
        break;
    default:
        break;
    }
    if (DBG_U32(VA_PAD_NEW2) & 0x200u) {
        /* the reset button restores the field being edited */
        switch (DBG_U32(VA_FIELD)) {
        case 0:
            DBG_U32(VA_VOLUME) = 0x7F;
            break;
        case 1:
            DBG_U32(VA_PAN) = 0x7F;
            break;
        case 2:
            viewers_8006a05c(0x7F);
            break;
        case 3:
            DBG_U32(VA_TRACK) = 0xFFFFFFFFu;
            break;
        case 4:
            DBG_U32(VA_PRIORITY) = 0;
            break;
        default:
            break;
        }
    }
    if (audio_play_due(DBG_U32(VA_PAD_NEW2), DBG_U32(VA_PAD_HELD2)))
        audio_play_selected(rows);
    if (DBG_U32(VA_PAD_NEW2) & 0x800u) {
        /* step the test mode: 0 -> 1 -> 2 -> 3 -> 4 -> 0x10 -> 0x40 -> 0 */
        switch (DBG_U32(VA_TEST_MODE)) {
        case 0:
            DBG_U32(VA_TEST_MODE) = 1;
            break;
        case 1:
            DBG_U32(VA_TEST_MODE) = 2;
            break;
        case 2:
            DBG_U32(VA_TEST_MODE) = 3;
            break;
        case 3:
            DBG_U32(VA_TEST_MODE) = 4;
            break;
        case 4:
            DBG_U32(VA_TEST_MODE) = 0x10;
            break;
        case 0x10:
            DBG_U32(VA_TEST_MODE) = 0x40;
            break;
        default:
            DBG_U32(VA_TEST_MODE) = 0;
            break;
        }
        DBG_U32(VA_PLAY_UNTIL) = 0;
    }
    vv_sprintf(text, 0x8012C474u, (uint32_t)GVAR(uint16_t, VA_ACK));
    vv_row(0x1000, 2, 0x27, text);
    exit_pressed = (DBG_U32(VA_PAD_STATE) & 0x100u) != 0;
    if (exit_pressed)
        gdl_call_i4(FN_VA_STOP_ALL, 0, 0, 0, 0);
    gdl_guest_frame_release();
    return exit_pressed;
}
