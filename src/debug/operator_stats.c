/* Module "operator_stats" (0x8008DA64 .. 0x8008F69C): operator-menu audit pages.  See operator_stats.h. */
#include "gdl_fp.h"
#include "gdl_guest.h"
#include "operator_stats.h"
#include "game/precise_fp.h"

#define U32(a) GVAR(uint32_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define U8(a) GVAR(uint8_t, (a))

#define G_SCR_ROWS 0x8021D31Cu   /* int32 [C]: text rows of the operator screen */
#define G_SCR_COLS 0x8021D324u   /* int32 [C]: text columns */
#define G_OP_MORE 0x802019B8u    /* int32 [C]: menu flag (1: the list is of levels) */
#define G_OP_SHOW 0x802019B4u    /* int32 [C]: menu flag cleared / set around the menu run */
#define G_OP_LED 0x8021D104u     /* uint8 [C]: cleared when the page is left */
#define G_OP_NAME_POS 0x80157030u   /* uint32 [C]: index of the next name of the cycle (0..23) */
#define G_OP_NAME_TABLE 0x80157034u /* gaddr[24] [C]: the names */
#define G_OP_FILE 0x80157094u     /* gaddr [C]: the duplicated string (OpFileOpen) */
#define G_OP_COIN_TABLE 0x80157000u /* float[8] [C]: price per credit */
#define G_OP_LEVEL_TOTALS 0x80156FC0u /* int32[13] [C]: entries of each of the 13 audit groups shown by the level page */
#define G_OP_LEVEL_TITLES 0x80156F8Cu /* gaddr[13] [C]: titles of the groups */
#define G_OP_AUDIT_TABLE 0x80132070u  /* 16 x 12 bytes [C]: text, audit number (byte), colour; terminated by a zero text */
#define G_OP_HIST_TABLE 0x80132288u   /* 35 x 12 bytes [C]: text, histogram audit number (byte +4) */

#define STR_PRESS_MENU 0x8014B578u /* the two menu footer lines */
#define STR_MENU_A 0x8014B4D0u
#define STR_MENU_B 0x8014B49Cu

#define OP_FLAGS 0x8800u

