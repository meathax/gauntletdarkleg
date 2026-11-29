/* Value steppers used by the debug viewers: change a value while a player
 * holds a direction, with a repeat delay. */
#include "gdl_fp.h"
#include "object_glue.h"
#include "mb_assets.h"
#include "libc/gdl_libc.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

/* True when stepping is blocked: the repeat timer is running, the lock is
 * set, or bit 0 of the game flags is set (tested in this order). */
static inline int step_blocked(void)
{
    if (GVAR(uint32_t, G_STEP_REPEAT_TIMER) != 0)
        return 1;
    if (GVAR(uint32_t, G_STEP_LOCK) != 0)
        return 1;
    return (GVAR(uint32_t, G_GAME_FLAGS) & 1) != 0;
}

/* 0x80067430
 * Step an integer in the range min .. limit - 1 with wrap-around.  use_b
 * selects the second pair of switches.  "Up" is tested first and "down"
 * afterwards on the result, so holding both steps up and back down (each with
 * its own wrap).  Every step restarts the repeat timer. */
int32_t DebugStepInt(int32_t use_b, int32_t player, int32_t value, int32_t min, int32_t limit)
{
    const uint32_t *switches = GPTR(const uint32_t, G_PLAYER_SWITCHES);

    if (step_blocked())
        return value;
    if (switches[player] & (use_b ? SW_STEP_UP_B : SW_STEP_UP_A)) {
        value++;
        if (!(value < limit))
            value = min;
        GVAR(uint32_t, G_STEP_REPEAT_TIMER) = GVAR(uint32_t, G_STEP_REPEAT_DELAY);
    }
    if (switches[player] & (use_b ? SW_STEP_DOWN_B : SW_STEP_DOWN_A)) {
        value--;
        GVAR(uint32_t, G_STEP_REPEAT_TIMER) = GVAR(uint32_t, G_STEP_REPEAT_DELAY);
        if (value < min)
            value = limit - 1;
    }
    return value;
}

/* 0x8006751C
 * The same for a float: step up by "step" and wrap to min when the result
 * is above max; step down and wrap to max when it is below min. */
float DebugStepFloat(int32_t use_b, int32_t player, float value, float step, float min, float max)
{
    const uint32_t *switches = GPTR(const uint32_t, G_PLAYER_SWITCHES);

    if (step_blocked())
        return value;
    if (switches[player] & (use_b ? SW_STEP_UP_B : SW_STEP_UP_A)) {
        value = gfp_add(value, step, 0x8006758Cu);
        GVAR(uint32_t, G_STEP_REPEAT_TIMER) = GVAR(uint32_t, G_STEP_REPEAT_DELAY);
        if (!gfp_le(value, max, 0x8006759Cu))
            value = min;
    }
    if (switches[player] & (use_b ? SW_STEP_DOWN_B : SW_STEP_DOWN_A)) {
        value = gfp_sub(value, step, 0x800675DCu);
        GVAR(uint32_t, G_STEP_REPEAT_TIMER) = GVAR(uint32_t, G_STEP_REPEAT_DELAY);
        if (!gfp_le(min, value, 0x800675ECu))
            value = max;
    }
    return value;
}

/* 0x80067694
 * Reset the state of the debug viewers: look up the viewer asset, clear the
 * selection tables and counters, and arm the steppers with a start-up delay
 * of 15 ticks and a repeat delay of 8. */
void DebugViewersReset(void)
{
    uint32_t *a = GPTR(uint32_t, G_VIEWER_TABLE_A);
    uint32_t *b = GPTR(uint32_t, G_VIEWER_TABLE_B);
    uint32_t *c = GPTR(uint32_t, G_VIEWER_TABLE_C);
    uint32_t *d = GPTR(uint32_t, G_VIEWER_TABLE_D);
    int i;

    GVAR(uint32_t, G_VIEWER_ASSET) = gdl_call_i4(FN_MB_ASSETS_800A784C, G_VIEWER_EC68, G_VIEWER_EC6C, 0, 0);
    GVAR(uint32_t, G_VIEWER_EAF0) = 0;
    for (i = 0; i < 16; i++) {
        a[i] = 0;
        b[i] = 0;
        c[i] = 0;
    }
    for (i = 0; i < 20; i++) {
        c[i] = 0;
        d[i] = 0;
    }
    GVAR(uint32_t, G_VIEWER_EC3C) = 0;
    GVAR(uint32_t, G_VIEWER_EC70) = 0;
    GVAR(uint32_t, G_STEP_REPEAT_TIMER) = 15;
    GVAR(uint32_t, G_STEP_REPEAT_DELAY) = 8;
    GVAR(uint32_t, G_VIEWER_EC40) = 0;
    GVAR(uint32_t, G_VIEWER_EC48) = 0;
    GVAR(uint32_t, G_VIEWER_EAD4) = 0;
}

