/* Memory tests (module memory_tests): the choice list widget (a column of labelled choices coded in a byte string), the DIP
 * switch display and the switch debouncer.
 *
 * A choice spec is a list of groups: byte 0 = (first bit << 3) | number of bits (the choice has 2^bits options), then the
 * label (optionally starting with '?' = shown only with the secret flag) and the option texts, all NUL terminated; an option
 * text starting with '*' is the default; a zero byte ends the spec. */
#include "debug/memory_tests_priv.h"

/* a parsed choice menu (0xA4 bytes): +0 count, +4 selected, +8 first shown, +0xC value, +0x10 original value, +0x18..0x1E rectangle
 * (u16 top, bottom, left, right), +0x24 the pointers to the groups */
#define CM_COUNT 0x00u
#define CM_SEL 0x04u
#define CM_TOP 0x08u
#define CM_VALUE 0x0Cu
#define CM_ORIG 0x10u
#define CM_R_TOP 0x18u
#define CM_R_BOTTOM 0x1Au
#define CM_R_LEFT 0x1Cu
#define CM_R_RIGHT 0x1Eu
#define CM_ITEMS 0x24u
#define CM_SIZE 0xA8u

/* 0x800E5CA8  The n-th group of a choice spec (hidden '?' groups are skipped unless the secret flag is set); 0 at the end. */
gaddr StChoiceItem(gaddr spec, int32_t n)
{
    gaddr q, p = spec;
    int32_t k;

    if (n < 0)
        return 0;
    do {
        q = p;
        p = q + 1;
        if (U8(q) == 0)
            break;
        k = 1 << (U8(q) & 7);
        if (U8(q + 1) == 0x3F) {
            p = q + 2;
            if ((U32(G_ST_FLAGS) & 0x10) == 0)
                n += 1;
        }
        for (; -1 < k; k--) {
            uint8_t b;

            do {
                b = U8(p);
                p += 1;
            } while (b != 0);
        }
        n -= 1;
    } while (-1 < n);
    if (U8(q) == 0)
        q = 0;
    return q;
}

/* 0x800E5D30  The bit pattern of the default options (marked with '*') of a choice spec. */
uint32_t StChoiceMarked(gaddr spec)
{
    uint32_t u = 0;
    uint8_t b = U8(spec), c;
    int32_t cnt, i;

    while (b != 0) {
        cnt = 1 << (b & 7);
        c = U8(spec + 1);
        spec += 2;
        while (c != 0) {
            c = U8(spec);
            spec += 1;
        }
        for (i = 0; i < cnt; i++) {
            c = U8(spec);
            if (c == 0x2A)
                u |= (uint32_t)i << (b >> 3);
            while (spec += 1, c != 0)
                c = U8(spec);
        }
        b = U8(spec);
    }
    return u;
}

/* 0x800E5034  Parses a choice spec into a choice menu (`out`: count at +0, the groups from +0x24): checks the groups (bits used,
 * overlaps); returns the number of groups or a negative error: -1 zero-bit group, -2 runs over bit 31, -3 two groups modify the
 * same bits, -4 not terminated within 32 groups, -5 no bits modified at all. */
int32_t StChoiceParse(gaddr spec, gaddr out)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t used = 0, bits, overlap;
    int32_t n = 0, ret;
    gaddr pb, slot = out;
    uint8_t b;

    U32(out + 8) = 0;
    U32(out + 4) = 0;
    for (;;) {
        pb = StChoiceItem(spec, n);
        if (pb == 0)
            goto done;
        b = U8(pb);
        if ((b >> 3) == 0 && (b & 7) == 0)
            break;
        if ((b & 7) == 0)
            return -1;
        if (0x1F < (int32_t)((b & 7u) + ((uint32_t)(b >> 3) - 1)))
            return -2;
        bits = ((1u << (b & 7)) - 1) << (b >> 3);
        overlap = used & bits;
        used |= bits;
        if (overlap != 0)
            return -3;
        U32(slot + CM_ITEMS) = pb;
        n += 1;
        slot += 4;
        if (0x1F < n)
            goto too_many;
    }
    U32(out + CM_ITEMS + 4 * (uint32_t)n) = 0;
too_many:
    ret = -4;
    if (pb == 0) {
done:
        if (used == 0) {
            ret = -5;
        } else {
            if (n < 0x20) {
                slot = out + 4 * (uint32_t)n;
                ret = n;
                do {
                    U32(slot + CM_ITEMS) = 0;
                    ret += 1;
                    slot += 4;
                } while (ret < 0x20);
            }
            U32(out) = (uint32_t)n;
            ret = n;
        }
    }
    return ret;
}

