#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"

/* Timekeeper diagnostic screens 0x800DC614..0x800DCFCC.
 *
 *   0x800DC614  serial number line / held-test-button indicator / clock line
 *   0x800DC7D0  "ARE YOU SURE?" confirmation with a 300-tick countdown
 *   0x800DCB3C  watchdog test (arms the M48T watchdog and waits for the reset)
 *   0x800DCD18  "No Game" switch and DIP display loop (never returns)
 *
 * Every callee runs as guest code at the original frame, with the argument,
 * hidden r2 and callee-saved registers S0..S5 the raw body leaves live at
 * that JAL (tk_screen_call). */

#define TK_TEXT_ROWS        0x8021D31Cu /* text rows of the diagnostic screen */
#define TK_TEXT_COLS        0x8021D324u /* text columns of the diagnostic screen */
#define TK_FRAME_COUNTER    0x8021D294u /* incremented by the vertical-blank handler */
#define TK_WATCHDOG_TIMEOUT 0x8021D300u
#define TK_TEST_HELD        0x8020FFB8u /* frames the test button has been held */
#define TK_CLOCK_SHOWN      0x8020FFBCu /* indicator state returned by 0x800DC5A4 */
#define TK_CLOCK_MINUTE     0x8020FFB4u /* last minute printed by RtcFormatDate */

#define TK_RTC_FLAGS        0xA4607FF0u /* M48T flags byte */
#define TK_RTC_CONTROL      0xA4607FF9u
#define TK_RTC_WATCHDOG     0xA4607FF7u
#define TK_WATCHDOG_STROBE  0xA4206000u
#define TK_SWITCH_LATCH     0xA4207000u
#define TK_DIP_BANK         0xA4A00008u
#define TK_IOASIC_PORT      0xA4205001u

#define FN_PIC_SERIAL       0x800F7124u /* pic_serial_800f7124 */
#define FN_SNPRINTF         0x80114DB8u /* glide_snprintf */
#define FN_TEXT_AT          0x800DF8A8u /* video_800df8a8: (x, y, string, attribute) */
#define FN_SWITCHES         0x800E7DD4u /* switches */
#define FN_TEXT_CLEAR       0x800DF4FCu /* video_800df4fc */
#define FN_CLOCK_INDICATOR  0x800DC5A4u /* timekeeper_800dc5a4 */
#define FN_RTC_FORMAT_DATE  0x800DBDCCu /* RtcFormatDate */
#define FN_STRLEN           0x8011C110u /* strlen */
#define FN_TEXT_CURSOR      0x800DF4D4u /* VideoTextCursor */
#define FN_NUMBER_AT        0x800DF69Cu /* video_800df69c */
#define FN_FRAME_DELAY      0x800DD944u /* timekeeper_800dd944 */
#define FN_BRAM_DEFAULTS    0x800DD03Cu /* BramSetDefaults */
#define FN_CLEAR_RECT       0x800DF334u /* VideoClearRect */
#define FN_KERNEL_SYNC      0x800E7DF4u /* kernel_sync_800e7df4 */
#define FN_SET_STATUS       0x800111C8u /* startup_set_status */
#define FN_COUNT            0x80010FBCu /* startup_count (CP0 Count) */
#define FN_PRESS_P2         0x800C96D4u /* StPressP2 */
#define FN_STATE_EXCHANGE   0x800DD808u /* timekeeper_800dd808 */
#define FN_COLOR_BUFFERS    0x800DE48Cu /* video_SstColorBuff_e48c */
#define FN_STATE_SET        0x800DD20Cu /* timekeeper_800dd20c */
#define FN_SWITCH_ROW       0x800E7D64u
#define FN_HEX_AT           0x800DF734u /* video_800df734 */
#define FN_HEX_BYTE_AT      0x800DF794u /* video_800df794 */

typedef struct tk_screen_live {
    uint64_t a[4];  /* a0..a3 */
    uint64_t s[6];  /* s0..s5 */
    gaddr frame;
} tk_screen_live;

static uint64_t tk_sx32(uint32_t x)
{
    return (uint64_t)(int64_t)(int32_t)x;
}

static uint32_t tk_word(gaddr addr)
{
    return GVAR(uint32_t, addr);
}