/* ---- game clock ---- */

/* 0x80067294
 * Timer callback (every 1000 us): advance the game clock by the CP0 Count
 * ticks since the last call (the Count runs at half the CPU rate, hence the
 * 2.0 / cpu_hz seconds per tick) unless the clock is frozen, derive the
 * millisecond counter, and every fourth millisecond run the slow services. */
void GameClockTick(void)
{
    uint32_t count;

    GVAR(uint32_t, OG_CLOCK_TIMER + 0x10) = 1000;
    gdl_call_i4(FN_TIMER_REGISTER, OG_CLOCK_TIMER, 0, 0, 0);
    count = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    if (!(GVAR(uint32_t, G_GAME_FLAGS) & OG_FLAG_CLOCK_FROZEN)) {
        int32_t diff = (int32_t)(count - GVAR(uint32_t, OG_CLOCK_COUNT_PREV));
        double ticks = gfp_cvt_d_w(diff, 0x800672E8u);
        float hz, seconds_per_tick, step_ticks;
        float ms;

        if (diff < 0)
            ticks = gfp_add_d(ticks, 4294967296.0, 0x80067300u); /* the Count wrapped */
        hz = gfp_cvt_s_w(GVAR(int32_t, OG_CLOCK_HZ), 0x80067310u);
        seconds_per_tick = gfp_div(2.0f, hz, 0x80067314u);
        step_ticks = gfp_cvt_s_d(ticks, 0x80067320u);
        GVAR(float, OG_CLOCK_GAME_TIME) = gfp_madd(step_ticks, seconds_per_tick, GVAR(float, OG_CLOCK_GAME_TIME), 0x80067324u);
        GVAR(uint32_t, OG_CLOCK_COUNT_PREV) = count;
        ms = gfp_mul(GVAR(float, OG_CLOCK_GAME_TIME), 1000.0f, 0x8006733Cu);
        if (!gfp_le(2147483648.0f, ms, 0x8006734Cu))
            GVAR(uint32_t, OG_CLOCK_TIME_MS) = (uint32_t)gfp_trunc_w(ms, 0x80067358u);
        else
            GVAR(uint32_t, OG_CLOCK_TIME_MS) = (uint32_t)gfp_trunc_w(gfp_sub(ms, 2147483648.0f, 0x80067368u), 0x80067370u) | 0x80000000u;
    } else {
        GVAR(uint32_t, OG_CLOCK_COUNT_PREV) = count;
    }
    if ((GVAR(uint32_t, OG_CLOCK_TIME_MS) & 3) == 0) {
        gdl_call_i4(FN_CLOCK_SLOW_A, 0, 0, 0, 0);
        gdl_call_i4(FN_CLOCK_SLOW_B, 0, 0, 0, 0);
        gdl_call_i4(FN_CLOCK_SLOW_C, 0, 0, 0, 0);
    }
}

/* 0x800673B8
 * Restart the game clock: game time and animation clock to 0, remember the
 * current CP0 Count, clear the previous-frame time. */
void GameClockReset(void)
{
    GVAR(uint32_t, OG_CLOCK_GAME_TIME) = 0;
    GVAR(uint32_t, OG_CLOCK_ANIM_TIME) = 0;
    GVAR(uint32_t, OG_CLOCK_COUNT_PREV) = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    GVAR(uint32_t, OG_CLOCK_PREV_TIME) = 0;
}

/* 0x800673F0
 * Start-up: reset the clock and register GameClockTick as the 1000 us timer
 * callback. */