static uint32_t call4(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return gdl_call_i4(fn, a, b, c, d);
}
/* a call with two stack words (the number routine, the histogram text routine) */
static uint32_t call6(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t s0, uint32_t s1)
{
    gdl_guest_regs r = { { a, b, c, d } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack_words = 2;
    gdl_guest_call(fn, &r);
    return r.v0;
}

/* 0x800E7DD4 read with a mask, as the polling loops do */
static uint32_t switches(uint32_t mask) { return call4(FN_OP_SWITCHES, mask, 0, 0, 0); }
#define SW_EXIT 0x600000u  /* the two exit switches */
#define SW_HOLD 0x140000u  /* the two hold switches */

/* the "leave when an exit switch is pressed" wait of the confirmation pages: 90 frames, then only the switch ends it */
static uint32_t wait_confirm(void)
{
    int32_t n = 0x5A - 1;
    for (;;) {
        if (!(n > 0)) {
            if ((int32_t)call4(FN_OP_AUDIT_BUSY, 0, 0, 0, 0) < 2) return 0;
        }
        if (switches(SW_EXIT) & SW_EXIT) return 0;
        call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
        n--;
    }
}

/* 0x8008DA64
 * Page of one histogram: the title line, the buckets (the selected one highlighted) with their counts, the total, then
 * waits for an exit switch.  `entry` is the menu entry (+8: histogram number). */
uint32_t OpHistogramMedian(gaddr entry)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x88);
    gaddr buf = f + 0x18, v68 = f + 0x68, v6c = f + 0x6C;
    uint32_t hist = U32(entry + 8);
    int32_t y = 0, sum = 0;
    call4(FN_OP_MENU_TITLE, I32(G_SCR_ROWS) - 2, STR_PRESS_MENU, STR_MENU_A, OP_FLAGS);
    {
        gdl_guest_regs r = { { hist, buf, 0x50, v68 } };
        r.stack[0] = v6c;
        r.stack[1] = 0x80131E40u;
        r.stack_words = 2;
        gdl_guest_call(FN_OP_HIST_TEXT, &r);
    }
    for (;;) {
        int32_t v = (int32_t)call4(FN_OP_HIST_LINE, (uint32_t)y, buf, 0x4D, 0);
        if (v < 0) break;
        sum += v;
        call4(FN_OP_TEXT, 2, (uint32_t)y + 2, buf, y == I32(v6c) ? 0x1000u : 0x1800u);
        y++;
    }
    y += 3;
    if (I32(v6c) >= 0) {
        call4(FN_OP_HIST_LINE, U32(v6c), buf, 0x50, 0);
        gaddr colon = call4(FN_OP_STRCHR, buf, 0x3A, 0, 0);
        if (colon != 0) {
            U8(colon) = 0;
            call4(FN_OP_TEXT, 0xF, (uint32_t)y, 0x80131E44u, 0x1000);
            call4(FN_OP_TEXT, 0x16, (uint32_t)y, buf, 0x800);
        }
    }
    call4(FN_OP_TEXT, 3, (uint32_t)y, 0x80131E4Cu, 0x800);
    call6(FN_OP_NUMBER, 9, (uint32_t)y, (uint32_t)sum, 5, 3, 0x800);
    for (;;) {
        if (switches(SW_EXIT) & SW_EXIT) break;
        call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x8008DBF4
 * "Press and hold P1 START or TEST" countdown: 30 steps of one frame; returns 1 when the countdown ran out with a hold
 * switch down, 0 when an exit switch was pressed. */
uint32_t OpHoldToClear(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t n = 0x1E;
    do {
        uint32_t sw = switches(SW_EXIT);
        if (sw & SW_EXIT) return 0;
        if (sw & SW_HOLD) {
            int32_t tens = n / 10;
            call4(FN_OP_TEXT_CLEAR, (uint32_t)-1, 5, 0x8014B528u, OP_FLAGS);
            call4(FN_OP_TEXT_CLEAR, (uint32_t)-1, 7, 0x80131E54u, OP_FLAGS);
            call4(FN_OP_TEXT, (uint32_t)-1, 5, 0x80131E70u, OP_FLAGS);
            {
                int32_t x = I32(G_SCR_COLS) - 3;
                x = (int32_t)((uint32_t)x + ((uint32_t)x >> 31));
                call6(FN_OP_NUMBER, (uint32_t)(x >> 1), 6, (uint32_t)tens, 1, 1, OP_FLAGS);
            }
            call4(FN_OP_TEXT_CURSOR, 0x80131E7Cu, OP_FLAGS, 0, 0);
            call4(FN_OP_NUMBER_SMALL, (uint32_t)(n - tens * 10), 1, 1, OP_FLAGS);
            call4(FN_OP_TEXT, (uint32_t)-1, 7, 0x80131E80u, OP_FLAGS);
            n--;
        } else {
            call4(FN_OP_TEXT_CLEAR, (uint32_t)-1, 5, 0x80131E70u, OP_FLAGS);
            call4(FN_OP_TEXT_CLEAR, (uint32_t)-1, 7, 0x80131E80u, OP_FLAGS);
            n = 0x1E;
            {
                int32_t x = I32(G_SCR_COLS) - 3;
                x = (int32_t)((uint32_t)x + ((uint32_t)x >> 31));
                call6(FN_OP_NUMBER, (uint32_t)(x >> 1), 6, 3, 1, 1, OP_FLAGS);
            }
            call4(FN_OP_TEXT_CURSOR, 0x80131E7Cu, OP_FLAGS, 0, 0);
            call4(FN_OP_NUMBER_SMALL, 0, 1, 1, OP_FLAGS);
            call4(FN_OP_TEXT, (uint32_t)-1, 5, 0x8014B528u, OP_FLAGS);
            call4(FN_OP_TEXT, (uint32_t)-1, 7, 0x80131E54u, OP_FLAGS);
        }
        call4(FN_OP_TIME_DELAY, 1, 0, 0, 0);
    } while (n >= 0);
    return 1;
}

/* 0x8008DE1C
 * "CLEARING ALL HISTOGRAMS": after the hold confirmation clears the five audit groups, then waits ~90 frames. */
uint32_t OpClearAllHistograms(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t line = call4(FN_OP_MENU_TITLE0, 0, 0, 0, 0);
    call4(FN_OP_MENU_TITLE, line, STR_PRESS_MENU, STR_MENU_A, OP_FLAGS);
    if (OpHoldToClear() == 0) return 0;
    call4(FN_OP_TEXT, (uint32_t)-1, 9, 0x80131E9Cu, 0x1003);
    call4(FN_OP_TEXT, (uint32_t)-1, 0xB, 0x80131EACu, 0x1003);
    for (int32_t i = 0; i < 5; i++) call4(FN_OP_AUDIT_CLEAR, (uint32_t)i, 0, 0, 0);
    call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
    return wait_confirm();
}

/* 0x8008DF0C
 * Menu title of the histogram pages (a0 != 0: nothing).  The list holds one line, a different one when the menu is of
 * levels (G_OP_MORE).  Returns 0. */
uint32_t OpHistogramMenuBack(uint32_t pressed)
{
    gaddr f;
    uint32_t line;
    if (pressed != 0) return 0;
    f = gdl_guest_frame(0x20);
    U32(f + 0x10) = U32(G_OP_MORE) ? 0x80131EB8u : 0x80131EACu;
    U32(f + 0x14) = 0;
    if (U32(G_OP_SHOW) != 0) {
        line = call4(FN_OP_MENU_LIST, f + 0x10, 0x9000, OP_FLAGS, 0);
    } else {
        line = call4(FN_OP_MENU_LIST, f + 0x10, 0x9000, OP_FLAGS, 4);
        line = call4(FN_OP_MENU_TITLE, line, 0x80131ECCu, STR_MENU_A, OP_FLAGS);
    }
    line = call4(FN_OP_MENU_TITLE, line, 0x80131EE0u, 0x8014B510u, OP_FLAGS);
    call4(FN_OP_MENU_TITLE, line, 0x80131EF4u, 0x8014B568u, OP_FLAGS);
    gdl_guest_frame_release();
    return 0;
}

/* 0x8008DFE4
 * Build and run the menu of the histograms numbered first..last: one line per histogram (text from the audit table),
 * as many as fit on the screen, then, with `extra`, a "clear all" line.  Returns the next histogram number. */
uint32_t OpHistogramMenu(int32_t first, int32_t last, int32_t extra)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x1318);
    gaddr list = f + 0x1058;
    gaddr text = f + 0x18;
    int32_t idx = first;     /* s3 */
    int32_t n = 1;           /* s2: entries made (entry 0 is the back line) */
    gaddr e;

    U32(G_OP_MORE) = 0;
    U32(list + 0) = 0x80131EACu;
    U32(list + 4) = 0x8008DF0Cu;
    if (I32(G_SCR_ROWS) - 8 > 0) {
        e = f + 0x1064;
        do {
            int32_t v = (int32_t)call6(FN_OP_HIST_TEXT, (uint32_t)idx, text, (uint32_t)I32(G_SCR_COLS) - 2, 0, 0, 0x80131E40u);
            U32(e) = text;
            if (v <= 0) {
                /* no text: eight bytes of the default line */
                for (int k = 0; k < 8; k++) U8(text + (uint32_t)k) = U8(0x80131F0Cu + (uint32_t)k);
            }
            while (U8(text++) != 0) { }
            U32(e + 4) = 0x8008DA64u;
            U32(e + 8) = (uint32_t)idx;
            e += 12;
            idx++;
            n++;
            if (last < idx) break;
        } while (!((int32_t)(I32(G_SCR_ROWS) - 8) < n));
    }
    if (extra != 0) {
        int32_t over = (I32(G_SCR_ROWS) - 8) < n;
        if (!over || last < idx) {
            gaddr ent = list + (uint32_t)n * 12u;
            uint32_t s = 0x80131F14u;
            U32(ent) = s;
            if (over) U32(ent) = s + 1;
            n++;
            U32(ent + 4) = 0x8008DE1Cu;
            U32(ent + 8) = (uint32_t)-1;
        }
    }
    {
        gaddr ent = list + (uint32_t)n * 12u;
        U32(ent) = 0;
        U32(ent + 4) = 0;
    }
    U32(G_OP_SHOW) = 0;
    call4(FN_OP_MENU_RUN, list, 0xC, 0, 0);
    gdl_guest_frame_release();
    return (uint32_t)idx;
}

