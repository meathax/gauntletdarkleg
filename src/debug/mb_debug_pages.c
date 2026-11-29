/* Module mb_debug (0x800AE304 .. 0x800B3110), part 3: the renderer debug pages of the main loop.  The rows of the page
 * (29 records of 40 bytes at G_MB_ROWS: +0 label or format, +4 display selection, +8 kind, +0x14 value) are printed by
 * 0x800C3F74 (the text line of the debug overlay); the pointer table G_MB_PAGE holds the cells that the page resets. */
#include "gdl_fp.h"
#include "debug_a.h"

#define MB_PAGE       0x80157AC8u /* table of pointers (and some values) of the debug page */
#define MB_ROWS       0x80157640u /* 29 rows of 40 bytes */
#define MB_SELECTED   0x80157BC0u /* int: selected row */
#define MB_LEVEL      0x80157BBCu /* int: debug level (G_MB_DEBUG_LEVEL) */
#define MB_PAGE_FLAG  0x80158CE4u /* u32: the page is shown (level >= 3) */
#define MB_PAGE_BUSY  0x80158CE8u /* u32: 1 while a page is drawn */
#define FN_MB_TEXT_LINE 0x800C3F74u /* text line of the debug overlay: (column, row, format, args...) */

/* one row of text: column 1, `row`, format, a3 and `n` stack words */
static void mb_line(int32_t row, uint32_t fmt, uint32_t a3, unsigned n, const uint32_t *st)
{
    gdl_guest_regs r = { { 0 } };
    unsigned i;

    r.a[0] = 1;
    r.a[1] = (uint32_t)row;
    r.a[2] = fmt;
    r.a[3] = a3;
    for (i = 0; i < n; i++) r.stack[i] = st[i];
    r.stack_words = n;
    gdl_guest_call(FN_MB_TEXT_LINE, &r);
}

/* 0x800AFBEC
 * Print the rows of the renderer debug page (below debug level 6), then the node inspector, and clear the cells that
 * the page toggles (one word at the start of the cells that the table points at). */
void mb_debug_800afbec(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t busy = DBG_U32(MB_PAGE_BUSY);
    int32_t level, row = 5, i;
    uint32_t shown, table = MB_PAGE, rec;

    DBG_U32(MB_PAGE_BUSY) = 1;
    level = DBG_I32(MB_LEVEL);
    shown = DBG_U32(MB_PAGE_FLAG);
    DBG_U32(MB_PAGE_FLAG) = !(level < 3);
    if (level < 6) {
        for (i = 0, rec = MB_ROWS; i < 29; i++, rec += 40) {
            uint32_t sel = i == DBG_I32(MB_SELECTED) ? 0x1000u : DBG_U32(rec + 4);
            uint32_t kind, p, st[5];
            int32_t at;

            gdl_call_i4(FN_DBG_SERVICES_3F58, sel, 0, 0, 0);
            kind = DBG_U32(rec + 8);
            if (kind >= 11) continue;
            at = row;
            switch (kind) {
            case 0:
                row++;
                mb_line(at, DBG_U32(rec), 0, 0, 0);
                continue;
            case 1:
                row++;
                mb_line(at, DBG_U32(rec), (uint32_t)(int32_t)DBG_F32(rec + 0x14), 0, 0);
                continue;
            case 2:
                row++;
                mb_line(at, DBG_U32(rec), DBG_U32(rec + 0x14), 0, 0);
                continue;
            case 3:
                row++;
                st[0] = (uint32_t)(int32_t)DBG_F32(rec + 0x20);
                mb_line(at, DBG_U32(rec), (uint32_t)(int32_t)DBG_F32(rec + 0x14), 1, st);
                continue;
            case 4:
                row++;
                p = DBG_U32(rec + 0x24);
                mb_line(at, DBG_U32(rec), DBG_U32(p + ((uint32_t)(int32_t)DBG_F32(rec + 0x14) << 2)), 0, 0);
                continue;
            case 5:
                row++;
                p = DBG_U32(rec + 0x24);
                st[0] = DBG_U32(p + ((uint32_t)(int32_t)DBG_F32(rec + 0x14) << 2));
                mb_line(at, DBG_U32(rec), DBG_U32(rec + 0x14), 1, st);
                continue;
            case 6:
                st[0] = DBG_U32(rec + 0x24);
                row++;
                if (DBG_U32(rec + 0x24) == 0) st[0] = 0x80134668u;
                mb_line(at, DBG_U32(rec), (uint32_t)(int32_t)DBG_F32(rec + 0x14), 1, st);
                continue;
            case 7:
                p = DBG_U32(rec + 0x24);
                row++;
                if (p == 0) p = 0x80134668u;
                mb_line(at, DBG_U32(rec), p, 0, 0);
                continue;
            case 8:
                p = DBG_U32(table + 0xE8);
                st[0] = DBG_U32(p + 36);
                st[1] = DBG_U32(p + 40);
                st[2] = DBG_U32(p + 44);
                st[3] = DBG_U32(p + 48);
                row++;
                mb_line(at, 0x80134FC8u, DBG_U32(p + 32), 4, st);
                continue;
            case 9:
                p = DBG_U32(table + 0xE8);
                st[0] = DBG_U32(p + 12);
                st[1] = DBG_U32(p + 16);
                st[2] = DBG_U32(p + 20);
                st[3] = DBG_U32(p + 24);
                row++;
                mb_line(at, 0x80134FE4u, DBG_U32(p + 8), 4, st);
                continue;
            default: /* 10 */
                row++;
                mb_line(at, 0x80135000u, DBG_U32(DBG_U32(table + 0xE8) + 52), 0, 0);
                continue;
            }
        }
    }
    gdl_call_i4(0x800AEE34u, (uint32_t)row, 0, 0, 0); /* the node inspector page */
    gdl_call_i4(FN_DBG_SERVICES_3F58, 0xFFFFFFFFu, 0, 0, 0);

    {
        uint32_t p;
        uint32_t off;

        p = DBG_U32(table + 0xDC);
        DBG_U32(table + 0x1C) = 0;
        DBG_U32(table + 0x5C) = 0;
        DBG_U32(table + 0x60) = 0;
        DBG_U32(table + 0x20) = 0;
        DBG_U32(p) = 0;
        DBG_U32(DBG_U32(table + 0xE0)) = 0;
        for (off = 0x7C; off <= 0xCC; off += 4) DBG_U32(DBG_U32(table + off)) = 0;
        for (off = 0xAC; off <= 0xCC; off += 4) DBG_U32(DBG_U32(table + off) + 4) = 0;
        for (off = 0xD0; off <= 0xD8; off += 4) DBG_U32(DBG_U32(table + off)) = 0;
        for (off = 0xD0; off <= 0xD8; off += 4) DBG_U32(DBG_U32(table + off) + 4) = 0;
        if (DBG_U32(table + 0x74) == 0) {
            DBG_U32(DBG_U32(table + 0xE4)) = 0;
            DBG_U32(DBG_U32(table + 0xE8)) = 0;
        }
        DBG_U32(table + 0x74) = 1;
    }
    DBG_U32(MB_PAGE_FLAG) = shown;
    DBG_U32(MB_PAGE_BUSY) = busy;
}

