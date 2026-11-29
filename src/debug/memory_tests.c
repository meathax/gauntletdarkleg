/* Operator memory tests (module memory_tests, 0x800E1A50 .. 0x800E7CE0): the BRAM erase test, the memory dump, the
 * RAM walking-bit / pattern tests, the scope loops, and the option-menu widgets (editable value columns, choice
 * lists) with the DIP switch display.  Text goes to the operator display (bridged 'video' routines); buttons come from
 * the latched switch word (SwitchBits).  The test routines work on the region {address, size, mask} of a test
 * context.  The cabinet switch scan StSwitchScan 0x800E75A8 (IOASIC ports, its jump-table cases 0x800E77BC..0x800E7CB0) is in
 * memory_tests_choice.c.  The jump-table cases 0x800E23CC.. / 0x800E42A4.. belong to the two option setters.  Not written: the code
 * 0x800E5FD8.. (the controls test, 4644 bytes), which the function list does not cover. */
#include "debug/memory_tests_priv.h"

/* ---- BRAM erase test ---- */

/* 0x800E2164  Option setter of the BRAM menu: item 0 = start address (0xA4600000 .. 0xA4607FEC), item 1 = length (at most
 * 0x7FF0, not beyond the end 0xA4607FF0); an address of 1 or 3 mod 4 is moved to a multiple of 4. */
int32_t StBramOptionSet(gaddr item, int32_t idx, gaddr ctx)
{
    uint32_t p = U32(item + 4);

    if (idx == 0) {
        if ((p & 3) == 1)
            p += 3;
        else if ((p & 3) == 3)
            p -= 3;
        if (p > 0xA4607FEFu)
            p = 0xA4607FECu;
        if (p < 0xA4600000u)
            p = 0xA4600000u;
        if (p + U32(ctx + CTX_SIZE) > 0xA4607FEFu)
            U32(ctx + CTX_SIZE) = 0xA4607FF0u - p;
        U32(item + 4) = p;
        U32(ctx + CTX_REGION) = p;
    } else if (idx == 1) {
        if ((p & 3) == 1)
            p += 3;
        else if ((p & 3) == 3)
            p -= 3;
        if (p > 0x7FF0u)
            p = 0x7FF0u;
        if (p + U32(ctx + CTX_REGION) > 0xA4607FEFu)
            p = 0xA4607FF0u - U32(ctx + CTX_REGION);
        U32(item + 4) = p;
        U32(ctx + CTX_SIZE) = p;
    }
    return 1;
}

/* 0x800E1A50  "THIS TEST COMPLETELY ERASES THE BRAM": asks the operator to hold the test button for 5 seconds, then runs the
 * test pass after pass (80011EBC, the helper that tests the battery RAM), reporting each; returns whether an error was
 * found. */
