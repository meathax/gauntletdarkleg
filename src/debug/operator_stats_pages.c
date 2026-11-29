/* Module "operator_stats", part 2 (0x8008E6EC .. 0x8008F69C): the page loops of the operator menu (histogram menu,
 * play percentage, "more stats", histograms, messages), the combined entry point and the small helpers. */
#include "gdl_fp.h"
#include "gdl_guest.h"
#include "operator_stats.h"

#define U32(a) GVAR(uint32_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define U8(a) GVAR(uint8_t, (a))

#define G_SCR_ROWS 0x8021D31Cu   /* int32 [C]: text rows of the operator screen */
#define G_SCR_COLS 0x8021D324u   /* int32 [C]: text columns */
#define G_OP_LED 0x8021D104u     /* uint8 [C]: cleared when the audits were cleared */
#define G_OP_NAME_POS 0x80157030u   /* uint32 [C]: index of the next name of the cycle (0..23) */
#define G_OP_NAME_TABLE 0x80157034u /* gaddr[24] [C]: the names */
#define G_OP_FILE 0x80157094u       /* gaddr [C]: the FILE of the camera-data file (module demo_record) */
#define G_OP_AUDIT_TABLE 0x80132070u  /* 16 x 12 bytes [C]: text, audit number (byte +4), colour (+8); first text 0: none */
#define G_OP_HIST_TABLE 0x80132288u   /* 35 x 12 bytes [C]: text, audit number (byte +4) */

#define STR_PRESS_MENU 0x8014B578u
#define STR_MENU_A 0x8014B4D0u
#define STR_MENU_B 0x8014B49Cu
#define OP_FLAGS 0x8800u
#define SW_EXIT 0x600000u
#define SW_HOLD 0x140000u

static uint32_t call4(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return gdl_call_i4(fn, a, b, c, d);
}
static uint32_t call6(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t s0, uint32_t s1)
{
    gdl_guest_regs r = { { a, b, c, d } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = 2;
    gdl_guest_call(fn, &r);
    return r.v0;
}
static uint32_t switches(uint32_t mask) { return call4(FN_OP_SWITCHES, mask, 0, 0, 0); }

/* 0x8008E6EC
 * Histogram menu of the pages 0..3 (OpHistogramMenu until it returns 4 or more), then the level menu. */
void OpHistogramMenuRun(uint32_t pressed)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t v = 0;
    gdl_guest_frame(0x18); /* the callees keep the addresses of their frames: this one has the original's frame below the caller */
    do {
        v = (int32_t)OpHistogramMenu(v, 4, (int32_t)pressed);
    } while (v < 4);
    OpLevelMenu(pressed);
    gdl_guest_frame_release();
}

/* 0x8008E734
 * Weighted sum of the audit counters 8..11: (n + 1) * counter(8 + n) over n = 0..3.  (No caller in the game.) */
uint32_t OpAuditWeightedSum(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t sum = 0;
    for (int16_t n = 3; n >= 0; n--)
        for (int16_t k = n; k >= 0; k--)
            sum += (int32_t)call4(FN_OP_AUDIT_GET, (uint32_t)(n + 8), 0, 0, 0);
    return (uint32_t)sum;
}

/* 0x8008E7BC
 * Average time per coin: the weighted sum of the audit counters 8..11 (1..4 times the counter) times 60, divided by the
 * low half of the coin count.  0 when no coin is known. */
uint32_t OpAuditPerCoin(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t coins = call4(FN_OP_COINS, 0, 0, 0, 0);
    uint32_t sum, d;
    if (coins == 0) return 0;
    sum = call4(FN_OP_AUDIT_GET, 8, 0, 0, 0);
    for (int32_t i = 1; i < 4;) {
        uint32_t v = call4(FN_OP_AUDIT_GET, (uint32_t)(i + 8), 0, 0, 0);
        i++;
        sum += (uint32_t)i * v;
    }
    d = coins & 0xFFFFu;
    /* the original traps (break 7) on a zero divisor */
    return (sum * 60u) / d;
}

/* 0x8008E84C
 * "PERCENTAGE PLAY" line at (x, y): the coin-in share of the play counters (audit 8..11 against audit 7) as a
 * percentage with one decimal, its rating text, and the "TOTAL COINS" / "AVG TIME/COIN" lines. */