/* 0x800E552C  Scrolls the choice menu so that the selected group is shown: advances the first shown group (+8) while the groups from
 * it to the selected one do not fit in the rectangle (3 lines per group, 2 more for the "MORE" lines); returns the groups from
 * the first shown to the last, 0 when none. */
int32_t StChoiceScroll(gaddr m)
{
    int32_t rest = I32(m + CM_COUNT) - I32(m + CM_TOP), cnt, need;

    do {
        if (rest < 1)
            return 0;
        cnt = rest;
        if (rest + I32(m + CM_TOP) <= I32(m + CM_SEL)) {
            cnt = I32(m + CM_TOP) + 1;
            I32(m + CM_TOP) = cnt;
            cnt = I32(m + CM_COUNT) - cnt;
        }
        rest = cnt - 1;
        need = rest * 3 + 2;
        if (I32(m + CM_TOP) != 0)
            need = rest * 3 + 4;
        if (cnt < I32(m + CM_COUNT) - I32(m + CM_TOP))
            need += 2;
    } while ((int32_t)((uint32_t)U16(m + CM_R_BOTTOM) - (uint32_t)U16(m + CM_R_TOP)) < need);
    return cnt;
}

/* 0x800E55CC  Input of the choice menu: returns 0x10 / 0x20 = next / previous option (joystick right / left), 2 = selection
 * moved (up / down, or P2 START stepping through), 4.. = other, 0 = nothing; TEST/START with P1 = 0x10 for TEST. */
uint32_t StChoiceInput(gaddr m)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t count = I32(m + CM_COUNT), sel;
    uint32_t sw = SwitchBits(0xF0F), r;

    if ((U32(G_ST_SWCFG) & 0x101) == 0 && (SwitchBits(0x600000) & 0x600000) != 0) {
        sel = I32(m + CM_SEL);
        I32(m + CM_SEL) = sel + 1;
        r = 2;
        if (count <= sel + 1) {
            I32(m + CM_TOP) = 0;
            I32(m + CM_SEL) = 0;
        }
    } else {
        if ((U32(G_ST_SWCFG) & 0x404) == 0 && (SwitchBits(0x140000) & 0x140000) != 0)
            return 0x10;
        if ((sw & 0xF0F) == 0) {
            r = 0;
        } else {
            if ((sw & 0x101) == 0 || (sel = I32(m + CM_SEL) - 1, I32(m + CM_SEL) < 1)) {
                if ((sw & 0x202) == 0 || count - 1 <= I32(m + CM_SEL)) {
                    if ((sw & 0x404) != 0)
                        return 0x20;
                    if ((sw & 0x808) == 0)
                        return 2;
                    return 0x10;
                }
                I32(m + CM_SEL) += 1;
            } else {
                I32(m + CM_SEL) = sel;
                if (sel < I32(m + CM_TOP))
                    I32(m + CM_TOP) = sel;
            }
            r = 2;
        }
    }
    return r;
}

/* 0x800E5704  The default input routine of the choice menu (StChoiceInput). */
gaddr StChoiceInputFn(void) { return 0x800E55CCu; }

/* 0x800E5178  Draws the choice menu in its rectangle, from the first shown group: per group the label line and the current option
 * line (3 lines per group), "MORE ABOVE" / "MORE BELOW" marks; mode 2/3 = draw / erase (3 = alternate plane), 4/5 = only the
 * selected group's option line; bit 0 = alternate plane.  Returns the next free line. */
uint32_t StChoiceDraw(gaddr m, uint32_t mode)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x50);
    int32_t count = I32(m + CM_COUNT), i, j, lim;
    uint32_t left = U16(m + CM_R_LEFT), top = U16(m + CM_R_TOP), bottom = U16(m + CM_R_BOTTOM), y = top, attr, k, u;
    int32_t x2 = (int32_t)left + 2;
    gaddr pb, p;
    uint8_t b, c;

    if (I32(m + CM_TOP) != 0) {
        if ((mode & 0xFFFFFFFEu) != 4) {
            if ((mode & 1) != 0) {
                TextAtAlt((int32_t)left + 3, (int32_t)y, S_MORE_ABOVE, 0);
                y = top + 2;
                goto after_above;
            }
            TextAt((int32_t)left + 3, (int32_t)y, S_MORE_ABOVE, 0);
        }
        y = top + 2;
    }