int32_t StBramEraseTest(gaddr ctx)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr res = gdl_guest_alloca(0x20);  /* result of the helper: +4, +0xC, +0x10, +0x14 */
    gaddr rep = gdl_guest_alloca(0x10);  /* the result as the report wants it */
    gaddr region = ctx + CTX_REGION;
    int32_t errors = 0, passes = 0, t0, t1, t2, delay;
    uint32_t loop, saved = 0x7F00;
    int32_t len;
    uint32_t x;

    TextAt(-1, I32(G_TEXT_ROWS) / 2, S_ERASES_BRAM, 0x1000);
    TextAt(-1, I32(G_TEXT_ROWS) / 2 + 1, S_ARE_YOU_SURE, 0x1000);
    len = (int32_t)gdl_strlen(GPTR(char, S_PRESS_AND_HOLD_P1));
    TextAt((I32(G_TEXT_COLS) - (len + 7)) / 2, I32(G_TEXT_ROWS) / 2 + 3, S_IF_SO, 0x8800);
    TextCont(S_PRESS_AND_HOLD_P1, 0x8800);
    TextAt((int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x17) >> 1), I32(G_TEXT_ROWS) / 2 + 5, S_TIME_TO_CHANGE, 0x1C00);
    SwitchBits(0xFFFFFFFFu);
    t0 = I32(G_ST_TICKS);
    do {
        TextDecAt((int32_t)(((uint32_t)(I32(G_TEXT_COLS) - 0x17) >> 1) + 0x1B), I32(G_TEXT_ROWS) / 2 + 5,
                  (300u - (uint32_t)(I32(G_ST_TICKS) - t0)) / 0x3C + 1, 4, 2, 0x800);
        TimeDelay(0);
        x = SwitchBits(0x140000);
        t1 = I32(G_ST_TICKS);
        if ((x & 0x140000) != 0)
            break;
    } while ((uint32_t)(I32(G_ST_TICKS) - t0) < 300);
    if (!((uint32_t)(I32(G_ST_TICKS) - t0) < 300))
        return 0;
    do {
        TextDecAt((int32_t)(((uint32_t)(I32(G_TEXT_COLS) - 0x17) >> 1) + 0x1B), I32(G_TEXT_ROWS) / 2 + 5,
                  (300u - (uint32_t)(I32(G_ST_TICKS) - t1)) / 0x3C + 1, 4, 2, 0x1000);
        TimeDelay(0);
        if ((SwitchBits(0) & 0x140000) == 0)
            break;
    } while ((uint32_t)(I32(G_ST_TICKS) - t1) < 300);
    if (!(299 < (uint32_t)(I32(G_ST_TICKS) - t1)))
        return 0;
    TextClear(1, I32(G_TEXT_ROWS) / 2, I32(G_TEXT_COLS) - 2);
    TextClear(1, I32(G_TEXT_ROWS) / 2 + 1, I32(G_TEXT_COLS) - 2);
    TextClear(1, I32(G_TEXT_ROWS) / 2 + 3, I32(G_TEXT_COLS) - 2);
    TextClear(1, I32(G_TEXT_ROWS) / 2 + 5, I32(G_TEXT_COLS) - 2);
    TextAt(-1, I32(G_TEXT_ROWS) / 2, S_PRESS_AND_HOLD_P1, 0x8800);
    TextAt(-1, I32(G_TEXT_ROWS) / 2 + 1, S_TO_LOOP, 0x8800);
    loop = U32(ctx + CTX_FLAGS) & 8;
    StRamTestReport(region, 0, ctx, 0, errors);
    t2 = I32(G_ST_TICKS);
    do {
        if ((SwitchBits(0) & 0x140000) == 0)
            break;
        FrameWait();
    } while ((uint32_t)(I32(G_ST_TICKS) - t2) < 0x3C);
    if (0x3B < (uint32_t)(I32(G_ST_TICKS) - t2))
        loop = 1;
    if (loop != 0)
        TextAt(-1, 2, S_LOOPING, 0);
    TextClear(1, I32(G_TEXT_ROWS) / 2, I32(G_TEXT_COLS) - 2);
    TextClear(1, I32(G_TEXT_ROWS) / 2 + 1, I32(G_TEXT_COLS) - 2);
    while (passes == 0 || loop != 0) {
        int32_t failed;

        TextClear(1, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 2);
        TextClear(1, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 2);
        TimeDelay(0);
        if ((U32(ctx + CTX_FLAGS) & 1) != 0)
            saved = gdl_call_i4(FN_STARTUP_111C8, 0x7F00, 0, 0, 0);
        failed = (int32_t)gdl_call_i4(FN_BRAM_HELPER, res, 0, 0, 0);
        if ((U32(ctx + CTX_FLAGS) & 1) != 0)
            gdl_call_i4(FN_STARTUP_111C8, saved, 0, 0, 0);
        delay = 0x78;
        passes += 1;
        if (failed == 0) {
            StRamTestReport(region, 0, ctx, passes, errors);
        } else {
            delay = 0x7FFFFFF0;
            errors += 1;
            U32(rep + 0) = U32(res + 0x10);
            U32(rep + 4) = U32(res + 0xC);
            U32(rep + 8) = U32(res + 4);
            U32(rep + 12) = U32(res + 0x14);
            StRamTestReport(region, rep, ctx, passes, errors);
            TextAt(0xD, 0x11, S_FAILED_DURING, 0x1C00);
            TextAt(0xD, 0x12, U32(T_FAIL_STEPS + 4 * U32(res + 0x14)), 0x1800);
        }
        StPrompt(I32(G_TEXT_ROWS) - 3, S_TO_HOLD_DISPLAY, S_PRESS_AND_HOLD_P1, 0x8800);
        if (loop == 0) {
            StPressP2(0x8800);
        } else {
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
    return errors != 0;
}

/* 0x800E2254  The BRAM menu: two options (start address, length) and the test: runs StBramEraseTest when TEST is pressed. */
int32_t StBramMenu(gaddr ctx)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr opts = gdl_guest_alloca(0x80);   /* 3 option records */
    gaddr lctx = gdl_guest_alloca(0x20);   /* the context copy */
    uint32_t i, r;

    StPressP2(0x8800);
    for (i = 0; i < 6; i++)
        U32(lctx + 4 * i) = U32(ctx + 4 * i);
    opt_copy(opts, T_BRAM_OPTIONS);
    for (i = 0; i < 3; i++)
        StBramOptionSet(opts + i * OPT_STRIDE, (int32_t)i, lctx);
    for (;;) {
        r = (uint32_t)StOptionMenu(opts, 0x800E2164u, lctx);
        if ((r & 0x600000) != 0)
            break;
        if ((r & 0x140000) != 0)
            StBramEraseTest(lctx);
    }
    return 0;
}