void OpPercentagePlay(int32_t x, int32_t y)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t flags = 0x1C00;
    int32_t plays = 0, s0, s1, a1;
    int16_t pct, tenth;
    for (int32_t i = 0; i < 4; i++) plays += (int32_t)call4(FN_OP_AUDIT_GET, (uint32_t)(i + 8), 0, 0, 0);
    a1 = plays + (int32_t)call4(FN_OP_AUDIT_GET, 7, 0, 0, 0);
    s1 = (int32_t)(((uint32_t)plays & 0xFFFFu) * 25u * 4u);
    if (a1 == 0) {
        s0 = 0;
        s1 = 0;
    } else {
        /* the original traps (break 6) on INT_MIN / -1 */
        int32_t q = s1 / a1;
        int32_t rem = s1 - (int32_t)(int16_t)q * a1;
        s0 = q;
        s1 = (rem * 10) / a1;
    }
    call4(FN_OP_TEXT, (uint32_t)(int32_t)(int16_t)x, (uint32_t)((int32_t)(int16_t)y + 2), 0x80132024u, flags);
    s0 = (int16_t)s0;
    call4(FN_OP_NUMBER_SMALL, (uint32_t)s0, 0xB, 3, flags);
    s1 = (int16_t)s1;
    pct = (int16_t)s0;
    tenth = (int16_t)s1;
    if (s1 != 0) {
        call4(FN_OP_TEXT_CURSOR, 0x80131E7Cu, flags, 0, 0);
        call4(FN_OP_NUMBER_SMALL, (uint32_t)s1, 1, 3, flags);
    }
    call4(FN_OP_TEXT_CURSOR, 0x80132038u, flags, 0, 0);
    if (pct >= 0x42) {
        call4(FN_OP_TEXT_CURSOR, 0x8013203Cu, flags, 0, 0);
    } else if (!(pct < 0x32)) {
        call4(FN_OP_TEXT_CURSOR, 0x80132040u, flags, 0, 0);
    } else if (pct < 0x22 && (int32_t)pct + (int32_t)tenth != 0) {
        call4(FN_OP_TEXT_CURSOR, 0x80132044u, flags, 0, 0);
    }
    {
        int32_t sx = (int16_t)x, sy = (int16_t)y;
        uint32_t coins;
        call4(FN_OP_TEXT, (uint32_t)sx, (uint32_t)sy, 0x80132048u, flags);
        coins = call4(FN_OP_COINS, 0, 0, 0, 0);
        call4(FN_OP_NUMBER_SMALL, coins, 0xB, 3, flags);
        if (coins != 0) {
            call4(FN_OP_TEXT, (uint32_t)(sx + 1), (uint32_t)(sy + 1), 0x8013205Cu, flags);
            call4(FN_OP_DRAW_MINSEC, OpAuditPerCoin(), 6, flags, 0);
        }
    }
}

/* 0x8008EAA8
 * "More stats" page: the 16 audit lines of the table at 0x80132070 with their counters, the percentage-play block and
 * the footer; with the hold switches it clears the counters of the table (and audits 2, 3, 4).  Runs until an exit
 * switch is pressed (and no clear is armed).  `pressed`: the page was entered with a hold switch down. */