after_above:
    i = I32(m + CM_TOP);
    if (i < count) {
        do {
            attr = 0;
            if ((int32_t)bottom < (int32_t)(y + 3) && (count - 1 < i || (int32_t)bottom < (int32_t)(y + 2)))
                break;
            if ((mode & 0xFFFFFFFEu) != 4 || i == I32(m + CM_SEL)) {
                pb = U32(m + CM_ITEMS + 4 * (uint32_t)i);
                b = U8(pb);
                p = pb + 1;
                if (U8(p) == 0x3F)
                    p = pb + 2;
                j = 0;
                lim = (int32_t)((uint32_t)U16(m + CM_R_RIGHT) - left);
                if (0 < lim) {
                    for (;;) {
                        c = U8(p + (uint32_t)j);
                        U8(buf + (uint32_t)j) = c;
                        if (c == 0)
                            break;
                        j += 1;
                        if (!(j < lim))
                            break;
                    }
                }
                U8(buf + (uint32_t)j) = 0;
                if (i == I32(m + CM_SEL))
                    attr = 0x9800;
                if ((mode & 1) == 0)
                    TextAt((int16_t)U16(m + CM_R_LEFT), (int32_t)y, buf, attr);
                else
                    TextAtAlt((int16_t)U16(m + CM_R_LEFT), (int32_t)y, buf, attr);
                p += (uint32_t)j;
                u = ((1u << (b & 7)) - 1u) & ((uint32_t)I32(m + CM_VALUE) >> ((int32_t)(uint32_t)b >> 3));
                c = U8(p);
                while (p += 1, c != 0)
                    c = U8(p);
                k = 0;
                if (u != 0) {
                    do {
                        do {
                            c = U8(p);
                            p += 1;
                        } while (c != 0);
                        k += 1;
                    } while (k < u);
                }
                if (U8(p) == 0x2A) {
                    p += 1;
                    attr = 0x800;
                    if (I32(m + CM_SEL) == i)
                        attr = 0x8800;
                }
                j = 0;
                lim = (int32_t)((uint32_t)U16(m + CM_R_RIGHT) - (uint32_t)x2);
                if (0 < lim) {
                    for (;;) {
                        c = U8(p + (uint32_t)j);
                        U8(buf + (uint32_t)j) = c;
                        if (c == 0)
                            break;
                        j += 1;
                        if (!(j < lim))
                            break;
                    }
                }
                U8(buf + (uint32_t)j) = 0;
                if ((mode & 1) == 0)
                    TextAt(x2, (int32_t)y + 1, buf, attr);
                else
                    TextAtAlt(x2, (int32_t)y + 1, buf, attr);
            }
            y += 3;
            i += 1;
        } while (i < count);
    }
    if (i < I32(m + CM_COUNT) && (mode & 0xFFFFFFFEu) != 4) {
        if ((mode & 1) == 0)
            TextAt((int32_t)U16(m + CM_R_LEFT) + 3, (int32_t)y, S_MORE_BELOW, 0);
        else
            TextAtAlt((int32_t)U16(m + CM_R_LEFT) + 3, (int32_t)y, S_MORE_BELOW, 0);
    }
    return y;
}

/* 0x800E4F80  The error screen of a choice menu: the text of error `code` (1..5, else the unknown-problem text) on `line`, then "Press
 * P2 START ... to return" until the exit button or 4 seconds. */
void StChoiceError(int32_t line, uint32_t code)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t idx = 0;
    int32_t n;

    if (code < 6)
        idx = code;
    SwitchBits(0x600000);
    n = 200;
    TextAt(-1, line, U32(T_CHOICE_ERRORS + 4 * idx), 0x9000);
    StPrompt(line + 2, S_TO_RETURN_TO_MENU, S_PRESS_P2, 0x9000);
    do {
        if ((SwitchBits(0x600000) & 0x600000) != 0)
            return;
        TimeDelay(1);
        n -= 1;
    } while (0 < n);
}

/* 0x800E4F30  Draws a choice menu once: parses `spec`, sets the value, draws it (mode 2 = draw, 3 when `mode` is non-zero). */
void StChoiceShow(gaddr spec, uint32_t value, int32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr m = gdl_guest_alloca(CM_SIZE);
    uint32_t m2 = 3;

    if (mode == 0)
        m2 = 2;
    if (0 < StChoiceParse(spec, m)) {
        U32(m + CM_VALUE) = value;
        StChoiceDraw(m, m2);
    }
}

/* 0x800E5B28  The prompt lines of a choice menu: the title (or the current line), SAVE / RESTORE, and the joystick help.  Returns
 * the next free line. */