static void tk_screen_enter(tk_screen_live *l, uint32_t frame_size)
{
    l->frame = gdl_guest_frame(frame_size);
    for (unsigned i = 0u; i < 4u; ++i)
        l->a[i] = gdl_guest_gpr_read64(4u + i);
    for (unsigned i = 0u; i < 6u; ++i)
        l->s[i] = gdl_guest_gpr_read64(16u + i);
}

/* JAL target with return PC retpc; the callee sees r2 as hidden V0. */
static uint64_t tk_screen_call(tk_screen_live *l, gaddr target, gaddr retpc, uint64_t r2)
{
    gdl_guest_regs regs = {0};
    for (unsigned i = 0u; i < 4u; ++i)
        regs.a64[i] = l->a[i];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u; regs.s0_64 = l->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = l->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = l->s[2];
    regs.use_s3_64 = 1u; regs.s3_64 = l->s[3];
    regs.use_s4_64 = 1u; regs.s4_64 = l->s[4];
    regs.use_s5_64 = 1u; regs.s5_64 = l->s[5];
    gdl_guest_call_at(target, &regs, r2, retpc, l->frame);
    for (unsigned i = 0u; i < 4u; ++i)
        l->a[i] = regs.a64[i];
    l->s[0] = regs.s0_64; l->s[1] = regs.s1_64; l->s[2] = regs.s2_64;
    l->s[3] = regs.s3_64; l->s[4] = regs.s4_64; l->s[5] = regs.s5_64;
    return regs.v0_64;
}

/* Raw epilogue: LW of the saved words sign-extends them. */
static void tk_screen_leave(const uint64_t *saved, const unsigned *regs, unsigned n)
{
    for (unsigned i = 0u; i < n; ++i)
        gdl_guest_gpr_out_set(regs[i], tk_sx32((uint32_t)saved[i]));
    gdl_guest_frame_release();
}

/* ------------------------------------------------------------------------ */
/* 0x800DC614: with mode 0 print the PIC serial number; otherwise blink the
 * "RELEASE TEST BUTTON" prompt while the test button is held, show or hide the
 * clock indicator every sixteenth frame from the M48T flags byte, and reprint
 * the date once a minute. */