void OpMoreStats(uint32_t pressed)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t armed = 0;       /* s7: the clear confirmation is armed */
    int32_t redraw = 1;      /* s0 */
    uint32_t line = (uint32_t)(I32(G_SCR_ROWS) - 2);
    uint32_t first = U32(G_OP_AUDIT_TABLE);
    for (;;) {
        call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
        if (pressed != 0 && armed == 0) {
            if (!(switches(0) & SW_HOLD)) {
                pressed = 0;
                armed = 1;
                redraw = 1;
            }
        }
        if (armed != 0 && (switches(0) & SW_EXIT) && (switches(0) & SW_HOLD)) {
            while (switches(0) & SW_EXIT) call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
            if (first != 0) {
                gaddr p = G_OP_AUDIT_TABLE;
                do {
                    call4(FN_OP_AUDIT_SET, U8(p + 4), 0, 0, 0);
                    p += 0xC;
                } while (U32(p) != 0);
            }
            call4(FN_OP_AUDIT_SET, 2, 0, 0, 0);
            call4(FN_OP_AUDIT_SET, 3, 0, 0, 0);
            call4(FN_OP_AUDIT_SET, 4, 0, 0, 0);
            U8(G_OP_LED) = 0;
            armed = 0;
            call4(FN_OP_VIDEO_RESET, 0, 0, 0, 0);
            line = call4(FN_OP_MENU_LIST, 0x80132248u, 0x9000, OP_FLAGS, 4);
            redraw = 1;
        }
        if (switches(SW_EXIT) & SW_EXIT) {
            if (armed == 0 || !(switches(0) & SW_HOLD)) {
                call4(FN_OP_TEXT_CLEAR, 0x1B, 0xC, 0x8013225Cu, 0x1000);
                return;
            }
        }
        if (redraw != 0) {
            int32_t y = 3, widest = 0;
            gaddr p;
            for (int32_t i = 0; i < 16; i++) {
                int32_t n = (int32_t)call4(FN_OP_STRLEN, U32(G_OP_AUDIT_TABLE + (uint32_t)i * 12u), 0, 0, 0);
                if (widest < n) widest = n;
            }
            p = G_OP_AUDIT_TABLE;
            for (int32_t i = 0; i < 16; i++, p += 12) {
                uint32_t colour = U32(p + 8);
                uint32_t audit = U8(p + 4);
                uint32_t v;
                call4(FN_OP_TEXT, 3, (uint32_t)y, U32(p), colour);
                call4(FN_OP_TEXT, (uint32_t)(widest + 3), (uint32_t)y, 0x80131E3Cu, colour);
                v = call4(FN_OP_AUDIT_GET, audit, 0, 0, 0) & 0xFFFFu;
                call4(FN_OP_NUMBER_SMALL, v, 0xB, 3, colour);
                if (audit == 0x1B && !(v < 0x4C)) call4(FN_OP_TEXT, 0x1B, 0xC, 0x8013225Cu, 0x9000);
                y++;
            }
            OpPercentagePlay(3, y + 1);
            line = call4(FN_OP_MENU_TITLE, line, 0x80131E2Cu, STR_MENU_A, OP_FLAGS);
            if (armed != 0) line = call4(FN_OP_MENU_TITLE, line, 0x8013226Cu, STR_MENU_B, OP_FLAGS);
            redraw = 0;
        }
    }
}

/* 0x8008EDC8
 * Histograms page: the counters of the 35 audit histograms (zeros hidden), laid out in columns; with the hold switches
 * it clears them.  Runs until an exit switch is pressed (and no clear is armed). */
void OpHistograms(uint32_t pressed)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t armed = 0, redraw = 0, widest = 0;
    int32_t vals[0x23];
    int32_t i;
    gaddr p;
    for (i = 0, p = G_OP_HIST_TABLE; i < 0x23; i++, p += 0xC) {
        int32_t n = (int32_t)call4(FN_OP_STRLEN, U32(p), 0, 0, 0);
        if (widest < n) widest = n;
        vals[i] = (int32_t)call4(FN_OP_AUDIT_GET, U8(p + 4), 0, 0, 0);
        if (vals[i] != 0) redraw++;
    }
    if (redraw == 0) return;
    for (;;) {
        call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
        if (pressed != 0 && armed == 0) {
            if (!(switches(0) & SW_HOLD)) {
                pressed = 0;
                armed = 1;
                redraw = 1;
            }
        }
        if (switches(SW_EXIT) & SW_EXIT) {
            if (armed == 0) return;
            if (!(switches(0) & SW_HOLD)) return;
        }
        if ((switches(0) & SW_EXIT) && (switches(0) & SW_HOLD) && armed != 0) {
            while (switches(0) & SW_EXIT) call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
            for (i = 0; i < 0x23; i++) {
                vals[i] = 0;
                call4(FN_OP_AUDIT_SET, (uint32_t)(i + 0x27), 0, 0, 0);
            }
            armed = 0;
            redraw = 1;
        }
        if (redraw != 0) {
            int32_t row = 3, col = 4, limit, spill;
            uint32_t line;
            call4(FN_OP_VIDEO_RESET, 0, 0, 0, 0);
            line = call4(FN_OP_MENU_LIST, 0x801326C8u, 0x9000, OP_FLAGS, 0);
            limit = (int32_t)line - 2;
            spill = (((int32_t)line - 5) * 2) < redraw;
            p = G_OP_HIST_TABLE;
            for (i = 0; i < 0x23; i++, p += 0xC) {
                if (vals[i] != 0) {
                    call4(FN_OP_TEXT, (uint32_t)col, (uint32_t)row, U32(p), 0);
                    call6(FN_OP_NUMBER, (uint32_t)(col + widest + 2), (uint32_t)row, (uint32_t)vals[i], 3, 1, 0x1800);
                    row++;
                    if (!(row < limit)) {
                        if (spill == 0) {
                            int32_t half = I32(G_SCR_COLS);
                            half = (int32_t)((uint32_t)half + ((uint32_t)half >> 31)) >> 1;
                            if (widest + 8 < half) col = half;
                            else col = col + 8 + widest;
                        } else {
                            col = col + 8 + widest;
                        }
                        row = 3;
                    }
                }
            }
            line = call4(FN_OP_MENU_TITLE, line, 0x801326E0u, STR_MENU_A, OP_FLAGS);
            if (armed != 0) line = call4(FN_OP_MENU_TITLE, line, 0x8013226Cu, STR_MENU_B, OP_FLAGS);
            redraw = 0;
        }
    }
}