int32_t StChoicePrompt(gaddr item)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t cfg, two, r;
    gaddr text;

    if (item == 0)
        r = (uint32_t)StLineGet();
    else
        r = StMenuTitle(item, 0x9000, 0x8800, 4);
    cfg = U32(G_ST_SWCFG);
    two = cfg & 0x101;
    text = S_PRESS_P2;
    if (two == 0)
        text = S_HOLD_P2;
    r = (uint32_t)StPrompt((int32_t)r, S_TO_SAVE, text, 0x8800);
    if (two == 0 || (cfg & 0x404) == 0) {
        gaddr t2, t3;

        r = (uint32_t)StPrompt((int32_t)r, S_TO_RESTORE, S_PRESS_AND_HOLD_P1, 0x8800);
        r = (uint32_t)StPrompt((int32_t)r, S_TO_CHANGE_VALUE, S_PRESS_P1, 0x8800);
        if ((U32(G_ST_SWCFG) & 0x101) != 0) {
            t2 = S_TO_SELECT_OPTION;
            goto last;
        }
        t2 = S_OR_TO_SELECT;
        t3 = S_PRESS_P2;
        r = (uint32_t)StPrompt((int32_t)r, t2, t3, 0x8800);
        t2 = S_TO_CHANGE_SETTINGS;
last:
        r = (uint32_t)StPrompt((int32_t)r, t2, S_USE_JOYSTICK, 0x8800);
        return (int32_t)r;
    }
    r = (uint32_t)StPrompt((int32_t)r, S_TO_RESTORE, S_PRESS_P1, 0x8800);
    r = (uint32_t)StPrompt((int32_t)r, S_TO_CHANGE_SETTINGS, S_USE_JOYSTICK, 0x8800);
    return (int32_t)r;
}

/* 0x800E5710  The choice menu: shows the groups of `spec` between lines `top` and `bottom` and lets the operator change the value (a
 * bit field): `input` (default StChoiceInput) decodes the buttons.  Returns the new value, or the old one when cancelled. */