uint64_t timekeeper_800dc614(uint64_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    tk_screen_live l;
    tk_screen_enter(&l, 0x78u);
    const uint64_t saved[3] = { l.s[0], l.s[1], gdl_guest_gpr_read64(31u) };
    static const unsigned saved_regs[3] = { 16u, 17u, 31u };
    GVAR(uint32_t, l.frame + 0x68u) = (uint32_t)saved[0];
    GVAR(uint32_t, l.frame + 0x6Cu) = (uint32_t)saved[1];
    GVAR(uint32_t, l.frame + 0x70u) = (uint32_t)saved[2];
    uint64_t r2 = gdl_guest_gpr_read64(2u);

    if (mode == 0u) {
        /* SERIAL#:  %s%s from the two PIC serial records. */
        r2 = tk_screen_call(&l, FN_PIC_SERIAL, 0x800DC630u, r2);
        l.s[0] = r2;
        r2 = tk_screen_call(&l, FN_PIC_SERIAL, 0x800DC638u, r2);
        const gaddr text = l.frame + 0x18u;
        l.a[0] = tk_sx32(text);
        l.a[1] = 0x50u;
        r2 = tk_sx32(tk_word((gaddr)(uint32_t)r2));
        l.a[2] = tk_sx32(0x8014B87Cu); /* "SERIAL#:  %s%s" */
        GVAR(uint32_t, l.frame + 0x10u) = (uint32_t)r2;
        l.a[3] = tk_sx32(tk_word((gaddr)(uint32_t)l.s[0] + 4u));
        (void)tk_screen_call(&l, FN_SNPRINTF, 0x800DC658u, r2);
        l.a[0] = UINT64_MAX;
        l.a[2] = tk_sx32(text);
        l.a[1] = tk_sx32(tk_word(TK_TEXT_ROWS) - 1u);
        l.a[3] = 0x8C00u;
        (void)tk_screen_call(&l, FN_TEXT_AT, 0x800DC674u, tk_sx32(0x80220000u));
        tk_screen_leave(saved, saved_regs, 3u);
        return 0u;
    }

    l.a[0] = 0u;
    r2 = tk_screen_call(&l, FN_SWITCHES, 0x800DC684u, r2);
    if ((r2 & 0x00100000u) != 0u) {
        /* Test button held: blink the prompt with a 16-frame half period. */
        const uint32_t held = tk_word(TK_TEST_HELD) + 1u;
        l.a[0] = tk_sx32(held);
        GVAR(uint32_t, TK_TEST_HELD) = held;
        if ((held & 0xFu) == 0xFu) {
            l.a[0] = UINT64_MAX;
            l.a[2] = tk_sx32(0x8014B868u); /* "RELEASE TEST BUTTON" */
            l.a[1] = tk_sx32(tk_word(TK_TEXT_ROWS) - 9u);
            l.a[3] = 0x1000u;
            (void)tk_screen_call(&l, (held & 0x10u) != 0u ? FN_TEXT_CLEAR : FN_TEXT_AT,
                                 (held & 0x10u) != 0u ? 0x800DC6FCu : 0x800DC6D8u,
                                 tk_sx32(0x80220000u));
        }
    } else {
        /* Released: clear the prompt if it was shown. */
        l.s[0] = tk_sx32(0x80210000u);
        l.a[0] = UINT64_MAX;
        if (tk_word(TK_TEST_HELD) != 0u) {
            l.a[2] = tk_sx32(0x8014B868u);
            l.a[1] = tk_sx32(tk_word(TK_TEXT_ROWS) - 9u);
            l.a[3] = 0x1000u;
            (void)tk_screen_call(&l, FN_TEXT_CLEAR, 0x800DC730u, tk_sx32(0x80220000u));
        }
        GVAR(uint32_t, TK_TEST_HELD) = 0u;
    }

    const uint32_t frames = tk_word(TK_FRAME_COUNTER);
    l.s[0] = tk_sx32(frames);
    if ((frames & 0xFu) == 0u) {
        const uint8_t flags = gdl_hw_read8(TK_RTC_FLAGS);
        l.s[1] = tk_sx32(0x80210000u);
        if ((flags & 0x10u) != 0u) {
            l.a[0] = frames & 0x10u;
            r2 = tk_screen_call(&l, FN_CLOCK_INDICATOR, 0x800DC764u, flags & 0x10u);
            GVAR(uint32_t, TK_CLOCK_SHOWN) = (uint32_t)r2;
        } else if (tk_word(TK_CLOCK_SHOWN) != 0u) {
            l.a[0] = 0u;
            r2 = tk_screen_call(&l, FN_CLOCK_INDICATOR, 0x800DC784u,
                                tk_sx32(tk_word(TK_CLOCK_SHOWN)));
            GVAR(uint32_t, TK_CLOCK_SHOWN) = (uint32_t)r2;
        }
    }

    /* MULTU by 0x88888889, SRL 5 of HI: unsigned division by 60. */
    const uint32_t minute = (uint32_t)(((uint64_t)frames * 0x88888889u) >> 32) >> 5;
    l.s[0] = minute;
    const uint64_t shown = tk_sx32(tk_word(TK_CLOCK_MINUTE));
    if (l.s[0] != shown) {
        l.a[0] = UINT64_MAX;
        l.a[1] = 2u;
        l.a[2] = 0u;
        (void)tk_screen_call(&l, FN_RTC_FORMAT_DATE, 0x800DC7B8u, shown);
    }
    tk_screen_leave(saved, saved_regs, 3u);
    return 0u;
}

/* ------------------------------------------------------------------------ */
/* Raw (x + (x >>> 31)) >> 1 on a 32-bit word: signed halving toward zero. */
static uint32_t tk_half(uint32_t x)
{
    return (uint32_t)((int32_t)x / 2);
}

static uint32_t tk_sign_bit(uint32_t x)
{
    return x >> 31;
}

/* One countdown loop of 0x800DC7D0: print the seconds left, wait one frame and
 * poll the switches until the button state reaches the wanted value or 300
 * ticks pass.  The caller decides by the time left afterwards. */