/* ---- memory dump ---- */

/* 0x800E239C  Option setter of the dump menu: jumps to one of five handlers (a code table); 1 for another index. */
int64_t StMemDumpOptionSet(gaddr item, uint32_t idx, gaddr ctx)
{
    uint32_t value = U32(item + 4);
    switch (idx) {
    case 0: {
        uint32_t width = U32(ctx + 0x10) & 15u;
        if (width) {
            uint32_t old = U32(ctx + 8);
            --width;
            if (old < value) value += width;
            value &= ~width;
        }
        U32(item + 4) = value;
        U32(ctx + 8) = value;
        break;
    }
    case 1: {
        uint32_t limit = U32(0x80212A68u);
        if (limit < value) value = limit;
        if (value) U32(ctx + 0xC) = value;
        U32(item + 4) = value;
        break;
    }
    case 2: {
        uint32_t width = U32(ctx + 0x10) & 15u;
        if (!width) width = value == 1 || value == 2 || value == 4 || value == 8 ? value : 4;
        if (width < value) {
            if (width < 8) width <<= 1;
        } else if (value < width && width >= 2) width >>= 1;
        U32(item + 4) = width;
        U32(ctx + 0x10) = (U32(ctx + 0x10) & ~15u) | width;
        break;
    }
    case 3:
        if (value - 1u <= 0x00FFFFFEu) {
            U32(item + 4) = value;
            U32(ctx + 0x10) = (U32(ctx + 0x10) & 31u) | (value << 5);
        } else U32(item + 4) = U32(ctx + 0x10) >> 5;
        break;
    case 4:
        value &= 1u;
        U32(item + 4) = value;
        U32(ctx + 0x10) = (U32(ctx + 0x10) & ~16u) | (value << 4);
        break;
    }
    return 1;
}

/* 0x800E250C  Draws the memory dump: a header (Addr, +0 ... +F columns depending on the width), then lines of the data at the
 * context's address (+8), `size` (+0xC) bytes, width = flags & 0xF, stride = flags >> 5 (in units of the width); flags bit 4:
 * the address moves on. */