uint32_t StChoiceMenu(gaddr spec, uint32_t value, int32_t top, int32_t bottom, gaddr input)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr prev = gdl_guest_alloca(CM_SIZE), cur = gdl_guest_alloca(CM_SIZE);
    int32_t wait_a = 0x28, wait_b = 0x28, parsed = 0, i;
    uint32_t act = 0, two_p, two_p2, sw, u;

    if (!(5 < bottom - top))
        return value;
    for (i = 0; i < (int32_t)CM_SIZE; i += 4) {
        U32(prev + (uint32_t)i) = 0;
        U32(cur + (uint32_t)i) = 0;
    }
    U16(prev + CM_R_TOP) = (uint16_t)top;
    U16(prev + CM_R_BOTTOM) = (uint16_t)bottom;
    U16(prev + CM_R_LEFT) = 4;
    U16(prev + CM_R_RIGHT) = (uint16_t)(I32(G_TEXT_COLS) - 2);
    I32(cur + CM_TOP) = 0;
    I32(cur + CM_SEL) = 0;
    U32(cur + 0x14) = 0;
    U32(cur + CM_VALUE) = value;
    U32(cur + CM_ORIG) = value;
    U16(cur + CM_R_TOP) = U16(prev + CM_R_TOP);
    U16(cur + CM_R_BOTTOM) = U16(prev + CM_R_BOTTOM);
    U16(cur + CM_R_LEFT) = 4;
    U16(cur + CM_R_RIGHT) = U16(prev + CM_R_RIGHT);
    if (input == 0)
        input = StChoiceInputFn();
    two_p = U32(G_ST_SWCFG) & 0x101;
    two_p2 = U32(G_ST_SWCFG) & 0x404;
    for (;;) {
        if (parsed == 0) {
            parsed = StChoiceParse(spec, cur);
            act = 2;
            if (parsed < 0) {
                TextDecAt(-1, 2, (uint32_t)-parsed, 10, 3, 0x9000);
                StChoiceError(top, (uint32_t)-parsed);
                return U32(cur + CM_ORIG);
            }
        }
        if (input != 0 && act == 0) {
            gdl_guest_regs r = { { cur, 0, 0, 0 } };

            gdl_guest_call(input, &r);
            act = r.v0;
            value = U32(cur + CM_VALUE);
        }
        while (act == 0x10 || act == 0x20) {
            gaddr pb = U32(cur + CM_ITEMS + 4 * (uint32_t)I32(cur + CM_SEL)), p;
            uint32_t pos = (uint32_t)(U8(pb) >> 3), mask = (1u << (U8(pb) & 7)) - 1, k = (value >> pos) & mask;

            if (act == 0x20)
                k = k - 1;
            else
                k = k + 1;
            k &= mask;
            U32(cur + CM_VALUE) = (value & ~(mask << pos)) | (k << pos);
            p = pb + 1;
            if (U8(p) != 0) {
                for (p = pb + 2; U8(p) != 0; p++)
                    ;
            }
            if (k != 0) {
                p += 1;
                for (;;) {
                    for (; U8(p) != 0; p++)
                        ;
                    k -= 1;
                    if (k == 0)
                        break;
                    p += 1;
                }
            }
            value = U32(cur + CM_VALUE);
            if (U8(p + 1) != 0)
                act = 4;
        }
        sw = SwitchBits(0x740000);
        if (two_p == 0 || (sw & 0x600000) == 0) {
            u = SwitchBits(0);
            wait_a -= 1;
            if ((u & 0x600000) == 0)
                wait_a = 0x28;
            else if (wait_a < 1)
                act = 8;
        } else {
            act = 8;
        }
        if ((sw & 0x140000) != 0 && two_p2 != 0) {
            act = 2;
            U32(cur + CM_VALUE) = U32(cur + CM_ORIG);
            value = U32(cur + CM_ORIG);
        }
        u = SwitchBits(0);
        wait_b -= 1;
        if ((u & 0x140000) == 0) {
            wait_b = 0x28;
        } else if (wait_b < 1) {
            act = 2;
            U32(cur + CM_VALUE) = U32(cur + CM_ORIG);
            value = U32(cur + CM_ORIG);
        }
        if ((act & 8) != 0)
            break;
        if (act != 0 || I32(cur + CM_TOP) != I32(prev + CM_TOP)) {
            if (0 < I32(prev + CM_COUNT)) {
                StChoiceScroll(prev);
                StChoiceDraw(prev, 3);
            }
            StChoiceScroll(cur);
            StChoiceDraw(cur, 2);
            for (i = 0; i < 0x2A; i++)
                U32(prev + 4 * (uint32_t)i) = U32(cur + 4 * (uint32_t)i);
            act = 0;
        }
        if (U32(cur + CM_VALUE) != U32(prev + CM_VALUE)) {
            StChoiceDraw(prev, 5);
            StChoiceDraw(cur, 4);
            U32(prev + CM_VALUE) = U32(cur + CM_VALUE);
        }
        FrameWait();
    }
    return U32(cur + CM_VALUE);
}

/* 0x800E5C58  The choice menu with the default prompts and input. */
void StChoiceMenuDefault(gaddr spec, uint32_t value)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t line = StChoicePrompt(0);

    StChoiceMenu(spec, value, 3, line - 1, 0);
}

/* ---- DIP switch display ---- */

/* 0x800E5DBC  Draws a 3 by 3 block of cells at (x, y) for the pad buttons: which cell is lit follows `buttons` (a bit pattern shifted
 * by the direction), cells seen lit stay marked in the 16-bit state word at `state`; with bit 29 of the second switch word the hex
 * `value` is shown next to the middle row. */
void StDipRow(int32_t x, int32_t y, uint32_t buttons, gaddr state, uint32_t value)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t sw2 = Switch2Bits(0), bit = 1, seen = U16(state), cell = 0x10, attr;
    int32_t row, col;

    if ((buttons & 0x30) == 0) {
        if ((buttons & 0xC0) != 0)
            cell = 0x20;
    } else {
        cell = 8;
    }
    if ((buttons & 3) == 0) {
        if ((buttons & 0xC) != 0)
            cell = cell << 3;
    } else {
        cell = (uint32_t)((int32_t)cell >> 3);
    }
    for (row = 0; row < 3; row++) {
        col = 0;
        do {
            attr = 0x9000;
            if ((cell & 1) == 0) {
                attr = 0x1800;
                if ((seen & bit) != 0)
                    attr = 0x800;
            } else {
                seen |= bit;
            }
            TextChar(col + x - 1, row + y - 1, 0x11E, attr);
            cell = (uint32_t)((int32_t)cell >> 1);
            col += 1;
            bit = bit << 1;
        } while (col < 3);
        if ((sw2 & 0x20000000) != 0 && row == 1)
            TextHexAt(col + x, y, value, 2, 0, 0x1C00);
    }
    U16(state) = (uint16_t)seen;
}

