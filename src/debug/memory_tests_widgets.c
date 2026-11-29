/* Memory tests (module memory_tests): the option menu widget, a column of editable values. */
#include "debug/memory_tests_priv.h"

/* 0x800E45A8  Draws one option record: the label and the value (decimal, hexadecimal, BCD or a name from the record's name text,
 * a sign for flag 0x4000), with the digit under the editing cursor highlighted.  A record with a draw routine (+0x20) calls it. */
void StOptionDraw(gaddr item, int32_t idx, gaddr ctx)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x50);
    gaddr s3 = buf;
    uint32_t flags, s2, digits, names;
    int32_t limit = 0x4F, value, w1, w2, cursor;
    uint32_t chg;

    if (U32(item + OPT_DRAW) != 0) {
        gdl_guest_regs r = { { item, (uint32_t)idx, ctx, 0 } };

        gdl_guest_call(U32(item + OPT_DRAW), &r);
        return;
    }
    U8(buf + 0x4F) = 0;
    flags = U16(item + OPT_FLAGS);
    names = U32(item + OPT_NAMES);
    s2 = flags & 0xFF80u;
    digits = flags - s2;
    if ((int32_t)digits > 0x4F)
        digits = 0x4F;
    if (names != 0) {
        s2 &= 0x1F80u;
        digits = 0;
    }
    value = I32(item + OPT_VALUE);
    if ((s2 & 0x4000) != 0) {
        int32_t c = 0x20;

        if (value < 0) {
            value = -value;
            c = 0x2D;
        }
        U8(buf) = (uint8_t)c;
        s3 = buf + 1;
        U8(s3) = 0;
        limit -= 1;
    }
    if (names != 0) {
        int32_t len = (int32_t)gdl_strlen(GPTR(char, names));

        if (!(limit < len))
            limit = len;
        gdl_strncpy(GPTR(char, s3), GPTR(char, names), (uint32_t)limit);
        U8(s3 + (uint32_t)limit) = 0;
    } else if ((s2 & 0xA000) != 0) {
        gdl_call_i4(FN_HEXSTR, (uint32_t)value, s3, digits, 0);
    } else {
        gdl_call_i4(FN_DECSTR, (uint32_t)value, s3, digits, 0);
    }
    w1 = TextWidth(U32(item + OPT_LABEL), 0);
    w2 = TextWidth(buf, 0);
    TextClear(S16(item + OPT_X), S16(item + OPT_Y), w1 + w2);
    if ((s2 & 0x800) != 0)
        return;
    TextAt(S16(item + OPT_X), S16(item + OPT_Y), U32(item + OPT_LABEL), 0);
    chg = (s2 >> 12) & 1;
    cursor = S16(item + OPT_CURSOR);
    if (cursor > 0) {
        if (names == 0) {
            TextCont(buf, chg ? 0x1000 : 0x8000);
            cursor = (int32_t)digits - cursor;
            U8(s3 + (uint32_t)cursor + 1) = 0;
            TextAt(S16(item + OPT_X) + w1 + cursor + (int32_t)(s3 - buf), S16(item + OPT_Y), s3 + (uint32_t)cursor, 0x9800);
            return;
        }
        TextCont(buf, chg ? 0x9000 : 0x9800);
        return;
    }
    TextCont(buf, chg ? 0x1000 : 0);
}

/* 0x800E47A8  The option menu: draws every record of `options` (10 words each, ended by a record without label), selects the first
 * one that is not hidden (0x1000-flagged first), and lets the buttons change values: joystick up/down (or P1/P2 stepping)
 * moves between records, left/right edit the digit under the cursor (cursor 1..digits; multiplier 10 or 16), TEST/START
 * confirms and calls `callback(record, index, ctx)`; a record's handler (+0x1C) may replace the button decoding.  Returns the
 * button bits that left the menu (0x600000: exit, 0x140000: TEST). */
