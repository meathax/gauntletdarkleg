/* Memory tests (module memory_tests): the RAM test screen, its driver and its menu. */
#include "debug/memory_tests_priv.h"

/* 0x800E3364  The RAM test report screen: the title (red when there were errors), the region (start, end, mask), the pass
 * count, the error count, and for an error the pass letter, address, expected and got values. */
void StRamTestReport(gaddr region, gaddr result, gaddr ctx, int32_t passes, int32_t errors)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr lbuf = gdl_guest_alloca(8);
    uint32_t attr = 0x8800;

    if (errors != 0)
        attr = 0x9000;
    StMenuTitle(ctx, attr, 0x8800, 0);
    StPressP2(0x8800);
    TextHexAt((I32(G_TEXT_COLS) - 0x1B) / 2, 6, U32(region), 8, 0, 0);
    TextCont(S_SPACE, 0);
    TextHex(U32(region) + U32(region + 4) - 4, 8, 0, 0);
    TextCont(S_SPACE, 0);
    TextHex(U32(ctx + 0x10), 8, 0, 0);
    if (errors != 0)
        TextAt(0xD, 8, S_ERRORS, attr);
    TextAt(10, 9, S_TEST_COUNT, 0x9C00);
    TextDec((uint32_t)passes, 4, 1, 0x9C00);
    if (passes != 0) {
        TextAt(10, 10, S_ERROR_COUNT, attr);
        TextDec((uint32_t)errors, 4, 1, attr);
    }
    if (result != 0) {
        int32_t step = I32(result + 12);
        uint32_t letters;

        U8(lbuf) = U8(0x8014C598u);
        U8(lbuf + 1) = U8(0x8014C599u);
        U8(lbuf + 2) = U8(0x8014C59Au);
        TextAt(0xD, 0xC, S_TEST_NO, attr);
        TextDec((uint32_t)step, 2, 1, 0x9C00);
        letters = U32(W_PASS_LETTERS);
        if (0 < step && (uint32_t)step <= gdl_strlen(GPTR(char, letters))) {
            U8(lbuf + 1) = U8(letters + (uint32_t)step - 1);
            TextCont(lbuf, 0x9C00);
        }
        TextAt(0xD, 0xD, S_ADDRESS, attr);
        TextHex(U32(result), 8, 0, 0x9C00);
        TextAt(0xD, 0xE, S_EXPECTED, attr);
        TextHex(U32(result + 4), 8, 0, 0x9C00);
        TextAt(0xD, 0xF, S_GOT, attr);
        TextHex(U32(result + 8), 8, 0, 0x9C00);
    }
}

/* 0x800E30A0  Option setter of the RAM test menu: item 0 = start address, 1 = length (multiples of 4: an odd 1/3 mod 4 is moved),
 * 2 = mask (stored inverted when not 0). */
int32_t StRamTestOptionSet(gaddr item, int32_t idx, gaddr ctx)
{
    uint32_t v = U32(item + 4);

    if (idx == 1) {
        if ((v & 3) == 1)
            v += 3;
        else if ((v & 3) == 3)
            v -= 3;
        U32(item + 4) = v;
        U32(ctx + 0xC) = v;
    } else if (idx < 2) {
        if (idx == 0) {
            if ((v & 3) == 1)
                v += 3;
            else if ((v & 3) == 3)
                v -= 3;
            U32(item + 4) = v;
            U32(ctx + 8) = v;
        }
    } else if (idx == 2) {
        U32(ctx + 0x10) = v;
        if (v != 0)
            U32(ctx + 0x10) = ~v;
    }
    return 1;
}

/* 0x800E2CB4  Runs the RAM test of a context (region at +8, flags at +0x14: 1 = interrupts off during the test, 2 = video reset
 * after, 4 = redraw, 8 = loop, 0x10 = lock the clock, 0x20 = pattern test instead of the walking bit): waits for the buttons
 * to be released (looping when held a second), then the test pass after pass with a report each time.  A region of size 0
 * means all free memory from the heap start to below this routine's frame.  Returns whether an error was found. */