void GameInit_helper_73f0(void)
{
    GameClockReset();
    GVAR(uint32_t, OG_CLOCK_TIMER + 8) = 0x80067294u; /* GameClockTick */
    GVAR(uint32_t, OG_CLOCK_TIMER + 0xC) = 0;
    GVAR(uint32_t, OG_CLOCK_TIMER + 0x10) = 1000;
    gdl_call_i4(FN_TIMER_REGISTER, OG_CLOCK_TIMER, 0, 0, 0);
}

/* ---- object viewer menu ---- */

static void debug_print(uint32_t color, uint32_t column, uint32_t row, gaddr text)
{
    gdl_call_i4(FN_DEBUG_TEXT_AT, color, column, row, text);
}

/* 0x800675FC
 * Draw the six page names of the viewer menu in a row (8 columns apart,
 * row 2); the selected page is drawn with the highlight colour. */
void object_glue_Objects_75fc(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t i;

    for (i = 0; i < OG_PAGE_COUNT; i++) {
        uint32_t color = (i == GVAR(uint32_t, OG_PAGE_SELECTED)) ? 0x1800u : 0x1C00u;
        debug_print(color, i * 8, 2, OG_PAGE_TABLE + 12 * i);
    }
}

/* 0x8006777C
 * Enter the viewer menu (not in the released build): reset the services the
 * pages use, clear the page state, copy the three constants of the page
 * rectangle, look up the viewer texture and reset the list viewers. */
void object_glue_Aaawhite_777c(void)
{
    if (GVAR(int32_t, OG_RELEASE_BUILD) != 0)
        return;
    gdl_call_i4(FN_VIDEO_RESET, 0, 0, 0, 0);
    gdl_call_i4(FN_PAGE_RESET_DE48C, 0, 0, 0, 0);
    MBRendererReset();
    gdl_call_i4(FN_PAGE_RESET_551C8, 1, 0, 0, 0);
    GVAR(uint32_t, OG_PAGE_CLEAR_A) = 0;
    GVAR(uint32_t, OG_PAGE_CLEAR_A + 4) = 0;
    GVAR(uint32_t, OG_PAGE_CLEAR_A + 8) = 0;
    GVAR(int32_t, OG_PAGE_SELECTED) = 0;
    GVAR(int32_t, OG_PAGE_ACTIVE) = -1;
    GVAR(int32_t, OG_PAGE_PREV) = -2;
    GVAR(uint32_t, OG_PAGE_RECT) = GVAR(uint32_t, OG_PAGE_RECT_SRC);
    GVAR(uint32_t, OG_PAGE_RECT + 8) = GVAR(uint32_t, OG_PAGE_RECT_SRC + 8);
    GVAR(uint32_t, OG_PAGE_RECT + 4) = GVAR(uint32_t, OG_PAGE_RECT_SRC + 4);
    GVAR(uint32_t, OG_PAGE_TEXTURE) = (uint32_t)MBOX_FindTextureQuiet(OG_PAGE_TEXTURE_NAME, 0);
    GVAR(uint32_t, OG_PAGE_E0) = 0;
    DebugViewersReset();
}

/* 0x8006783C
 * One frame of the viewer menu.  Returns 2 to leave the viewer, else 0.
 * Without a running page: draw the menu, step the highlighted page with the
 * stepper of player 0 and start it with the select switch once the repeat
 * timer has run out.  With a running page: call it; a result of 1 returns to
 * the menu, 2 leaves.  The switch of player 1 cycles a counter 0..8 on each
 * press. */