/* 0x8008E1D0
 * "CLEARING LEVEL HISTOGRAMS": as OpClearAllHistograms for the two groups of the level pages. */
uint32_t OpClearLevelHistograms(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t i;
    uint32_t line = call4(FN_OP_MENU_TITLE0, 0, 0, 0, 0);
    call4(FN_OP_MENU_TITLE, line, STR_PRESS_MENU, STR_MENU_A, OP_FLAGS);
    if (OpHoldToClear() == 0) return 0;
    call4(FN_OP_TEXT, (uint32_t)-1, 9, 0x80131F90u, 0x1003);
    call4(FN_OP_TEXT, (uint32_t)-1, 0xB, 0x80131EACu, 0x1003);
    i = 0;
    do { } while ((int32_t)call4(FN_OP_HIST_CLEAR, 0, (uint32_t)i++, 0, 0) >= 0);
    i = 0;
    do { } while ((int32_t)call4(FN_OP_HIST_CLEAR, 1, (uint32_t)i++, 0, 0) >= 0);
    call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
    return wait_confirm();
}

/* The "average time" figure of OpLevelHistograms (level page 0xA) under the precise FP contract: the original's six FP
 * instructions are reported at their raw PCs, and before an enabled cause traps the registers the original holds there
 * are published (A0..A3 are left by the bucket routine and are not part of the state; agent p9b_misc, 2026-11-17):
 *     0x8008E4A4 CVT.S.W f0 = b; 0x8008E4A8 DIV.S f1 = f0 / f1 (price); 0x8008E4B0 C.LT.S 0 < f1;
 *     0x8008E4C0 CVT.S.W f0 = a; 0x8008E4C4 DIV.S f0 = f0 / f1; 0x8008E4C8 TRUNC.W.S f2 = f0 */