uint64_t StOptionMenu(gaddr opts, gaddr callback, gaddr ctx)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t first_changed = -1, first = -1, k, raw, prev_idx;
    gaddr cur, r;
    uint32_t value, orig, mult, flags, flags_hi, btn, radix, u6, u7, u5, sw;
    int32_t digits, dirn;

    if (opts != 0) {
        r = opts;
        do {
            uint32_t f;

            if (U32(r) == 0)
                break;
            f = U16(r + OPT_FLAGS);
            U16(r + OPT_CURSOR) = 0;
            if ((f & 0x900) == 0) {
                if (first < 0)
                    first = opt_idx(opts, r);
                if (first_changed < 0 && (f & 0x1000) != 0)
                    first_changed = opt_idx(opts, r);
            }
            StOptionDraw(r, opt_idx(opts, r), ctx);
            r += OPT_STRIDE;
        } while (r != 0);
    }
    k = 0;
    if (-1 < first)
        k = first;
    if (-1 < first_changed)
        k = first_changed;
    cur = opts + (uint32_t)k * OPT_STRIDE;
    mult = 1;
    value = U32(cur + 4);
    flags = U16(cur + OPT_FLAGS);
    U16(cur + OPT_CURSOR) = 1;
    radix = 10;
    flags_hi = flags & 0xFF80u;
    digits = (int32_t)(flags - flags_hi);
    if ((flags & 0x8000) != 0)
        radix = 0x10;
    StOptionDraw(cur, opt_idx(opts, cur), ctx);
    orig = value;
    for (;;) {
        do {
            FrameWait();
            sw = SwitchBits(0x740F0Fu);
            btn = sw & 0x740F0Fu;
            if ((sw & 0x600000) != 0)
                return 0x600000;
        } while (btn == 0);
        if (U32(cur + OPT_HANDLER) != 0) {
            gdl_guest_regs hr = { { btn, cur, 0, 0 } };

            gdl_guest_call(U32(cur + OPT_HANDLER), &hr);
            btn = hr.v0;
            flags = U16(cur + OPT_FLAGS);
            flags_hi = flags & 0xFFFFFF80u;
            digits = (int32_t)(flags - flags_hi);
        }
        dirn = -1;
        if ((btn & 0x404) == 0)
            dirn = 0;
        if ((btn & 0x808) != 0)
            dirn = 1;
        if (U32(cur + OPT_HANDLER) == 0) {
            if ((flags_hi & 0x2000) == 0) {
                if ((btn & 0x101) != 0)
                    value += mult;
                if ((btn & 0x202) != 0)
                    value -= mult;
            } else {
                u6 = 0;
                if ((btn & 0x101) != 0)
                    u6 = mult;
                if ((btn & 0x202) != 0)
                    u6 = 0x9999999Au - mult;
                if (u6 != 0) {
                    u7 = value + u6 + 0x66666666u;
                    u5 = ((u7 ^ value ^ u6) & 0x11111111u) >> 4;
                    if (u7 < (value | u6 | 0x66666666u))
                        u5 |= 0x10000000u;
                    value = value + u6 + u5 * 6;
                }
            }
        }
        if (dirn < 0) {
            raw = (int32_t)(opts - cur);
            if ((int16_t)U16(cur + OPT_CURSOR) < digits) {
                U16(cur + OPT_CURSOR) = (uint16_t)(U16(cur + OPT_CURSOR) + 1);
                mult *= radix;
            } else {
                U16(cur + OPT_CURSOR) = 0;
                U32(cur + 4) = value;
                if (value != orig || U32(cur + OPT_HANDLER) != 0) {
                    U16(cur + OPT_FLAGS) &= 0xEFFFu;
                    {
                        gdl_guest_regs cr = { { cur, (uint32_t)opt_idx(opts, cur), ctx, 0 } };

                        gdl_guest_call(callback, &cr);
                    }
                    for (r = opts; r != 0 && U32(r) != 0; r += OPT_STRIDE)
                        StOptionDraw(r, opt_idx(opts, r), ctx);
                }
                prev_idx = opt_idx(opts, cur);
                StOptionDraw(cur, prev_idx, ctx);
                raw = (int32_t)((cur - OPT_STRIDE) - opts);
                cur -= OPT_STRIDE;
                while (raw = (int32_t)((uint32_t)raw * 0xCCCCCCCDu) >> 3, raw != prev_idx) {
                    if (raw < 0) {
                        raw = 0;
                        r = opts;
                        cur = opts;
                        if (U32(opts + OPT_STRIDE) != 0) {
                            gaddr nn;

                            do {
                                cur = r + OPT_STRIDE;
                                nn = r + 2 * OPT_STRIDE;
                                r = cur;
                            } while (U32(nn) != 0);
                            raw = (int32_t)(cur - opts);
                        }
                    } else {
                        if ((U16(cur + OPT_FLAGS) & 0x900) == 0)
                            break;
                        cur -= OPT_STRIDE;
                        raw = (int32_t)(cur - opts);
                    }
                }
                mult = 1;
                orig = U32(cur + 4);
                flags = U16(cur + OPT_FLAGS);
                raw = (int32_t)(cur - opts);
                U16(cur + OPT_CURSOR) = 1;
                flags_hi = flags & 0xFFFFFF80u;
                digits = (int32_t)(flags - flags_hi);
                radix = 10;
                if ((flags & 0x8000) != 0)
                    radix = 0x10;
                value = orig;
            }
            /* (when the cursor only moved, raw is minus the record's offset: the original passes that negative index) */
            StOptionDraw(cur, (int32_t)((uint32_t)raw * 0xCCCCCCCDu) >> 3, ctx);
        }
        if (0 < dirn) {
            if ((int16_t)U16(cur + OPT_CURSOR) < 2) {
                U16(cur + OPT_CURSOR) = 0;
                U32(cur + 4) = value;
                if (value != orig) {
                    U16(cur + OPT_FLAGS) &= 0xEFFFu;
                    {
                        gdl_guest_regs cr = { { cur, (uint32_t)opt_idx(opts, cur), ctx, 0 } };

                        gdl_guest_call(callback, &cr);
                    }
                    for (r = opts; r != 0 && U32(r) != 0; r += OPT_STRIDE)
                        StOptionDraw(r, opt_idx(opts, r), ctx);
                }
                prev_idx = opt_idx(opts, cur);
                StOptionDraw(cur, prev_idx, ctx);
                cur += OPT_STRIDE;
                while (opt_idx(opts, cur) != prev_idx) {
                    if (U32(cur) == 0) {
                        cur = opts;
                    } else {
                        if ((U16(cur + OPT_FLAGS) & 0x900) == 0)
                            break;
                        cur += OPT_STRIDE;
                    }
                }
                flags = U16(cur + OPT_FLAGS);
                flags_hi = flags & 0xFFFFFF80u;
                digits = (int32_t)(flags - flags_hi);
                if (U32(cur + OPT_HANDLER) == 0) {
                    if (U32(cur + OPT_NAMES) == 0) {
                        if ((flags & 0x8000) == 0) {
                            int32_t m;

                            if (10 < digits)
                                digits = 10;
                            mult = 1;
                            m = digits;
                            radix = 10;
                            U16(cur + OPT_CURSOR) = (uint16_t)digits;
                            while (m = m - 1, m != 0)
                                mult = mult * 10;
                        } else {
                            if (8 < digits)
                                digits = 8;
                            radix = 0x10;
                            mult = 1u << (((digits - 1) * 4) & 0x1F);
                            U16(cur + OPT_CURSOR) = (uint16_t)digits;
                        }
                    } else {
                        U16(cur + OPT_CURSOR) = 1;
                    }
                } else {
                    U16(cur + OPT_CURSOR) = (uint16_t)(flags - flags_hi);
                }
                raw = (int32_t)(cur - opts);
                value = U32(cur + 4);
                orig = value;
            } else {
                raw = (int32_t)(cur - opts);
                U16(cur + OPT_CURSOR) = (uint16_t)(U16(cur + OPT_CURSOR) - 1);
                mult = (uint32_t)((int32_t)mult / (int32_t)radix);
            }
            StOptionDraw(cur, (int32_t)((uint32_t)raw * 0xCCCCCCCDu) >> 3, ctx);
        }
        if (value != orig || (btn & 0x140000) != 0) {
            int32_t ci;

            U32(cur + 4) = value;
            U16(cur + OPT_FLAGS) &= 0xEFFFu;
            ci = opt_idx(opts, cur);
            {
                gdl_guest_regs cr = { { cur, (uint32_t)ci, ctx, 0 } };

                gdl_guest_call(callback, &cr);
            }
            for (r = opts; r != 0 && U32(r) != 0; r += OPT_STRIDE)
                StOptionDraw(r, ci, ctx);
            value = U32(cur + 4);
            StOptionDraw(cur, opt_idx(opts, cur), ctx);
            orig = value;
            if ((btn & 0x140000) != 0)
                return 0x140000;
        }
    }
}