int32_t StMemoryDump(gaddr ctx)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t y = 7, x0 = 0, line, cols, n, k, left;
    uint32_t flags, width, stride;
    gaddr p;

    while (y < I32(G_TEXT_ROWS) - 2) {
        TextClear(1, y, I32(G_TEXT_COLS) - 2);
        y += 1;
    }
    left = I32(ctx + CTX_SIZE);
    flags = U32(ctx + 0x10);
    width = flags & 0xF;
    p = (U32(ctx + 8) - 1 + width) & (uint32_t)-(int32_t)width;
    stride = flags >> 5;
    cols = I32(G_MEM_COLS);
    {
        int32_t w = 0;

        if (width == 2) {
            w = cols * 10;
            x0 = ((I32(G_TEXT_COLS) - w) - 9) / 2;
        } else if (width == 1) {
            w = cols * 12;
            x0 = ((I32(G_TEXT_COLS) - w) - 9) / 2;
        } else if (width == 4) {
            w = cols * 9;
            x0 = ((I32(G_TEXT_COLS) - w) - 9) / 2;
        } else if (width == 8) {
            w = cols * 0x44;
            if (w < 0)
                w += 7;
            w >>= 3;
            x0 = ((I32(G_TEXT_COLS) - w) - 9) / 2;
        }
    }
    TextAt(x0 + 2, 9, S_DUMP_ADDR, 0x1C00);
    if (width == 2) {
        if (stride < 0x801) {
            TextCont(S_DUMP_3, 0x1C00);
            for (k = 0, n = 0; k < cols << 1; k++) {
                uint32_t col = (uint32_t)n * 2;

                TextCont(S_DUMP_PLUS, 0x1C00);
                n += (int32_t)stride;
                TextHex(col, 3, 0, 0x1C00);
            }
        }
    } else if (width < 3) {
        if (width == 1 && stride == 1) {
            TextCont(S_DUMP_HDR1, 0x1C00);
            if (cols == 4)
                TextCont(S_DUMP_HDR2, 0x1C00);
        }
    } else if (width == 4) {
        if (stride < 0x4000001u) {
            TextCont(S_DUMP_3, 0x1C00);
            for (k = 0, n = 0; k < cols; k++) {
                uint32_t col = (uint32_t)n * 4;

                TextCont(S_DUMP_PLUS, 0x1C00);
                n += (int32_t)stride;
                TextHex(col, 7, 0, 0x1C00);
            }
        }
    } else if (width == 8) {
        TextCont(S_DUMP_3, 0x1C00);
        for (k = 0, n = 0; k < cols / 2; k++) {
            uint32_t col = (uint32_t)n * 8;

            TextCont(S_DUMP_4PLUS, 0x1C00);
            n += (int32_t)stride;
            TextHex(col, 8, 0, 0x1C00);
            TextCont(S_DUMP_4, 0x1C00);
        }
    }
    line = 10;
    if (left != 0) {
        do {
            if (I32(G_MEM_ROWS) + 10 <= line)
                break;
            TextHexAt(x0, line, p, 8, 0, 0x1C00);
            TextCont(S_SPACE, 0x1C00);
            if (width == 2) {
                for (k = 0; left != 0 && k < cols << 1; k++) {
                    uint16_t v;

                    TextCont(S_SPACE, 0x1C00);
                    left -= 2;
                    v = U16(p);
                    p += stride * 2;
                    TextHex(v, 4, 0, 0);
                }
            } else if (width < 3) {
                if (width == 1) {
                    for (k = 0; left != 0 && k < cols << 2; k++) {
                        uint8_t v;

                        TextCont(S_SPACE, 0x1C00);
                        v = U8(p);
                        p += stride;
                        left -= 1;
                        TextHex(v, 2, 0, 0);
                    }
                }
            } else if (width == 4) {
                for (k = 0; left != 0 && k < cols; k++) {
                    uint32_t v;

                    TextCont(S_SPACE, 0x1C00);
                    left -= 4;
                    v = U32(p);
                    p += stride * 4;
                    TextHex(v, 8, 0, 0);
                }
            } else if (width == 8) {
                for (k = 0; left != 0 && k < cols / 2; k++) {
                    uint32_t v;

                    TextCont(S_SPACE, 0x1C00);
                    left -= 8;
                    TextHex(U32(p + 4), 8, 0, 0);
                    v = U32(p);
                    p += stride * 8;
                    TextHex(v, 8, 0, 0);
                }
            }
            line += 1;
        } while (left != 0);
    }
    if (((flags >> 4) & 1) != 0)
        U32(ctx + 8) = p;
    return 0;
}

/* 0x800E2B10  The memory dump menu: five options (address, size, width, ...) set up for the screen; TEST dumps. */
int32_t StMemoryDumpMenu(gaddr ctx)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr opts = gdl_guest_alloca(0xF8);   /* 6 option records */
    gaddr lctx = gdl_guest_alloca(0x20);
    uint32_t i, r;

    StPressP2(0x8800);
    for (i = 0; i < 6; i++)
        U32(lctx + 4 * i) = U32(ctx + 4 * i);
    opt_copy(opts, T_DUMP_OPTIONS);
    I32(G_MEM_COLS) = 2;
    if (0x3F < I32(G_TEXT_COLS))
        I32(G_MEM_COLS) = 4;
    I32(G_MEM_ROWS) = I32(G_TEXT_ROWS) - 0xD;
    I32(G_MEM_BYTES) = I32(G_MEM_ROWS) * I32(G_MEM_COLS) * 4;
    U32(opts + OPT_STRIDE + 4) = 0x100;
    if (I32(G_MEM_BYTES) < 0x101)
        U32(opts + OPT_STRIDE + 4) = (uint32_t)I32(G_MEM_BYTES);
    for (i = 0; i < 6; i++)
        StMemDumpOptionSet(opts + i * OPT_STRIDE, i, lctx);
    for (;;) {
        r = (uint32_t)StOptionMenu(opts, 0x800E239Cu, lctx);
        if ((r & 0x600000) != 0)
            break;
        if ((r & 0x140000) != 0) {
            StMemoryDump(lctx);
            U32(opts + 4) = U32(lctx + 8);
        }
    }
    return 0;
}