/* 0x800E5F2C  Draws a table of labels {text, mask, x(byte), y(byte), seen flag(byte)}, 12 bytes each, up to a record without mask:
 * lit (white) when the mask is in `sel`, which also sets the record's seen flag, else dim, or green once seen. */
void StDipLabels(gaddr table, uint32_t sel, int32_t x)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr rec = table;
    uint32_t attr;

    if (U32(rec + 4) != 0) {
        do {
            attr = 0x9000;
            if ((sel & U32(rec + 4)) == 0) {
                attr = 0x1800;
                if (U8(rec + 10) != 0)
                    attr = 0x800;
            } else {
                U8(rec + 10) = 1;
            }
            TextAt((int32_t)U8(rec + 8) + x, (int32_t)U8(rec + 9), U32(rec), attr);
            rec += 12;
        } while (U32(rec + 4) != 0);
    }
}

/* 0x800E71FC  The DIP switch test: the two banks U13 / U12 (8 switches each) as ON / OFF with the meaning of every switch from
 * the table, until an exit button.  Switches 1+2 of U13 and 1+2 of U12 are two-bit fields with a text per value. */
int32_t StDipSwitchTest(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t i, y, y0, k, row;
    uint32_t sw2, mask, v, text, idx;
    gaddr rec, prevmask;

    StPressP2(0x8800);
    y0 = (I32(G_TEXT_ROWS) - 0x1B) / 2;
    TextAt(6, y0, S_U13, 0x1C00);
    TextAt(6, y0 + 1, S_DASHES, 0x1C00);
    y = y0 + 2;
    i = 0;
    do {
        i += 1;
        TextDecAt(7, y, (uint32_t)i, 1, 1, 0);
        y += 1;
    } while (i < 8);
    TextAt(6, y + 3, S_U12, 0x1C00);
    TextAt(6, y + 4, S_DASHES, 0x1C00);
    i = 0;
    y += 5;
    do {
        i += 1;
        TextDecAt(7, y, (uint32_t)i, 1, 1, 0);
        y += 1;
    } while (i < 8);
    while ((SwitchBits(0x600000) & 0x600000) == 0) {
        sw2 = Switch2Bits(0);
        k = 0;
        rec = T_DIP_TABLE;
        row = (I32(G_TEXT_ROWS) - 0x1B) / 2 + 2;
        do {
            if (k == 8)
                row += 5;
            mask = U32(rec);
            text = (sw2 & mask) == 0 ? S_DIP_OFF : S_DIP_ON;
            TextAt(10, row, text, 0x1C00);
            if (k != 0 && k != 8) {
                if (k == 1 || k == 9) {
                    prevmask = rec - 12;
                    mask = U32(prevmask) | U32(rec);
                    v = sw2 & mask;
                    for (; (mask & 1) == 0; mask >>= 1)
                        v >>= 1;
                    if (k == 1)
                        text = U32(T_DIP_RUN_TEXTS + 4 * v);
                    else
                        text = U32(T_DIP_RES_TEXTS + 4 * v);
                } else if ((sw2 & mask) == 0) {
                    text = U32(rec + 4);
                } else {
                    text = U32(rec + 8);
                }
                TextClear(0xD, row, I32(G_TEXT_COLS) - 0xF);
                TextAt(0xD, row, S_DIP_SEP, 0);
                TextCont(text, 0);
            }
            rec += 12;
            k += 1;
            row += 1;
        } while ((uint32_t)k < 0x10);
        TimeDelay(0);
    }
    (void)idx;
    SwitchBits(0xFFFFFFFFu);
    Switch2Bits(0xFFFFFFFFu);
    return 0;
}

/* 0x800E750C  Debounces a switch word: `state` {previous raw word, stable word, output, ..., +0x10 the autorepeat bit, +0x14 count,
 * +0x16 reload, +0x18 repeat reload}: a bit changes in the stable word only when seen on two reads; the autorepeat bit repeats.
 * Returns the stable word. */
uint32_t StSwitchDebounce(gaddr state, uint32_t now)
{
    uint32_t old = U32(state), mask, stable, edge, out;
    int16_t cnt;

    U32(state) = now;
    mask = U32(state + 0x10);
    edge = (old ^ now) & U32(state + 4);
    stable = edge | (now & ~(old ^ now));
    out = (U32(state + 8) ^ U32(state + 0xC)) & stable;
    U32(state + 4) = stable;
    if ((edge & mask) == 0 && (stable & mask) != 0) {
        cnt = (int16_t)((int16_t)U16(state + 0x14) - 1);
        U16(state + 0x14) = (uint16_t)cnt;
        if (cnt == 0) {
            out = out & ~mask;
            U16(state + 0x14) = U16(state + 0x18);
        }
    } else {
        U16(state + 0x14) = U16(state + 0x16);
    }
    U32(state + 8) = U32(state + 0xC) ^ out;
    return U32(state + 4);
}