static void tk_confirm_countdown(tk_screen_live *l, uint64_t *r2, uint32_t start,
                                uint32_t attribute, uint64_t poll_mask,
                                int want_pressed, gaddr call_number, gaddr call_delay,
                                gaddr call_switches)
{
    l->s[0] = tk_sx32(0x80220000u);
    l->s[2] = 0x00140000u;           /* P1 START | TEST */
    l->s[3] = attribute;
    l->s[4] = 2u;
    l->s[5] = tk_sx32(0x88888889u);
    for (;;) {
        const uint32_t rows = tk_word(TK_TEXT_ROWS);
        const uint32_t left = 300u - (tk_word(TK_FRAME_COUNTER) - start);
        l->a[3] = 4u;
        GVAR(uint32_t, l->frame + 0x10u) = 2u;
        GVAR(uint32_t, l->frame + 0x14u) = attribute;
        l->a[0] = tk_sx32(((tk_word(TK_TEXT_COLS) - 0x17u) >> 1) + 0x1Bu);
        l->a[1] = tk_sx32(tk_half(rows) + 5u);
        /* MULTU by 0x88888889, SRL 5 of HI: seconds left (60 ticks each), plus one. */
        l->a[2] = tk_sx32((uint32_t)(((uint64_t)left * 0x88888889u) >> 32 >> 5) + 1u);
        *r2 = tk_screen_call(l, FN_NUMBER_AT, call_number, tk_sign_bit(rows));
        l->a[0] = 0u;
        *r2 = tk_screen_call(l, FN_FRAME_DELAY, call_delay, *r2);
        l->a[0] = poll_mask;
        *r2 = tk_screen_call(l, FN_SWITCHES, call_switches, *r2);
        const int pressed = (*r2 & 0x00140000u) != 0u;
        if (pressed == want_pressed || tk_word(TK_FRAME_COUNTER) - start >= 300u)
            return;
    }
}

/* 0x800DC7D0: "ARE YOU SURE YOU WANT TO DO THIS?"  The player has 300 ticks
 * to press P1 START or TEST and must then hold it for another 300 ticks; only
 * then are the defaults written (BramSetDefaults).  Always returns 0. */