/* ---- RAM test ---- */

/* 0x800E3624  Progress hook of the RAM walking test (an empty routine). */
void StMemTestProgress(int32_t step) { (void)step; }

/* 0x800E362C  The RAM walking-bit test over region {address, size (0 = up to the stack), mask}: clears the region, then walks a
 * one through each word (0x80000000, 0xC0000000, ...) checking it reads back, down, then the same from all ones.  Returns the
 * differing bits of the first error and fills `result` {address, expected, got, pass}; 0 when the region is good.  The pass
 * number goes negative at the first failure. */
uint32_t StRamWalkTest(gaddr region, gaddr result)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr start = U32(region), p, end, left_p = 0;
    uint32_t size = U32(region + 4), mask = U32(region + 8), nmask = 0;
    uint32_t words, bit, exp = 0, got = 0xFFFFFFFFu, left, n;
    int32_t pass = 1, k;

    if (size == 0)
        size = (uint32_t)((((int32_t)((frame + 0x10) - start) >> 2) - 0x2A) * 4);
    words = size >> 2;
    if (mask == 0)
        mask = 0xFFFFFFFFu;
    else
        nmask = ~mask;
    p = start;
    left = words;
    while (left != 0) {
        n = 0x3FF;
        if (left < 0x400)
            n = left;
        left -= n;
        while (n-- != 0) {
            U32(p) = 0;
            p += 4;
        }
        gdl_hw_write8(W_KEEPALIVE, 0);
    }
    end = start + words * 4;
    left_p = start;
    gdl_call_i4(FN_MEM_PROGRESS, 1, 0, 0, 0);
    left = words;
    p = start;
    /* pass 1: walk a one up through every word, from the first word up */
    if (nmask == 0) {
        while (left != 0) {
            n = 0x1F;
            if (left < 0x20)
                n = left;
            k = (int32_t)n - 1;
            if (k != -1) {
                do {
                    exp = 0;
                    bit = 0x80000000u;
                    do {
                        got = U32(p);
                        if (got != exp)
                            break;
                        exp = got ^ bit;
                        bit >>= 1;
                        U32(p) = exp;
                    } while (bit != 0);
                    if (bit != 0) {
                        pass = -pass;
                        break;
                    }
                    got = U32(p);
                    if (got != exp) {
                        pass = -pass;
                        break;
                    }
                    p += 4;
                    if (p == 0 || (k -= 1, k == -1))
                        break;
                } while (1);
            }
            if (pass < 0)
                goto done;
            gdl_hw_write8(W_KEEPALIVE, 0);
            left -= n;
        }
    } else if (start <= end - 4) {
        do {
            exp = 0;
            bit = 0x80000000u;
            if ((int32_t)nmask < 0)
                for (bit = 0x40000000u; (bit & nmask) != 0; bit >>= 1)
                    ;
            if (bit != 0) {
                do {
                    got = U32(p);
                    if (((got ^ exp) & mask) != 0)
                        break;
                    exp ^= bit;
                    do {
                        bit >>= 1;
                    } while ((bit & nmask) != 0);
                    U32(p) = exp;
                } while (bit != 0);
                if (bit != 0) {
                    pass = -1;
                    break;
                }
            }
            p += 4;
            if (p == 0 || end - 4 < p)
                break;
        } while (1);
    }
    if (pass < 0)
        goto done;
    /* pass 2: check from the last word down that the all-ones pattern is read back */
    pass += 1;
    gdl_call_i4(FN_MEM_PROGRESS, (uint32_t)pass, 0, 0, 0);
    left = words;
    p = end;
    if (nmask == 0) {
        do {
            if (left == 0)
                break;
            n = 0x3FF;
            if (left < 0x400)
                n = left;
            left -= n;
            do {
                n -= 1;
                if (n == 0xFFFFFFFFu)
                    goto down1;
                p -= 4;
                got = U32(p);
            } while (got == exp);
            pass = -pass;
down1:
            gdl_hw_write8(W_KEEPALIVE, 0);
        } while (got == exp);
    } else {
        if (end != start) {
            do {
                p -= 4;
                got = U32(p);
                if (((got ^ exp) & mask) != 0) {
                    pass = -pass;
                    break;
                }
            } while (p != start);
            if (p != start)
                goto after2;
        }
        got = U32(p);
        if (((got ^ exp) & mask) != 0) {
            if (pass < 0)
                goto done;
            pass = -pass;
        }
    }