/* ---- the switch scan (0x800E75A8 .. 0x800E7CE0, the six per-port cases are the jump-table code 0x800E77BC..) ---- */

#define SW_RECORDS 0x80258120u /* G_SWITCH_RAW: 7 debounce records of 0x1C bytes ({raw, stable, output, invert, repeat mask, counts}) */
#define SW_RECORD_SIZE 0x1Cu

/* The joystick decode tables at 0x8014CE24 (low nibble: right/left/... into bits 0..3) and 0x8014CE14 (high nibble into
 * bits 4..7) of the two-nibble joystick format. */
static const uint8_t sw_joy_low[16] = { 0x00, 0x04, 0x00, 0x08, 0x00, 0x00, 0x00, 0x0C,
                                        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x03 };
static const uint8_t sw_joy_high[16] = { 0x00, 0x10, 0x00, 0x20, 0x00, 0x00, 0x00, 0x30,
                                         0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x80, 0xC0 };

/* the four direction pairs of a decoded port word, one bit each (for the summary word of the coin / service record) */
static uint32_t sw_dirs(uint32_t w)
{
    uint32_t d = 0;

    if (w & 0x02u)
        d |= 1;
    if (w & 0x08u)
        d |= 2;
    if (w & 0x20u)
        d |= 4;
    if (w & 0x80u)
        d |= 8;
    return d;
}

/* the 2-player format: four direction bits of one byte of an IOASIC word (at bit `s`) and the start button */
static uint32_t sw_bit_dirs(uint32_t w, int s, uint32_t start)
{
    uint32_t d = (w & (4u << s)) ? 0x30u : 0;

    if (w & (8u << s))
        d |= 0xC0;
    if (w & (1u << s))
        d |= 0x03;
    if (w & (2u << s))
        d |= 0x0C;
    if (start)
        d |= 0x100;
    return d;
}

/* its three buttons from the IOASIC byte (board bit 28) */
static uint32_t sw_io_buttons(uint32_t w, int s)
{
    uint32_t d = 0;

    if (w & (0x20u << s))
        d |= 0x200;
    if (w & (0x10u << s))
        d |= 0x400;
    if (w & (0x40u << s))
        d |= 0x800;
    return d;
}

/* or from a panel word: the even port uses bits 4, 5 and 11, the odd port bits 12, 13 and 14 */
static uint32_t sw_panel_buttons_even(uint32_t p)
{
    uint32_t d = 0;

    if (p & 0x10u)
        d |= 0x200;
    if (p & 0x20u)
        d |= 0x400;
    return d | (p & 0x800u);
}

static uint32_t sw_panel_buttons_odd(uint32_t p)
{
    uint32_t d = 0;

    if (p & 0x1000u)
        d |= 0x200;
    if (p & 0x2000u)
        d |= 0x400;
    if (p & 0x4000u)
        d |= 0x800;
    return d;
}

/* 0x800E75A8  Reads the cabinet switches (IOASIC 0xA4A00008..E as two words, the four player panels at 0xA4205001..7), decodes
 * them into one port word per player record (directions, three buttons at 0x100/0x200/0x400(/0x800)) and debounces the six
 * records 0..5 of G_SWITCH_RAW through StSwitchDebounce.  Bit 29 of the second word selects the board layout: clear = the
 * 4-player two-nibble joystick format (only the upper halves are active low), set = the 2-player bit-per-direction format
 * (all bits active low; bit 28 = the buttons come from the IOASIC word instead of the panels).  Bit 27 inverts the panel
 * bits.  Returns 0. */