uint64_t timekeeper_800dc7d0(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    tk_screen_live l;
    tk_screen_enter(&l, 0x40u);
    static const unsigned saved_regs[10] = { 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u };
    static const uint32_t saved_offset[10] = { 0x18u, 0x1Cu, 0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x34u, 0x38u, 0x3Cu };
    uint64_t saved[10];
    for (unsigned i = 0u; i < 10u; ++i) {
        saved[i] = gdl_guest_gpr_read64(saved_regs[i]);
        GVAR(uint32_t, l.frame + saved_offset[i]) = (uint32_t)saved[i];
    }
    uint64_t r2;

    uint32_t rows = tk_word(TK_TEXT_ROWS);
    l.a[0] = UINT64_MAX;
    l.a[2] = tk_sx32(0x8014B88Cu); /* "ARE YOU SURE YOU WANT TO DO THIS?" */
    l.s[3] = tk_sx32(0x80220000u);
    l.a[1] = tk_sx32(tk_half(rows));
    l.a[3] = 0x1000u;
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DC824u, tk_sign_bit(rows));

    l.s[0] = tk_sx32(0x8014B528u); /* "Press and hold P1 START or TEST" */
    l.a[0] = l.s[0];
    r2 = tk_screen_call(&l, FN_STRLEN, 0x800DC834u, r2);
    l.s[1] = tk_sx32((uint32_t)r2 + 7u);
    l.s[2] = tk_sx32(0x80220000u);
    rows = tk_word(TK_TEXT_ROWS);
    l.a[2] = tk_sx32(0x8014B8B0u); /* "If so, " */
    l.a[3] = 0x8800u;
    l.a[0] = tk_sx32(tk_half(tk_word(TK_TEXT_COLS) - (uint32_t)l.s[1]));
    l.a[1] = tk_sx32(tk_half(rows) + 3u);
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DC874u, tk_sign_bit(rows));
    l.a[0] = l.s[0];
    l.a[1] = 0x8800u;
    r2 = tk_screen_call(&l, FN_TEXT_CURSOR, 0x800DC880u, r2);

    rows = tk_word(TK_TEXT_ROWS);
    l.a[2] = tk_sx32(0x8014B8B8u); /* "Time to change your mind: " */
    l.a[3] = 0x1C00u;
    l.a[0] = tk_sx32((tk_word(TK_TEXT_COLS) - 0x17u) >> 1);
    l.a[1] = tk_sx32(tk_half(rows) + 5u);
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DC8B0u, tk_sign_bit(rows));
    l.a[0] = UINT64_MAX;
    r2 = tk_screen_call(&l, FN_SWITCHES, 0x800DC8B8u, r2);

    /* Wait up to 300 ticks for the press; a press in the last tick is too late. */
    uint32_t start = tk_word(TK_FRAME_COUNTER);
    l.s[1] = tk_sx32(start);
    tk_confirm_countdown(&l, &r2, start, 0x0800u, 0x00140000u, 1,
                         0x800DC948u, 0x800DC950u, 0x800DC958u);
    if (tk_word(TK_FRAME_COUNTER) - start >= 300u) {
        tk_screen_leave(saved, saved_regs, 10u);
        return 0u;
    }

    /* Then it must be held for 300 ticks; the release is judged by the time left. */
    start = tk_word(TK_FRAME_COUNTER);
    l.s[1] = tk_sx32(start);
    tk_confirm_countdown(&l, &r2, start, 0x1000u, 0u, 0,
                         0x800DCA14u, 0x800DCA1Cu, 0x800DCA24u);
    if (tk_word(TK_FRAME_COUNTER) - start < 300u) {
        tk_screen_leave(saved, saved_regs, 10u);
        return 0u;
    }

    /* Confirmed: clear the four message rows and write the defaults. */
    static const uint32_t clear_row[4] = { 0u, 1u, 3u, 5u };
    static const gaddr clear_ret[4] = { 0x800DCA84u, 0x800DCAA8u, 0x800DCACCu, 0x800DCAF0u };
    l.s[0] = tk_sx32(0x80220000u);
    l.s[1] = tk_sx32(0x80220000u);
    for (unsigned i = 0u; i < 4u; ++i) {
        rows = tk_word(TK_TEXT_ROWS);
        l.a[0] = 1u;
        l.a[1] = tk_sx32(tk_half(rows) + clear_row[i]);
        l.a[2] = tk_sx32(tk_word(TK_TEXT_COLS) - 2u);
        r2 = tk_screen_call(&l, FN_CLEAR_RECT, clear_ret[i], tk_sign_bit(rows));
    }
    r2 = tk_screen_call(&l, FN_BRAM_DEFAULTS, 0x800DCAF8u, r2);
    l.a[0] = UINT64_MAX;
    r2 = tk_screen_call(&l, FN_SWITCHES, 0x800DCB00u, r2);
    l.a[0] = UINT64_MAX;
    (void)tk_screen_call(&l, FN_KERNEL_SYNC, 0x800DCB08u, r2);
    tk_screen_leave(saved, saved_regs, 10u);
    return 0u;
}

/* ------------------------------------------------------------------------ */
/* 0x800DCB3C: watchdog test.  Explains the test, waits two seconds, masks the
 * interrupts and arms the M48T watchdog (0x91), then spins on the CP0 Count
 * for 5 * (timeout / 2) counts.  A working watchdog resets the board first;
 * otherwise the watchdog is disarmed, the status register restored, "FAILED"
 * printed and the test waits for P1 START or TEST to return. */