after2:
    if (-1 < pass) {
        /* pass 3: walk a zero (from all ones) up through every word */
        pass += 1;
        gdl_call_i4(FN_MEM_PROGRESS, (uint32_t)pass, 0, 0, 0);
        end = start + words * 4;
        left = words;
        p = start;
        if (nmask == 0) {
            do {
                if (left == 0)
                    goto pass4;
                n = 0x1F;
                if (left < 0x20)
                    n = left;
                left -= n;
                k = (int32_t)n - 1;
                if (k != -1) {
                    do {
                        exp = 0xFFFFFFFFu;
                        bit = 0x80000000u;
                        do {
                            got = U32(p);
                            if (got != exp)
                                break;
                            exp = got ^ bit;
                            bit >>= 1;
                            U32(p) = exp;
                        } while (bit != 0);
                        if (bit != 0) {
                            pass = -pass;
                            break;
                        }
                        got = U32(p);
                        if (got != exp) {
                            pass = -pass;
                            break;
                        }
                        p += 4;
                        if (p == 0 || (k -= 1, k == -1))
                            break;
                    } while (1);
                }
                gdl_hw_write8(W_KEEPALIVE, 0);
            } while (-1 < pass);
            goto done;
        }
        if (start <= end - 4) {
            do {
                exp = 0xFFFFFFFFu;
                bit = 0x80000000u;
                if ((int32_t)nmask < 0)
                    for (bit = 0x40000000u; (bit & nmask) != 0; bit >>= 1)
                        ;
                if (bit != 0) {
                    do {
                        got = U32(p);
                        if (((got ^ exp) & mask) != 0)
                            break;
                        exp ^= bit;
                        do {
                            bit >>= 1;
                        } while ((bit & nmask) != 0);
                        U32(p) = exp;
                    } while (bit != 0);
                    if (bit != 0) {
                        pass = -pass;
                        break;
                    }
                }
                p += 4;
                if (p == 0 || end - 4 < p)
                    break;
            } while (1);
        }
pass4:
        if (-1 < pass) {
            /* pass 4: check from the last word down */
            pass += 1;
            gdl_call_i4(FN_MEM_PROGRESS, (uint32_t)pass, 0, 0, 0);
            p = end;
            if (nmask == 0) {
                do {
                    if (words == 0)
                        break;
                    n = 0x3FF;
                    if (words < 0x400)
                        n = words;
                    words -= n;
                    do {
                        n -= 1;
                        if (n == 0xFFFFFFFFu)
                            goto down2;
                        p -= 4;
                        got = U32(p);
                    } while (got == exp);
                    pass = -pass;
down2:
                    gdl_hw_write8(W_KEEPALIVE, 0);
                } while (got == exp);
            } else {
                if (end != start) {
                    do {
                        p -= 4;
                        got = U32(p);
                        if (((got ^ exp) & mask) != 0) {
                            pass = -pass;
                            break;
                        }
                    } while (p != start);
                    if (p != start)
                        goto done;
                }
                got = U32(p);
                if (((got ^ exp) & mask) != 0 && -1 < pass)
                    pass = -pass;
            }
        }
    }
done:
    (void)left_p;
    if (result != 0) {
        U32(result + 12) = (uint32_t)pass;
        if (pass < 0)
            U32(result + 12) = (uint32_t)-pass;
        U32(result + 4) = exp & mask;
        U32(result) = p;
        U32(result + 8) = got & mask;
    }
    gdl_guest_frame_release();
    return (exp ^ got) & mask;
}

/* 0x800E3C1C  RAM walking test of the region {addr, size, mask} given as three values */
void StRamWalkTestWords(uint32_t addr, uint32_t size, uint32_t mask, gaddr result)
{
    /* the original's own 0x28-byte frame with the region at sp+0x10: StRamWalkTest's size-0 walk ("up to the
     * stack") ends relative to its frame, which lies just below this one */
    gaddr frame = gdl_guest_frame(0x28);
    gaddr region = frame + 0x10;

    U32(region) = addr;
    U32(region + 4) = size;
    U32(region + 8) = mask;
    StRamWalkTest(region, result);
    gdl_guest_frame_release();
}