typedef struct OpAvgBank {
    uint32_t a, b, ratio, group, col, x, y;
    gaddr counts;
    uint32_t f0, f1;
    int v1_zero; /* MOVE v1, zero in the C.LT.S branch delay slot has run */
} OpAvgBank;

static void op_avg_publish(const OpAvgBank *k)
{
    gdl_guest_gpr_out_set(2u, (uint64_t)(int64_t)(int32_t)k->b);              /* V0: second bucket */
    if (k->v1_zero) gdl_guest_gpr_out_set(3u, 0u);                           /* V1 */
    gdl_guest_gpr_out_set(8u, (uint64_t)(int64_t)(int32_t)G_OP_COIN_TABLE);   /* T0 */
    gdl_guest_gpr_out_set(9u, k->ratio);                                     /* T1 */
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)k->a);             /* S0: first bucket */
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)(int32_t)k->col);
    gdl_guest_gpr_out_set(18u, (uint64_t)(int64_t)(int32_t)k->group);
    gdl_guest_gpr_out_set(19u, (uint64_t)(int64_t)(int32_t)k->y);
    gdl_guest_gpr_out_set(20u, (uint64_t)(int64_t)(int32_t)k->x);
    gdl_guest_gpr_out_set(21u, UINT64_C(0xFFFFFFFF88888889));               /* S5: 1/60 multiplier */
    gdl_guest_gpr_out_set(22u, (uint64_t)(int64_t)(int32_t)k->counts);        /* S6 */
    gdl_guest_gpr_out_set(23u, 0xAu);                                        /* S7: level */
    gdl_guest_gpr_out_set(30u, UINT64_C(0xFFFFFFFF80130000));               /* FP */
    gdl_guest_fpr_out_set(0u, (gdl_guest_fpr_read64(0u) & UINT64_C(0xFFFFFFFF00000000)) | k->f0);
    if (gdl_guest_cp0_read32(12u) & 0x04000000u) /* f1 is its own lane only with FR=1 */
        gdl_guest_fpr_out_set(1u, (gdl_guest_fpr_read64(1u) & UINT64_C(0xFFFFFFFF00000000)) | k->f1);
}
static uint32_t op_avg_enabled(void)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
           (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u);
}
/* report one FP instruction; an enabled cause traps there after the bank is published */
static void op_avg_report(const OpAvgBank *k, uint32_t causes, uint32_t pc)
{
    if (causes & op_avg_enabled()) op_avg_publish(k);
    gdl_guest_fp_instruction(causes, pc);
}
/* host operation of one DIV.S with its V/Z/O causes (a NaN operand is Invalid) */
static float op_avg_div(float n, float d, uint32_t *causes)
{
    const unsigned before = _mm_getcsr();
    _mm_setcsr(before & ~0x3Fu);
    const float v = pfp_div_op(n, d);
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    *causes = pfp_causes_of(flags) | ((pfp_is_nan(n) || pfp_is_nan(d)) ? GDL_FP_INVALID : 0u);
    return v;
}
/* seconds of the average time per credit: bucket a / (bucket b / price), 0 unless the rate is positive */
static int32_t op_avg_time(OpAvgBank *k, float price)
{
    uint32_t causes;
    const float fb = (float)(int32_t)k->b;
    k->f0 = gdl_fbits(fb);
    k->f1 = gdl_fbits(price);                                /* LWXC1 f1, ratio(t0) */
    op_avg_report(k, 0u, 0x8008E4A4u);                       /* CVT.S.W: Inexact only */
    const float rate = op_avg_div(fb, price, &causes);
    op_avg_report(k, causes, 0x8008E4A8u);                   /* DIV.S f1 = b / price */
    k->f1 = gdl_fbits(rate);
    k->f0 = 0u;
    op_avg_report(k, pfp_is_nan(rate) ? GDL_FP_INVALID : 0u, 0x8008E4B0u); /* C.LT.S 0 < rate */
    k->v1_zero = 1;
    if (!(0.0f < rate))
        return 0;
    const float fa = (float)(int32_t)k->a;
    k->f0 = gdl_fbits(fa);
    op_avg_report(k, 0u, 0x8008E4C0u);                       /* CVT.S.W */
    const float q = op_avg_div(fa, rate, &causes);
    op_avg_report(k, causes, 0x8008E4C4u);                   /* DIV.S f0 = a / rate (rate > 0: no Z) */
    k->f0 = gdl_fbits(q);
    const int invalid = q != q || q >= 2147483648.0f || q < -2147483648.0f;
    op_avg_report(k, invalid ? GDL_FP_INVALID : 0u, 0x8008E4C8u); /* TRUNC.W.S */
    return invalid ? 0x7FFFFFFF : (int32_t)q;
}