uint64_t timekeeper_800dcb3c(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    tk_screen_live l;
    tk_screen_enter(&l, 0x28u);
    static const unsigned saved_regs[5] = { 16u, 17u, 18u, 19u, 31u };
    static const uint32_t saved_offset[5] = { 0x10u, 0x14u, 0x18u, 0x1Cu, 0x20u };
    uint64_t saved[5];
    for (unsigned i = 0u; i < 5u; ++i) {
        saved[i] = gdl_guest_gpr_read64(saved_regs[i]);
        GVAR(uint32_t, l.frame + saved_offset[i]) = (uint32_t)saved[i];
    }
    uint64_t r2;

    const uint32_t rows = tk_word(TK_TEXT_ROWS);
    const uint32_t row = tk_half(rows);
    l.a[0] = UINT64_MAX;
    l.a[2] = tk_sx32(0x8014B8D4u); /* "This test will wait for WDOG to timeout. If WDOG works" */
    l.a[3] = 0x1C00u;
    l.a[1] = tk_sx32(row);
    l.s[1] = tk_sx32(row + 1u);
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DCB84u, tk_sx32(rows + tk_sign_bit(rows)));
    l.a[1] = l.s[1];
    l.s[1] = tk_sx32(row + 2u);
    l.a[0] = UINT64_MAX;
    l.a[2] = tk_sx32(0x8014B90Cu); /* "the game will reset after about one second." */
    l.a[3] = 0x1C00u;
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DCBA0u, r2);
    l.a[0] = 0x78u;
    r2 = tk_screen_call(&l, FN_FRAME_DELAY, 0x800DCBA8u, r2);
    l.s[1] = tk_sx32(row + 5u);
    l.a[0] = UINT64_MAX;
    l.a[1] = l.s[1];
    l.a[2] = tk_sx32(0x8014B938u); /* "Starting the test now..." */
    l.a[3] = 0x1C00u;
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DCBC4u, r2);
    l.a[0] = 0u;
    r2 = tk_screen_call(&l, FN_FRAME_DELAY, 0x800DCBCCu, r2);

    /* Interrupts off; strobe the watchdog and arm the M48T watchdog register. */
    l.a[0] = 0x7F00u;
    r2 = tk_screen_call(&l, FN_SET_STATUS, 0x800DCBD4u, r2);
    l.a[0] = tk_sx32(TK_WATCHDOG_STROBE);
    l.a[1] = tk_sx32(TK_RTC_WATCHDOG);
    gdl_hw_write8(TK_WATCHDOG_STROBE, 0u);
    gdl_hw_write8(TK_RTC_CONTROL, 0u);
    l.s[3] = r2; /* previous status */
    gdl_hw_write8(TK_WATCHDOG_STROBE, 0u);
    gdl_hw_write8(TK_RTC_WATCHDOG, 0x91u);

    r2 = tk_screen_call(&l, FN_COUNT, 0x800DCC0Cu, r2);
    l.s[2] = r2; /* start count */
    const uint32_t half_timeout = tk_half(tk_word(TK_WATCHDOG_TIMEOUT));
    l.s[0] = tk_sx32(half_timeout * 5u);
    r2 = tk_sx32(half_timeout << 2);
    do {
        r2 = tk_screen_call(&l, FN_COUNT, 0x800DCC34u, r2);
        r2 = (uint32_t)l.s[0] < (uint32_t)r2 - (uint32_t)l.s[2];
    } while (r2 == 0u);

    /* Still running: the watchdog did not fire. */
    gdl_hw_write8(TK_WATCHDOG_STROBE, 0u);
    gdl_hw_write8(TK_RTC_WATCHDOG, 0u);
    l.a[0] = l.s[3];
    l.s[0] = tk_sx32(0x80220000u);
    r2 = tk_screen_call(&l, FN_SET_STATUS, 0x800DCC64u, tk_sx32(TK_RTC_WATCHDOG));
    static const uint32_t clear_row[3] = { 5u, 1u, 0u };
    static const gaddr clear_ret[3] = { 0x800DCC80u, 0x800DCC94u, 0x800DCCA8u };
    l.s[2] = 0x00600000u; /* P1 START | TEST in the second switch word */
    for (unsigned i = 0u; i < 3u; ++i) {
        l.a[0] = 1u;
        l.a[1] = tk_sx32(row + clear_row[i]);
        if (i == 0u)
            l.s[1] = tk_sx32(row + 1u);
        l.a[2] = tk_sx32(tk_word(TK_TEXT_COLS) - 2u);
        r2 = tk_screen_call(&l, FN_CLEAR_RECT, clear_ret[i], r2);
    }
    const uint32_t rows_now = tk_word(TK_TEXT_ROWS);
    l.a[0] = UINT64_MAX;
    l.a[2] = tk_sx32(0x8014B954u); /* "FAILED" */
    l.a[3] = 0x1003u;
    l.a[1] = tk_sx32(tk_half(rows_now));
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DCCD0u, tk_sign_bit(rows_now));
    l.a[0] = 0x8800u;
    r2 = tk_screen_call(&l, FN_PRESS_P2, 0x800DCCD8u, r2);
    l.a[0] = 0x1Eu;
    do {
        r2 = tk_screen_call(&l, FN_FRAME_DELAY, 0x800DCCE4u, r2);
        l.a[0] = 0u;
        r2 = tk_screen_call(&l, FN_SWITCHES, 0x800DCCECu, r2);
        r2 &= l.s[2];
        l.a[0] = 0u;
    } while (r2 == 0u);
    tk_screen_leave(saved, saved_regs, 5u);
    return 0u;
}