/* 0x8008F0D8
 * Messages page ("Waiting for writes to complete..."): lists the stored messages (the printable characters of each,
 * the selected one highlighted) and, with the hold switches, clears them all, counting down while the audit writes
 * finish. */
void OpMessages(uint32_t pressed)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x98);
    gaddr buf = f + 0x18, len = f + 0x68;
    int32_t armed = 0, redraw = 1, count;
    uint32_t line = call4(FN_OP_MENU_TITLE0, 0, 0, 0, 0);
    int32_t i = 0;
    for (;;) {
        gaddr rec = call4(FN_OP_MSG_FIND, (uint32_t)i, 0, 0, 0);
        count = i;
        if (rec == 0) break;
        call4(FN_OP_MSG_DROP, (uint32_t)i, 0, 0, 0);
        i++;
    }
    for (;;) {
        int32_t cleared;
        call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
        if (pressed != 0 && armed == 0) {
            if (!(switches(0) & SW_HOLD)) {
                pressed = 0;
                armed = 1;
                redraw = 1;
            }
        }
        if (switches(SW_EXIT) & SW_EXIT) {
            if (armed == 0) break;
            if (!(switches(0) & SW_HOLD)) break;
        }
        if (redraw != 0) {
            int32_t row = 3;
            uint32_t sel;
            call4(FN_OP_VIDEO_RESET, 0, 0, 0, 0);
            line = call4(FN_OP_MENU_LIST, 0x801326F0u, 0x9000, OP_FLAGS, 0);
            sel = call4(FN_OP_AUDIT_GET, 0x4E, 0, 0, 0);
            i = 0;
            if (count > 0) {
                do {
                    gaddr rec = call4(FN_OP_MSG_FIND, (uint32_t)i, len, 0, 0);
                    if (rec != 0) {
                        int32_t k;
                        if (U32(len) >= 0x4B) U32(len) = 0x4A;
                        call6(FN_OP_NUMBER, 2, (uint32_t)row, (uint32_t)i, 2, 1, sel == (uint32_t)i ? 0x1C00u : 0u);
                        call4(FN_OP_TEXT_CURSOR, 0x80131E3Cu, 0, 0, 0);
                        k = 0;
                        if (I32(len) > 0) {
                            do {
                                uint32_t c = U8(rec + (uint32_t)k);
                                if (c == 0) break;
                                U8(buf + (uint32_t)k) = (c - 0x20u < 0x5Fu) ? (uint8_t)c : 0x2E;
                                k++;
                            } while (k < I32(len));
                        }
                        U8(buf + (uint32_t)k) = 0;
                        call4(FN_OP_MSG_DROP, (uint32_t)i, 0, 0, 0);
                        call4(FN_OP_TEXT_CURSOR, buf, 0, 0, 0);
                    }
                    i++;
                    row++;
                } while (i < count);
            }
            if (armed != 0) line = call4(FN_OP_MENU_TITLE, line, 0x80132704u, STR_MENU_B, OP_FLAGS);
            redraw = 0;
        }
        if (!(switches(0) & SW_EXIT)) continue;
        if (!(switches(0) & SW_HOLD)) continue;
        cleared = 0;
        if (armed == 0) continue;
        while (switches(0) & SW_EXIT) call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
        for (i = 0; i < count; i++) {
            gaddr rec = call4(FN_OP_MSG_FIND, (uint32_t)i, 0, 0, 0);
            if (rec != 0 && U8(rec) != 0) {
                U8(rec) = 0;
                call4(FN_OP_MSG_CLEAR, (uint32_t)i, 0, 0, 0);
                cleared++;
            } else {
                call4(FN_OP_MSG_DROP, (uint32_t)i, 0, 0, 0);
            }
        }
        call4(FN_OP_AUDIT_SET, 0x4E, 0, 0, 0);
        armed = 0;
        redraw = 1;
        if (cleared == 0) continue;
        {
            int32_t n = cleared * 90;
            call4(FN_OP_TEXT, (uint32_t)(((uint32_t)(I32(G_SCR_COLS) - 0x27)) >> 1), (uint32_t)line - 2, 0x8013271Cu, 0x1C00);
            for (i = (int32_t)line - 1; i < I32(G_SCR_ROWS) - 1; i++)
                call4(FN_OP_BOX_CLEAR, 2, (uint32_t)i, (uint32_t)(I32(G_SCR_COLS) - 2), 0);
            for (;;) {
                if ((int32_t)call4(FN_OP_AUDIT_BUSY, 0, 0, 0, 0) < 2) break;
                call4(FN_OP_TIME_DELAY, 0, 0, 0, 0);
                call6(FN_OP_NUMBER, (uint32_t)((((uint32_t)(I32(G_SCR_COLS) - 0x27)) >> 1) + 0x21), line - 2, (uint32_t)(n / 60), 4, 1, 0x1C00);
                n = n > 0 ? n - 1 : 0;
            }
        }
    }
    gdl_guest_frame_release();
}