/* ---- 0x800B0684: the key handler of the renderer debug pages ---- */
#define MB_ENABLE     0x80157BCCu /* u32: the debug pages are enabled */
#define MB_PAD        0x8015742Cu /* u32: debug controller word */
#define MB_REPEAT     0x80157D90u /* int: auto-repeat state (0..14) */
#define MB_LASTPAD    0x80157D8Cu /* u32: key nibble of the previous frame */
#define MB_LASTCOUNT  0x80157D94u /* u32: CP0 count of the last handled key */
#define MB_FLAG_D98   0x80157D98u
#define MB_IDLE       0x80157D9Cu /* int: frames without a key, saturating at 1000 */
#define MB_FLASH      0x80157DA0u /* int: frames the page highlight stays (3 after a change) */
#define MB_STEP_TABLE 0x8015757Cu /* int[]: step sizes of the value rows */
#define MB_ROW_SHIFT  0x80157A64u /* float: the step selector stored in the rows block (index 0..3) */

/* 0x800B0684
 * Handle the keys of the renderer debug pages: the nibble of the controller word (bit 0 / 1 = previous / next row, 2 / 3
 * = decrease / increase the value of the row) with auto-repeat (state MB_REPEAT counts down while a key is held), the
 * row cursor skipping rows that are not selectable, and the actions of the value rows. */