/* ------------------------------------------------------------------------ */
/* Print one 8-digit hexadecimal diagnostic value at column -1 of row s0. */
static uint64_t tk_hex_line(tk_screen_live *l, uint64_t value, gaddr retpc, uint64_t r2)
{
    l->a[1] = l->s[0];
    l->s[0] = tk_sx32((uint32_t)l->s[0] + 1u);
    l->a[0] = UINT64_MAX;
    l->a[2] = value;
    l->a[3] = 8u;
    GVAR(uint32_t, l->frame + 0x10u) = 0u;
    GVAR(uint32_t, l->frame + 0x14u) = (uint32_t)l->s[3];
    return tk_screen_call(l, FN_HEX_AT, retpc, r2);
}

/* Two 16-bit DIP/switch ports combined as ~(high << 16 | low). */
static uint64_t tk_dip_pair(gaddr high, gaddr low)
{
    const uint16_t low_bits = gdl_hw_read16(low);
    const uint16_t high_bits = gdl_hw_read16(high);
    return ~(tk_sx32((uint32_t)high_bits << 16) | low_bits);
}

/* 0x800DCD18: the "No Game" screen.  Forever: show the six switch rows, the
 * switch and sync words, both DIP banks, the IOASIC port bytes, count the
 * passes once a second and wait one frame.  Never returns. */