/* 0x8008F510
 * The four audit pages in turn. */
void OpStatsPages(uint32_t pressed)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    OpMoreStats(pressed);
    OpHistograms(pressed);
    OpMessages(pressed);
    OpHistogramMenuRun(pressed);
    gdl_guest_frame_release();
}

/* 0x8008F54C
 * Keep the language setting (audit 0x1E) valid for `table` (0: the default table at 0x80132740). */
void OpLanguageSync(gaddr table)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t cur, v;
    if (table == 0) table = 0x80132740u;
    cur = (int32_t)call4(FN_OP_AUDIT_GET, 0x1E, 0, 0, 0);
    v = (int32_t)call4(FN_OP_LANG_FIND, table, (uint32_t)cur, 0, 0);
    if (v < 0) v = (int32_t)call4(FN_OP_LANG_DEFAULT, table, 0, 0, 0);
    if (v != cur) call4(FN_OP_AUDIT_SET, 0x1E, (uint32_t)v, 0, 0);
}

/* 0x8008F5C4
 * Copy the next of the 24 names to the player's name (player +0x208) and advance the cycle.  Returns the copy's
 * result (the destination). */
uint32_t OpNextName(gaddr player)
{
    uint32_t pos = U32(G_OP_NAME_POS);
    if (!(pos < 0x18)) U32(G_OP_NAME_POS) = 0;
    pos = U32(G_OP_NAME_POS);
    U32(G_OP_NAME_POS) = pos + 1;
    return call4(FN_OP_STRCPY, player + 0x208, U32(G_OP_NAME_TABLE + pos * 4), 0, 0);
}

/* 0x8008F614
 * Open the camera-data (demo) file: close the file kept in G_OP_FILE, fopen(name, mode) and keep the new FILE.
 * Returns the FILE (0 when it could not be opened). */
uint32_t OpFileOpen(gaddr s, uint32_t n)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t v;
    if (U32(G_OP_FILE) != 0) call4(FN_OP_FCLOSE, U32(G_OP_FILE), 0, 0, 0);
    v = call4(FN_OP_FOPEN, s, n, 0, 0);
    U32(G_OP_FILE) = v;
    return v;
}

/* 0x8008F66C
 * Close the kept file (fclose) and clear the pointer. */
void OpFileClose(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    call4(FN_OP_FCLOSE, U32(G_OP_FILE), 0, 0, 0);
    U32(G_OP_FILE) = 0;
}