void mb_debug_800b0684(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t s0, s1, last;
    int32_t st, sel;
    float f0;
    uint32_t step;
    uint32_t row;

    if (DBG_U32(MB_ENABLE) == 0) return;
    s0 = DBG_U32(MB_PAD) & 0xFu;
    s1 = gdl_call_i4(FN_DBG_CP0_COUNT, 0, 0, 0, 0);
    st = DBG_I32(MB_REPEAT);
    last = DBG_U32(MB_LASTPAD);
    if ((uint32_t)st < 15u) {
        uint32_t fresh = s0 & ~last, both = s0 & last;
        if (st == 0) {
            /* nothing */
        } else if (st == 1) {
            DBG_I32(MB_REPEAT) = 0;
        } else if (st <= 7) {
            if (fresh != 0) {
                if (both != 0) { DBG_I32(MB_REPEAT) = 3; s0 = 0; }
                else DBG_I32(MB_REPEAT) = 0;
            } else if (both != 0) {
                DBG_I32(MB_REPEAT) = 3; s0 = 0;
            } else {
                DBG_I32(MB_REPEAT) = DBG_I32(MB_REPEAT) - 1; s0 = 0;
            }
        } else if (st == 8) {
            if (s0 != last) DBG_I32(MB_REPEAT) = 0;
        } else {
            if (fresh != 0) {
                if (both != 0) { DBG_I32(MB_REPEAT) = DBG_I32(MB_REPEAT) - 1; s0 = 0; }
                else DBG_I32(MB_REPEAT) = 0;
            } else if (both == 0) {
                DBG_I32(MB_REPEAT) = 3; s0 = 0;
            } else {
                DBG_I32(MB_REPEAT) = DBG_I32(MB_REPEAT) - 1; s0 = 0;
            }
        }
    }

    {
        uint32_t pad = DBG_U32(MB_PAD);
        int32_t sel_bits = (int32_t)((pad >> 9) & 1u);
        DBG_F32(MB_ROW_SHIFT) = (float)((pad & 0x400u) != 0 ? (sel_bits | 2) : sel_bits);
    }
    f0 = DBG_F32(MB_ROW_SHIFT);
    step = DBG_U32(MB_STEP_TABLE + ((uint32_t)(int32_t)f0 << 2));
    DBG_U32(MB_PAGE + 0x4C) = step;

    if ((s0 & 3u) != 0) {
        DBG_U32(MB_FLAG_D98) = 0;
        if (s0 & 1u) DBG_I32(MB_SELECTED) = DBG_I32(MB_SELECTED) - 1;
        if (s0 & 2u) DBG_I32(MB_SELECTED) = DBG_I32(MB_SELECTED) + 1;
        sel = DBG_I32(MB_SELECTED);
        if (DBG_U32(MB_ROWS + 40u * (uint32_t)sel + 12) == 0) {
            do {
                sel = DBG_I32(MB_SELECTED) + 1;
                DBG_I32(MB_SELECTED) = sel;
            } while (DBG_U32(MB_ROWS + 40u * (uint32_t)sel + 12) == 0);
        }
        if (DBG_U32(MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED) + 12) == 1) {
            do {
                sel = DBG_I32(MB_SELECTED) - 1;
                DBG_I32(MB_SELECTED) = sel;
            } while (DBG_U32(MB_ROWS + 40u * (uint32_t)sel + 12) == 1);
        }
        DBG_I32(MB_REPEAT) = 3;
        DBG_U32(MB_LASTPAD) = s0;
    } else if ((s0 & 0xCu) != 0) {
        uint32_t t0;
        int32_t kind;

        row = MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED);
        t0 = DBG_U32(row + 12);
        if (t0 == 2u) {
            if (s0 & 8u) DBG_F32(row + 0x14) = DBG_F32(row + 0x14) + (float)(int32_t)step;
            if (s0 & 4u) {
                row = MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED);
                DBG_F32(row + 0x14) = DBG_F32(row + 0x14) - (float)DBG_I32(MB_PAGE + 0x4C);
            }
            row = MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED);
            if (DBG_F32(row + 0x20) < DBG_F32(row + 0x14)) DBG_F32(row + 0x14) = DBG_F32(row + 0x20);
            row = MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED);
            if (DBG_F32(row + 0x14) < DBG_F32(row + 0x1C)) DBG_F32(row + 0x14) = DBG_F32(row + 0x1C);
            DBG_U32(0x80157BD0u) = 0;
            kind = DBG_I32(MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED) + 16);
            if (kind == 1) {
                DBG_I32(MB_REPEAT) = 3;
            } else if (kind == 0) {
                if (DBG_I32(MB_REPEAT) != 8) DBG_I32(MB_REPEAT) = 14;
            } else if ((uint32_t)kind == t0) {
                DBG_I32(MB_REPEAT) = 0;
            }
            sel = DBG_I32(MB_SELECTED);
            if ((uint32_t)(sel - 2) < 13u) {
                switch (sel - 2) {
                case 0:
                    if (DBG_F32(G_DBG_MESH_FLAG) == 1.0f) MBDebugUseCWalkers();
                    else MBDebugUseAsmWalkers();
                    break;
                case 1: mb_debug_800b0144(); break;
                case 2: mb_debug_800b0498(); break;
                case 9: case 10: case 11: case 12: DBG_I32(MB_FLASH) = 3; break;
                default: break;
                }
            }
            DBG_U32(MB_LASTPAD) = s0;
            DBG_U32(MB_LASTCOUNT) = s1;
            row = MB_ROWS + 40u * (uint32_t)DBG_I32(MB_SELECTED);
            if (DBG_U32(row + 8) != 2u)
                DBG_F32(row + 0x14) = (float)(int32_t)DBG_F32(row + 0x14);
        }
    }
    if (DBG_U32(MB_FLASH) != 0) {
        DBG_U32(MB_FLASH) = DBG_U32(MB_FLASH) - 1;
        DBG_U32(MB_PAGE + 0x50) = 0;
        DBG_U32(MB_PAGE + 0x60) = 0;
    }
    if (DBG_U32(MB_PAD) != 0) {
        DBG_U32(MB_IDLE) = 0;
    } else {
        int32_t n = DBG_I32(MB_IDLE) + 1;
        DBG_I32(MB_IDLE) = n;
        if (!(n < 1001)) DBG_I32(MB_IDLE) = 1000;
    }
}
