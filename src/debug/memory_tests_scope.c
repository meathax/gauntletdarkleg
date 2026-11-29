/* Memory tests (module memory_tests): the RAM pattern test, the scope loops and their menus, the MEMORY TESTS menu. */
#include "debug/memory_tests_priv.h"

#define G_MENU_COPY_OPTS 0x80212A78u /* the scope loop menu's option records, copied from the ROM table */

/* 0x800E35F8  The MEMORY TESTS menu of the self-test (a menu of records of 0x18 bytes). */
void StMemoryTestsMenu(void) { StMenuRun(T_MEMTEST_MENU, 0x18, 0, 0); }

/* 0x800E457C  The SCOPE LOOPS menu of the self-test (records of 12 bytes). */
void StScopeLoopsMenu(void) { StMenuRun(T_SCOPE_MENU, 0xC, 0x9000, 0); }

/* 0x800E3C48  The RAM pattern test over region {address, size, mask}: writes the repeating pattern B66DDBB6 DBB66DDB 6DDBB66D (3
 * words, rotated by 1 per pass) over the region, then folds the words with XOR (each word replaced by its XOR with the one
 * before it) and checks that the checksum is 0 under the mask; three passes.  Returns the bad bits; `result` gets {address, 0,
 * bad bits, pass}. */
uint32_t StRamPatternTest(gaddr region, gaddr result)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t pass = 0;
    uint32_t p0 = 0xB66DDBB6u, p1 = 0xDBB66DDBu, p2 = 0x6DDBB66Du;
    uint32_t mask = U32(region + 8), chk, words, trip, rem, n, next0, next2;
    gaddr p, q;

    if (mask == 0)
        mask = 0xFFFFFFFFu;
    for (;;) {
        chk = 0;
        words = (U32(region + 4) + 3) >> 2;
        trip = words / 3;
        p = U32(region);
        rem = words % 3;
        while (trip != 0) {
            n = trip;
            if ((int32_t)trip > 0x3FF)
                n = 0x3FF;
            trip -= n;
            for (; n != 0; n--) {
                U32(p) = p2;
                U32(p + 4) = p1;
                U32(p + 8) = p0;
                p += 12;
            }
            gdl_hw_write8(W_KEEPALIVE, 0);
        }
        if (rem != 0) {
            U32(p) = p2;
            if (rem != 1)
                U32(p + 4) = p1;
        }
        q = U32(region);
        words = (U32(region + 4) + 3) >> 2;
        if (1 < words) {
            do {
                int32_t m = (int32_t)words - 1;

                if (0x3FF < m)
                    m = 0x3FF;
                words -= (uint32_t)m;
                while (m -= 1, -1 < m) {
                    chk = U32(q);
                    q += 4;
                    chk = U32(q) ^ chk;
                    U32(q) = chk;
                }
                gdl_hw_write8(W_KEEPALIVE, 0);
            } while (1 < (int32_t)words);
        }
        if (words != 0)
            chk = chk ^ U32(q);
        pass += 1;
        next0 = p1;
        next2 = p2;
        if (pass < 3) {
            next0 = p0;
            next2 = p1;
            p0 = p2;
        }
        chk &= mask;
        if (chk != 0)
            break;
        p1 = next0;
        p2 = next2;
        if (pass >= 3)
            return 0;
    }
    if (result == 0)
        return chk;
    U32(result + 4) = 0;
    U32(result + 8) = chk;
    U32(result + 12) = (uint32_t)pass;
    U32(result) = U32(region);
    return chk;
}

/* 0x800E3E90  The scope loop: repeats an access at address ctx+0, `count` (ctx+0xC) times, for an oscilloscope: mode (ctx+0x10) 0/1/2 =
 * byte / halfword / word; flags (ctx+0x14): 2 = write the value (4 = alternate the values at ctx+4 and ctx+8), 1 = read each
 * write back; without bit 2 only reads.  Flags 4 without 2: nothing. */