/* 0x8008E2D4
 * Page of one level (or the totals: entry +8 = 0xA, the "average time" figures; 0xB the 99-capped counts): the level
 * title, the numbered columns and the audit counts of the 13 groups; waits for an exit switch. */
uint32_t OpLevelHistograms(gaddr entry)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x88);
    gaddr buf = f + 0x10;
    uint32_t level = U32(entry + 8);
    int32_t x = 0xF, y = 6;
    int32_t i, group;
    uint32_t ratio;
    gaddr names, counts;

    call4(FN_OP_MENU_TITLE, (uint32_t)I32(G_SCR_ROWS) - 2, STR_PRESS_MENU, STR_MENU_A, OP_FLAGS);
    call4(FN_OP_TEXT, (uint32_t)-1, 1, U32(entry), 0x1003);
    call4(FN_OP_TEXT, 7, (uint32_t)y, 0x80131FA0u, 0x800);
    i = 0;
    do {
        int32_t k = i + 1;
        call4(FN_OP_SPRINTF, buf, 0x80131FA8u, (uint32_t)k, 0);
        call4(FN_OP_TEXT, (uint32_t)(x + (i * 8 - i)), (uint32_t)y, buf, 0x800);
        i = k;
    } while (i < 6);
    x = 3;
    y = 8;
    names = 0x80156F8Cu;
    counts = G_OP_LEVEL_TOTALS;
    for (i = 0; i < 13; i++) {
        if (I32(counts) > 0) {
            call4(FN_OP_TEXT, (uint32_t)x, (uint32_t)y, U32(names), 0x1800);
            y += 2;
        }
        names += 4;
        counts += 4;
    }
    ratio = (call4(FN_OP_AUDIT_GET, 0x1E, 0, 0, 0) & 0x38u) >> 1;
    y = 8;
    x = 0xF;
    group = 0;
    counts = G_OP_LEVEL_TOTALS;
    for (;;) {
        int32_t cnt = I32(counts);
        x = 0xF;
        if (cnt > 0) {
            int32_t col = 0;
            do {
                if (col == 6) { x = 0xF; y += 2; }
                if (level == 0xA) {
                    OpAvgBank k = { 0 };
                    k.a = call4(FN_OP_HIST_BUCKET, 0, (uint32_t)group, 0, 0);
                    k.b = call4(FN_OP_HIST_BUCKET, 1, (uint32_t)group, 0, 0);
                    k.ratio = ratio; k.group = (uint32_t)group; k.col = (uint32_t)col;
                    k.x = (uint32_t)x; k.y = (uint32_t)y; k.counts = counts;
                    const int32_t v = op_avg_time(&k, GVAR(float, G_OP_COIN_TABLE + ratio));
                    call4(FN_OP_SPRINTF, buf, 0x80131FACu, (uint32_t)(v / 60), (uint32_t)(v - (v / 60) * 60));
                } else if (level == 0xB) {
                    int32_t v = (int32_t)call4(FN_OP_HIST_TOTAL, 0, (uint32_t)group, 0, 0);
                    call4(FN_OP_SPRINTF, buf, 0x80131FA8u, (uint32_t)(v < 100 ? v : 99), 0);
                } else {
                    int32_t v = (int32_t)call4(FN_OP_HIST_BUCKET, level, (uint32_t)group, 0, 0);
                    if (level != 0) {
                        call4(FN_OP_SPRINTF, buf, 0x80131FA8u, (uint32_t)v, 0);
                    } else {
                        call4(FN_OP_SPRINTF, buf, 0x80131FACu, (uint32_t)(v / 60), (uint32_t)(v - (v / 60) * 60));
                    }
                }
                call4(FN_OP_TEXT, (uint32_t)x, (uint32_t)y, buf, 0x1C00);
                group++;
                col++;
                x += 7;
            } while (col < I32(counts));
            y += 2;
        }
        counts += 4;
        if (!(counts < G_OP_LEVEL_TOTALS + 0x34)) break;
    }
    for (;;) {
        if (switches(SW_EXIT) & SW_EXIT) break;
        call4(FN_OP_WAIT_FRAME, 0, 0, 0, 0);
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x8008E618
 * Menu of the level histogram pages: the back line, the pages for level 1 (counts), 0 (times), 0xA (average time) and
 * 0xB (totals) and the "clear level histograms" line, run through the menu routine.  Returns nothing. */
void OpLevelMenu(uint32_t pressed)
{
    gaddr f = gdl_guest_frame(0x10B0);
    gaddr e = f + 0x1050;
    (void)pressed;
    U32(G_OP_MORE) = 1;
    U32(e + 0x00) = 0x80131EB8u;   /* back line */
    U32(e + 0x04) = 0x8008DF0Cu;
    U32(e + 0x0C) = 0x80131FB4u;
    U32(e + 0x18) = 0x80131FCCu;
    U32(e + 0x24) = 0x80131FE0u;
    U32(e + 0x2C) = 0xA;
    U32(e + 0x30) = 0x80131FF4u;
    U32(e + 0x38) = 0xB;
    U32(e + 0x3C) = 0x8013200Cu;
    U32(e + 0x40) = 0x8008E1D0u;   /* clear level histograms */
    U32(G_OP_SHOW) = 1;
    U32(e + 0x20) = 1;
    U32(e + 0x10) = 0x8008E2D4u;
    U32(e + 0x14) = 0;
    U32(e + 0x1C) = 0x8008E2D4u;
    U32(e + 0x28) = 0x8008E2D4u;
    U32(e + 0x34) = 0x8008E2D4u;
    U32(e + 0x48) = 0;
    U32(e + 0x4C) = 0;
    call4(FN_OP_MENU_RUN, e, 0xC, 0, 0);
    gdl_guest_frame_release();
}