int32_t GameStateUpdate_helper_783c(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (GVAR(int32_t, OG_RELEASE_BUILD) != 0)
        return 2;
    gdl_call_i4(FN_VIDEO_RESET, 0, 0, 0, 0);
    if (GVAR(int32_t, G_STEP_REPEAT_TIMER) > 0) {
        GVAR(int32_t, G_STEP_REPEAT_TIMER) = GVAR(int32_t, G_STEP_REPEAT_TIMER) - 1;
        GVAR(int32_t, G_STEP_REPEAT_DELAY) = 2;
    } else {
        GVAR(int32_t, G_STEP_REPEAT_TIMER) = 0;
        GVAR(int32_t, G_STEP_REPEAT_DELAY) = 8;
    }
    if (GVAR(int32_t, OG_PAGE_ACTIVE) < 0) {
        MBSetClearColor(0, 0, 0);
        GVAR(int32_t, OG_PAGE_SELECTED) = DebugStepInt(0, 0, GVAR(int32_t, OG_PAGE_SELECTED), 0, OG_PAGE_COUNT);
        object_glue_Objects_75fc();
        if (GVAR(int32_t, G_STEP_REPEAT_TIMER) != 0)
            return 0;
        if ((GVAR(uint32_t, OG_SWITCH_PLAYER0) & 0x400) == 0)
            return 0;
        GVAR(int32_t, OG_PAGE_ACTIVE) = GVAR(int32_t, OG_PAGE_SELECTED);
        return 0;
    } else {
        int32_t page = GVAR(int32_t, OG_PAGE_ACTIVE);
        int32_t result = (int32_t)gdl_call_i4(GVAR(uint32_t, OG_PAGE_TABLE + 12 * page + 8), 0, 0, 0, 0);

        if (result == 1)
            GVAR(int32_t, OG_PAGE_ACTIVE) = -1;
        else if (result == 2)
            return 2;
        GVAR(int32_t, OG_PAGE_PREV) = GVAR(int32_t, OG_PAGE_ACTIVE);
        if ((GVAR(uint32_t, OG_SWITCH_PLAYER1) & 0x400) == 0) {
            GVAR(uint32_t, OG_PAGE_ENTER_LATCH) = 0;
        } else if (GVAR(uint32_t, OG_PAGE_ENTER_LATCH) != 0) {
            GVAR(uint32_t, OG_PAGE_ENTER_LATCH) = 0;
        } else {
            GVAR(int32_t, OG_PAGE_CYCLE) = GVAR(int32_t, OG_PAGE_CYCLE) + 1;
            if (!((uint32_t)GVAR(int32_t, OG_PAGE_CYCLE) < 9u))
                GVAR(int32_t, OG_PAGE_CYCLE) = 0;
            GVAR(uint32_t, OG_PAGE_ENTER_LATCH) = 1;
        }
        return 0;
    }
}

/* 0x800679D0
 * Draw a scrolling list of the entries of a debug viewer (records of 0x18
 * bytes, the name at +0): at most 39 rows ending around the highlighted
 * entry, from row 3, the highlighted one in the highlight colour followed by
 * a marker when its record has a positive halfword at +0x16.  list is
 * { gaddr entries; int32 count }.  Nothing is drawn while the steppers are
 * locked or in the debug build with flag bit 0. */
void DebugModelViewer_helper_79d0(const uint32_t *list)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t row = 3;
    int32_t first, end, count;

    if (GVAR(uint32_t, G_STEP_LOCK) != 0 || (GVAR(uint32_t, G_GAME_FLAGS) & 1) != 0)
        return;
    count = (int32_t)list[1];
    end = count;
    first = 0;
    if (count >= 0x27) {
        end = GVAR(int32_t, OG_VIEWER_LIST_TABLE + 4 * GVAR(uint32_t, OG_VIEWER_LIST_SEL)) + 0x13;
        if (end < 0x27)
            end = 0x27;
        if (!(end < count))
            end = count;
        first = end - 0x27;
    }
    for (; first < end; first++, row++) {
        gaddr entry = list[0] + (uint32_t)first * 0x18u;

        if (first == GVAR(int32_t, OG_VIEWER_LIST_TABLE + 4 * GVAR(uint32_t, OG_VIEWER_LIST_SEL))) {
            int32_t len;
            debug_print(0x1800, 1, (uint32_t)row, entry);
            len = (int32_t)gdl_strlen(GPTR(const char, entry));
            if (GVAR(int16_t, list[0] + (uint32_t)first * 0x18u + 0x16) > 0) {
                gdl_guest_regs r = { { 0x1800, (uint32_t)(1 + len + 2), (uint32_t)row, OG_VIEWER_MARKER_TEXT } };
                r.stack[0] = GVAR(uint32_t, OG_VIEWER_LIST_ARG5);
                r.stack_words = 1;
                gdl_guest_call(FN_DEBUG_TEXT_AT, &r);
            }
        } else {
            debug_print(0x1C00, 1, (uint32_t)row, entry);
        }
    }
}