__attribute__((noreturn)) void timekeeper_800dcd18(void)
{
    tk_screen_live l;
    tk_screen_enter(&l, 0x38u);
    static const uint32_t saved_offset[8] = { 0x18u, 0x1Cu, 0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x34u };
    static const unsigned saved_regs[8] = { 16u, 17u, 18u, 19u, 20u, 21u, 22u, 31u };
    for (unsigned i = 0u; i < 8u; ++i)
        GVAR(uint32_t, l.frame + saved_offset[i]) = (uint32_t)gdl_guest_gpr_read64(saved_regs[i]);
    uint64_t r2;

    l.s[4] = 0u; /* passes shown */
    gdl_hw_write8(TK_SWITCH_LATCH, 0u);
    l.a[0] = 7u;
    r2 = tk_screen_call(&l, FN_STATE_EXCHANGE, 0x800DCD54u, tk_sx32(TK_SWITCH_LATCH));
    l.s[0] = tk_sx32(0x80220000u);
    r2 = tk_screen_call(&l, FN_COLOR_BUFFERS, 0x800DCD5Cu, r2);
    l.a[0] = 1u;
    r2 = tk_screen_call(&l, FN_STATE_SET, 0x800DCD64u, r2);
    l.s[2] = l.s[4]; /* frames since the pass counter changed */
    l.a[0] = UINT64_MAX;
    l.a[1] = tk_sx32((uint32_t)((int32_t)tk_word(TK_TEXT_ROWS) / 4) - 2u);
    l.a[2] = tk_sx32(0x8014BAF0u); /* "No Game" */
    l.a[3] = 0x1003u;
    r2 = tk_screen_call(&l, FN_TEXT_AT, 0x800DCD90u, r2);
    l.s[3] = 0x0800u;
    l.s[5] = tk_sx32(0x8014BAF8u); /* " " */

    for (;;) {
        r2 = tk_sx32((uint32_t)((int32_t)tk_word(TK_TEXT_ROWS) / 4));
        l.s[0] = tk_sx32((uint32_t)r2 + 2u);
        for (l.s[1] = 0u; (int64_t)l.s[1] < 6; ++l.s[1]) {
            l.a[0] = l.s[1];
            l.a[1] = 0u;
            r2 = tk_screen_call(&l, FN_SWITCH_ROW, 0x800DCDC4u, r2);
            r2 = tk_hex_line(&l, r2, 0x800DCDE4u, r2);
            r2 = 1u; /* SLTI s1 < 6 */
        }
        r2 = 0u;
        l.s[0] = tk_sx32((uint32_t)l.s[0] + 1u);
        l.a[0] = 0u;
        r2 = tk_screen_call(&l, FN_SWITCHES, 0x800DCE00u, r2);
        r2 = tk_hex_line(&l, r2, 0x800DCE20u, r2);
        l.a[0] = 0u;
        r2 = tk_screen_call(&l, FN_KERNEL_SYNC, 0x800DCE28u, r2);
        r2 = tk_hex_line(&l, r2, 0x800DCE48u, r2);
        l.s[0] = tk_sx32((uint32_t)l.s[0] + 1u);
        (void)tk_hex_line(&l, tk_dip_pair(TK_DIP_BANK + 2u, TK_DIP_BANK + 4u),
                          0x800DCE88u, tk_sx32(TK_DIP_BANK + 2u));
        r2 = tk_hex_line(&l, tk_dip_pair(TK_DIP_BANK + 0u, TK_DIP_BANK + 6u),
                         0x800DCEC4u, tk_sx32(TK_DIP_BANK + 0u));

        /* IOASIC port bytes: the first in two digits, then three more. */
        const uint32_t cols = tk_word(TK_TEXT_COLS) - 0x0Bu;
        l.a[0] = tk_sx32(tk_half(cols));
        l.a[1] = tk_sx32((uint32_t)l.s[0] + 1u);
        l.a[2] = gdl_hw_read8(TK_IOASIC_PORT);
        l.a[3] = 2u;
        GVAR(uint32_t, l.frame + 0x10u) = 0u;
        GVAR(uint32_t, l.frame + 0x14u) = (uint32_t)l.s[3];
        r2 = tk_screen_call(&l, FN_HEX_AT, 0x800DCF00u, tk_sign_bit(cols));
        static const gaddr cursor_ret[3] = { 0x800DCF0Cu, 0x800DCF34u, 0x800DCF5Cu };
        static const gaddr byte_ret[3] = { 0x800DCF28u, 0x800DCF50u, 0x800DCF78u };
        for (unsigned i = 0u; i < 3u; ++i) {
            const gaddr port = TK_IOASIC_PORT + 2u + 2u * i;
            l.a[0] = l.s[5];
            l.a[1] = 0x1C00u;
            r2 = tk_screen_call(&l, FN_TEXT_CURSOR, cursor_ret[i], r2);
            l.a[1] = 2u;
            l.a[2] = 0u;
            l.a[0] = gdl_hw_read8(port);
            l.a[3] = 0x0800u;
            r2 = tk_screen_call(&l, FN_HEX_BYTE_AT, byte_ret[i], tk_sx32(port));
        }
        gdl_hw_write8(TK_SWITCH_LATCH, 0u);
        r2 = tk_sx32(TK_SWITCH_LATCH);

        l.a[2] = l.s[4];
        if (l.s[2] == 0u) {
            /* Once a second: bump the pass count on the bottom row. */
            l.s[4] = tk_sx32((uint32_t)l.s[4] + 1u);
            l.a[0] = UINT64_MAX;
            l.a[3] = 6u;
            l.a[1] = tk_sx32(tk_word(TK_TEXT_ROWS) - 2u);
            GVAR(uint32_t, l.frame + 0x10u) = 1u;
            GVAR(uint32_t, l.frame + 0x14u) = 0x1C00u;
            r2 = tk_screen_call(&l, FN_NUMBER_AT, 0x800DCFB4u, 0x1C00u);
        }
        l.a[0] = 0u;
        (void)tk_screen_call(&l, FN_FRAME_DELAY, 0x800DCFBCu, r2);
        l.s[2] = tk_sx32((uint32_t)l.s[2] + 1u);
        if ((int64_t)l.s[2] >= 60)
            l.s[2] = 0u;
    }
}