void StScopeLoop(gaddr ctx)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t flags = U32(ctx + 0x14);
    int32_t count = I32(ctx + 0xC);
    int32_t mode = I32(ctx + 0x10);
    int32_t n;
    uint32_t rb = flags & 1;
    gaddr a = U32(ctx);

    if ((flags & 6) == 4)
        return;
    if ((flags & 4) == 0) {
        if ((flags & 2) == 0) {
            if (mode == 1) {
                for (n = count; n > 0; n--)
                    (void)*(volatile uint16_t *)gdl_host(a);
            } else if (mode == 0) {
                for (n = count; n > 0; n--)
                    (void)*(volatile uint8_t *)gdl_host(a);
            } else if (mode == 2) {
                for (n = count; n > 0; n--)
                    (void)*(volatile uint32_t *)gdl_host(a);
            }
        } else if (mode == 1) {
            volatile uint16_t *w = (volatile uint16_t *)gdl_host(a);
            uint16_t v = U16(ctx + 4);

            for (n = count; n > 0; n--) {
                *w = v;
                if (rb != 0)
                    (void)*w;
            }
        } else if (mode == 0) {
            volatile uint8_t *w = (volatile uint8_t *)gdl_host(a);
            uint8_t v = U8(ctx + 4);

            for (n = count; n > 0; n--) {
                *w = v;
                if (rb != 0)
                    (void)*w;
            }
        } else if (mode == 2) {
            volatile uint32_t *w = (volatile uint32_t *)gdl_host(a);
            uint32_t v = U32(ctx + 4);

            for (n = count; n > 0; n--) {
                *w = v;
                if (rb != 0)
                    (void)*w;
            }
        }
    } else if (mode == 1) {
        volatile uint16_t *w = (volatile uint16_t *)gdl_host(a);
        uint16_t v1 = U16(ctx + 4), v2 = U16(ctx + 8);

        for (n = count; n > 0; n--) {
            *w = v1;
            if (rb != 0)
                (void)*w;
            *w = v2;
            if (rb != 0)
                (void)*w;
        }
    } else if (mode == 0) {
        volatile uint8_t *w = (volatile uint8_t *)gdl_host(a);
        uint8_t v1 = U8(ctx + 4), v2 = U8(ctx + 8);

        for (n = count; n > 0; n--) {
            *w = v1;
            if (rb != 0)
                (void)*w;
            *w = v2;
            if (rb != 0)
                (void)*w;
        }
    } else if (mode == 2) {
        volatile uint32_t *w = (volatile uint32_t *)gdl_host(a);
        uint32_t v1 = U32(ctx + 4), v2 = U32(ctx + 8);

        for (n = count; n > 0; n--) {
            *w = v1;
            if (rb != 0)
                (void)*w;
            *w = v2;
            if (rb != 0)
                (void)*w;
        }
    }
}

/* 0x800E4274  Option setter of the scope loop menu: jumps to one of five handlers (a code table); 1 for another index. */
int64_t StScopeOptionSet(gaddr item, uint32_t idx, gaddr ctx)
{
    uint32_t value = U32(item + 4);
    switch (idx) {
    case 0: {
        uint32_t delta = value - U32(ctx);
        uint32_t mask = (1u << (U32(ctx + 0x10) & 31u)) - 1u;
        if ((int32_t)delta >= 0 && delta < mask) value += mask;
        value &= ~mask;
        U32(item + 4) = value;
        U32(ctx) = value;
        break;
    }
    case 1: {
        if ((int32_t)value < 0) value = 2;
        else if (value >= 3) value = 0;
        uint32_t label = U32(0x8014C808u + value * 4u);
        U32(ctx + 0x10) = value;
        U32(item + 4) = value;
        U32(item + 0x10) = label;
        U32(ctx) &= UINT32_MAX << value;
        break;
    }
    case 2: {
        uint32_t units = (uint32_t)(((uint64_t)value * 0x431BDE83u) >> 50);
        if (value != units * 1000000u) value = (units + 1u) * 1000000u;
        U32(item + 4) = value;
        U32(ctx + 0xC) = value;
        break;
    }
    case 3: U32(ctx + 4) = value; break;
    case 4: U32(ctx + 8) = value; break;
    }
    return 1;
}

/* 0x800E439C  The scope loop menu (a record of the SCOPE LOOPS menu with the flags at +8: 2 = second value, 4 = read-back
 * offered): the option records are copied from the ROM table (the first time completely, afterwards only the labels, so the
 * values the operator set stay); the options a mode does not offer are cut off by clearing their label; TEST runs the loop until
 * a stop button. */
int32_t StScopeLoopMenu(gaddr rec)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr lctx = gdl_guest_alloca(0x20);
    gaddr src = T_SCOPE_OPTIONS, dst = G_MENU_COPY_OPTS;
    uint32_t flags, i, r;
    int32_t v;

    if (U32(G_MENU_COPY_OPTS) == 0) {
        opt_copy(dst, src);
    } else {
        do {
            U32(dst) = U32(src);
            v = I32(dst);
            src += OPT_STRIDE;
            dst += OPT_STRIDE;
        } while (v != 0);
    }
    flags = U32(rec + 8);
    if ((flags & 4) == 0)
        U32(G_MENU_COPY_OPTS + 0xA0) = 0;
    if ((flags & 2) == 0)
        U32(G_MENU_COPY_OPTS + 0x78) = 0;
    OsMemset(GPTR(void, lctx), 0, 0x18);
    U32(lctx + 0x14) = flags;
    i = 0;
    dst = G_MENU_COPY_OPTS;
    do {
        if (U32(dst) == 0)
            break;
        StScopeOptionSet(dst, i, lctx);
        i += 1;
        dst += OPT_STRIDE;
    } while (i < 6);
    for (;;) {
        int32_t n = 0;
        gaddr o = G_MENU_COPY_OPTS;

        r = (uint32_t)StOptionMenu(G_MENU_COPY_OPTS, 0x800E4274u, lctx);
        if ((r & 0x600000) != 0)
            break;
        while (U32(o) != 0) {
            if ((U16(o + OPT_FLAGS) & 0x1000) != 0)
                n += 1;
            o += OPT_STRIDE;
        }
        if (n == 0 && (r & 0x140000) != 0) {
            do {
                StScopeLoop(lctx);
                FrameWait();
            } while ((SwitchBits(0x600000) & 0x600000) == 0);
        }
    }
    return 0;
}