int32_t StRamTestRun(gaddr ctx)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    gaddr region = ctx + CTX_REGION;
    gaddr result = frame + 0x18;
    int32_t passes = 0, errors = 0, wait, delay;
    uint32_t loop, saved = 0x7F00, x;
    int64_t clock = 0;

    if (U32(ctx + CTX_SIZE) == 0) {
        region = frame + 0x28;
        U32(region) = U32(ctx + 8);
        U32(region + 4) = U32(ctx + 0xC);
        U32(region + 8) = U32(ctx + 0x10);
        U32(region + 4) = (frame - 0x1D8u) - gdl_call_i4(FN_STACK_SIZE, 0, 0, 0, 0);
        U32(region) = gdl_call_i4(FN_STACK_SIZE, 0, 0, 0, 0) | 0xA0000000u;
    }
    wait = 0x3C;
    loop = U32(ctx + CTX_FLAGS) & 8;
    StRamTestReport(region, 0, ctx, 0, 0);
    do {
        x = SwitchBits(0);
        if ((x & 0x140000) == 0)
            break;
        wait -= 1;
        FrameWait();
    } while (-1 < wait);
    if (wait < 0)
        loop = 1;
    if (loop != 0) {
        TextAt(-1, 2, S_LOOPING, 0);
        TimeDelay(0);
    }
    while (passes == 0 || loop != 0) {
        int32_t failed;

        TextClear(1, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 2);
        TextClear(1, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 2);
        TimeDelay(0);
        if ((U32(ctx + CTX_FLAGS) & 0x10) != 0) {
            clock = (int32_t)gdl_call_i4(FN_TIMEKEEPER_D20C, 0xFFFFFFFFu, 0, 0, 0);
            if (-1 < clock)
                TimeDelay((uint32_t)clock);
        }
        if ((U32(ctx + CTX_FLAGS) & 1) != 0)
            saved = gdl_call_i4(FN_STARTUP_111C8, 0x7F00, 0, 0, 0);
        if ((U32(ctx + CTX_FLAGS) & 0x20) == 0)
            failed = (int32_t)StRamWalkTest(region, result) != 0;
        else
            failed = (int32_t)StRamPatternTest(region, result) != 0;
        if ((U32(ctx + CTX_FLAGS) & 1) != 0)
            gdl_call_i4(FN_STARTUP_111C8, saved, 0, 0, 0);
        if ((U32(ctx + CTX_FLAGS) & 2) != 0)
            gdl_call_i4(FN_VIDEO_800DE0F8, 0, 0, 0, 0);
        if ((U32(ctx + CTX_FLAGS) & 0x10) != 0)
            gdl_call_i4(FN_TIMEKEEPER_D20C, (uint32_t)clock, 0, 0, 0);
        delay = 0x78;
        if ((U32(ctx + CTX_FLAGS) & 6) != 0) {
            gdl_call_i4(FN_VIDEO_RESET1, 0, 0, 0, 0);
            gdl_call_i4(FN_VIDEO_RESET2, 0, 0, 0, 0);
        }
        passes += 1;
        if (!failed) {
            StRamTestReport(region, 0, ctx, passes, errors);
        } else {
            delay = 0x7FFFFFF0;
            errors += 1;
            StRamTestReport(region, result, ctx, passes, errors);
        }
        StPrompt(I32(G_TEXT_ROWS) - 3, S_TO_HOLD_DISPLAY, S_PRESS_AND_HOLD_P1, 0x8800);
        if (loop == 0) {
            StPressP2(0x8800);
        } else {
            TextAt(-1, 2, S_LOOPING, 0);
            TextClear(1, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 2);
            StPrompt(I32(G_TEXT_ROWS) - 2, S_TO_STOP_LOOPING, S_PRESS_P2, 0x8800);
        }
        for (; delay != 0; delay--) {
            if ((SwitchBits(0x600000) & 0x600000) != 0) {
                delay = 1;
                loop = 0;
            }
            if ((SwitchBits(0) & 0x140000) != 0)
                delay += 1;
            if ((SwitchBits(0x140000) & 0x140000) != 0)
                delay = 0x78;
            FrameWait();
        }
    }
    TextClear(1, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 2);
    TextClear(1, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 2);
    gdl_guest_frame_release();
    return errors != 0;
}

/* 0x800E3144  The RAM test menu: three options (start address, length, mask) preset to all free memory; TEST runs StRamTestRun. */
int32_t StRamTestMenu(gaddr ctx)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xD8);
    gaddr opts = frame + 0x10;
    gaddr lctx = frame + 0xB0;
    uint32_t i, r;
    uint32_t x;

    for (i = 0; i < 6; i++)
        U32(lctx + 4 * i) = U32(ctx + 4 * i);
    opt_copy(opts, T_RAM_OPTIONS);
    x = gdl_call_i4(FN_STACK_SIZE, 0, 0, 0, 0);
    if (x == 0) {
        gdl_call_i4(FN_HEAP_INIT, 0, 0, 0, 0);
        x = gdl_call_i4(FN_STACK_SIZE, 0, 0, 0, 0);
    }
    if (x != 0) {
        U32(opts + 4) = x | 0xA0000000u;
        U32(opts + OPT_STRIDE + 4) = ((frame - x) - 0x3FF0u) & 0xFFFFFF00u;
    } else {
        U32(opts + 4) = 0;
        U32(opts + OPT_STRIDE + 4) = 0;
    }
    for (i = 0; i < 4; i++)
        StRamTestOptionSet(opts + i * OPT_STRIDE, (int32_t)i, lctx);
    for (;;) {
        TextClear(2, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 4);
        TextClear(2, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 4);
        StPrompt(I32(G_TEXT_ROWS) - 3, S_TO_START_TEST, S_PRESS_P1, 0x8800);
        StPressP2(0x8800);
        r = (uint32_t)StOptionMenu(opts, 0x800E30A0u, lctx);
        if ((r & 0x600000) != 0)
            break;
        if ((r & 0x140000) != 0) {
            TextClear(2, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 4);
            TextClear(2, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 4);
            TimeDelay(0);
            StRamTestRun(lctx);
        }
    }
    gdl_guest_frame_release();
    return 0;
}