int32_t StSwitchScan(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t lo = gdl_hw_read16(0xA4A0000Cu);
    uint32_t hi = gdl_hw_read16(0xA4A0000Au);
    uint32_t lo2 = gdl_hw_read16(0xA4A0000Eu);
    uint32_t hi2 = gdl_hw_read16(0xA4A00008u);
    uint32_t a = lo | (hi << 16), b = lo2 | (hi2 << 16), pa, pb;
    int panel_inverted = (b & 0x08000000u) != 0;
    int joy_nibbles = ((b >> 29) & 1u) == 0;
    int io_buttons = (b >> 28) & 1u;
    gaddr rec = SW_RECORDS;
    int i;

    if (joy_nibbles) {
        a ^= 0xFFFF0000u;
        b ^= 0xFFFF0000u;
    } else {
        a = ~a;
        b = ~b;
    }
    pa = gdl_hw_read8(0xA4205001u) & 0x70u;           /* panel 1: three buttons at bits 4..6 */
    pa |= (~(uint32_t)gdl_hw_read8(0xA4205003u) & 0x7Cu) << 8; /* and five active-low bits at 10..14 */
    pb = gdl_hw_read8(0xA4205005u) & 0x70u;
    pb |= (~(uint32_t)gdl_hw_read8(0xA4205007u) & 0x7Cu) << 8;
    if (panel_inverted) {
        pa ^= 0x7C70u;
        pb ^= 0x7C70u;
    }

    if (joy_nibbles) {
        uint32_t sum_a = 0, sum_b = 0;

        for (i = 0; i < 6; i++, rec += SW_RECORD_SIZE) {
            uint32_t w;

            switch (i) {
            case 0:
                w = sw_joy_low[a & 0xF] | sw_joy_high[(a >> 4) & 0xF];
                if (a & 0x40000u)
                    w |= 0x100;
                if (pa & 0x10u)
                    w |= 0x200;
                if (pa & 0x20u)
                    w |= 0x400;
                w |= pa & 0x800u;
                w |= a << 24;
                sum_a |= sw_dirs(w) | ((w & 0x1E00u) >> 5);
                if (a & 0x80000u)
                    w |= 0x400000;
                if (a & 0x20000000u)
                    w |= 0x800000;
                break;
            case 1:
                w = sw_joy_low[(a >> 8) & 0xF] | sw_joy_high[(a >> 12) & 0xF];
                if (a & 0x200000u)
                    w |= 0x100;
                if (pa & 0x1000u)
                    w |= 0x200;
                if (pa & 0x2000u)
                    w |= 0x400;
                if (pa & 0x4000u)
                    w |= 0x800;
                w |= (a & 0xFF00u) << 16;
                sum_a |= sw_dirs(w) | ((w & 0x1E00u) << 3);
                break;
            case 2:
                w = sw_joy_low[b & 0xF] | sw_joy_high[(b >> 4) & 0xF];
                if (a & 0x2000000u)
                    w |= 0x100;
                if (pb & 0x10u)
                    w |= 0x200;
                if (pb & 0x20u)
                    w |= 0x400;
                w |= pb & 0x800u;
                w |= b << 24;
                sum_b |= sw_dirs(w) | ((w & 0x1E00u) >> 5);
                break;
            case 3:
                w = sw_joy_low[(b >> 8) & 0xF] | sw_joy_high[(b >> 12) & 0xF];
                if (a & 0x4000000u)
                    w |= 0x100;
                if (pb & 0x1000u)
                    w |= 0x200;
                if (pb & 0x2000u)
                    w |= 0x400;
                if (pb & 0x4000u)
                    w |= 0x800;
                w |= (b & 0xFF00u) << 16;
                sum_b |= sw_dirs(w) | ((w & 0x1E00u) << 3);
                break;
            case 4:
                w = (b & 0xFFFF0000u) | sum_b;
                break;
            default:
                w = (a & 0xFFFF0000u) | sum_a;
                break;
            }
            StSwitchDebounce(rec, w);
        }
    } else {
        for (i = 0; i < 6; i++, rec += SW_RECORD_SIZE) {
            uint32_t w;

            switch (i) {
            case 0:
                w = sw_bit_dirs(a, 0, a & 0x40000u);
                if (io_buttons)
                    w |= sw_io_buttons(a, 0);
                else
                    w |= sw_panel_buttons_even(pa);
                break;
            case 1:
                w = sw_bit_dirs(a, 8, a & 0x200000u);
                if (io_buttons)
                    w |= sw_io_buttons(a, 8);
                else
                    w |= sw_panel_buttons_odd(pa);
                break;
            case 2:
                w = sw_bit_dirs(b, 0, a & 0x2000000u);
                if (io_buttons)
                    w |= sw_io_buttons(b, 0);
                else
                    w |= sw_panel_buttons_even(pb);
                break;
            case 3:
                w = sw_bit_dirs(b, 8, a & 0x4000000u);
                if (io_buttons)
                    w |= sw_io_buttons(b, 8);
                else
                    w |= sw_panel_buttons_odd(pb);
                break;
            case 4:
                w = b;
                break;
            default:
                w = a;
                break;
            }
            StSwitchDebounce(rec, w);
        }
    }
    return 0;
}
