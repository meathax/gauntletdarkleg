/* Module "ioasic", part 3: the coin scan (0x800D1074 .. 0x800D15xx): the per-millisecond sampling of the coin inputs,
 * the debounce counters, the coin counters of the operator tables and the credit arithmetic.  The coin table
 * (IA_COIN_TABLE) has 8 bytes per input (seven inputs): +4 the bit of the input in the scan word (negative: none),
 * +5 the counter slot (0..3), +6 the shift of the pulse-count field in the pricing word (negative: one pulse),
 * +7 the operator table index of the multiplier. */
#include "input/ioasic_priv.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define IA_COIN_FLAGS 0x8020E218u   /* word: option bits (bit 0: one pulse per coin regardless of the pulse field) */
#define IA_COIN_ENABLED 0x8020E23Cu /* word: bit n set when input n counts */
#define IA_COIN_LAST 0x8020E238u    /* word: the last rejected input + 1 */
#define IA_COIN_COUNTS 0x8020E228u  /* bytes: how many pulses an input has delivered */

/* 0x800D1074  Takes the first pending counter slot (four halfwords at IA_COIN_SLOTS: pulse count in the low 12 bits, the
 * top nibble counts the time); when its time has run out (0x7000 reached) pulses the counter output (0xA4A00010). */
void ioasic_800d1074(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t v1 = -1, a1 = 0;
    uint32_t a0 = IA_COIN_SLOTS, sr, v;

    for (;;) {
        v = IA_U16(a0);
        if (v == 0) {
            a1++;
        } else {
            v = v - 0x1000;
            v1 = a1;
            if ((int32_t)v >= 0) {
                IA_U16(a0) = (uint16_t)v;
                if ((v & 0xF000) != 0x7000)
                    return;
                sr = irq_set(0x7F00);
                hw_write16(0xA4A00010u, 0x10);
                v = hw_read16(0xA4A00010u);
                hw_write16(0xA4A00010u, (uint16_t)(v & 0xFFFEu));
                irq_set(sr);
                return;
            }
            a1++;
        }
        if (a1 >= 4)
            break;
        a0 += 2;
    }
    if (v1 < 0)
        return;
    {
        uint32_t p = IA_COIN_SLOTS + (uint32_t)v1 * 2;

        IA_U16(p) = (uint16_t)(IA_U16(p) - 0x1001);
        sr = irq_set(0x7F00);
        hw_write16(0xA4A00010u, 0x10);
        v = hw_read16(0xA4A00010u);
        hw_write16(0xA4A00010u, (uint16_t)(v | 1));
        irq_set(sr);
    }
}

/* 0x800D1164  Counts one pulse in the slot of coin input n (at most 0xFFF pulses). */
void ioasic_800d1164(uint32_t n)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (n < 7) {
        int32_t slot = IA_I8(IA_COIN_TABLE + n * 8 + 5);

        if (slot >= 0 && (uint32_t)slot < 4) {
            uint32_t sr = irq_set(0x7F00);
            uint32_t p = IA_COIN_SLOTS + (uint32_t)slot * 2;
            uint32_t v = IA_U16(p);

            if ((v & 0xFFF) != 0xFFF)
                IA_U16(p) = (uint16_t)(v + 1);
            irq_set(sr);
        }
    }
}

/* 0x800D11E8  The scan, once per tick: reads the coin switches from 0xA4A0000A (three reads combined into one word),
 * debounces every input (a closed input counts up in IA_COIN_PRESS, an open one clears it and lets the hold counter
 * run down), and every 8th scan runs the counter output routine. */
void ioasic_800d11e8(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t r0, r1, r2;
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled()) {
        if (!gdl_native_ioasic_input(1u, &r0) ||
            !gdl_native_ioasic_input(1u, &r1) ||
            !gdl_native_ioasic_input(1u, &r2))
            return;
    } else {
#endif
        r0 = hw_read16(0xA4A0000Au);
        r1 = hw_read16(0xA4A0000Au);
        r2 = hw_read16(0xA4A0000Au);
#ifdef GDL_NATIVE_AUDIO_INPUT
    }
#endif
    uint32_t sw = (r0 & 0x43) | ((r1 & 0x8000) >> 8) | ((r2 & 0x180) >> 5);
    uint32_t n;

    for (n = 0; (n & 0xFFFF) < 7; n++) {
        int32_t bit = IA_I8(IA_COIN_TABLE + n * 8 + 4);
        uint32_t press = IA_COIN_PRESS + n, hold = IA_COIN_HOLD + n;
        uint32_t cnt, h;

        if (bit < 0)
            continue;
        if (((sw >> (bit & 31)) & 1) == 0) {
            IA_U8(press) = 0;
            if (IA_U8(hold) != 0)
                IA_U8(hold) = (uint8_t)(IA_U8(hold) - 1);
            continue;
        }
        cnt = IA_U8(press) + 1;
        IA_U8(press) = (uint8_t)cnt;
        h = IA_U8(hold);
        if (!(h < 0xC4)) {
            IA_U8(hold) = 0xC8;
            continue;
        }
        if (h != 0) {
            if ((cnt & 0xFF) < 8)
                continue;
            ioasic_800d1588(n);
        }
        IA_U8(hold) = 0xC8;
    }
    IA_U32(IA_COIN_SCANS) += 1;
    if ((IA_U32(IA_COIN_SCANS) & 7) == 0)
        ioasic_800d1074();
}

/* 0x800D1348  The counter value 0x1D of the operator tables. */
int32_t ioasic_800d1348(void)
{
    return (int32_t)gdl_call_i4(FN_EEPROM_READ, 0x1D, 0, 0, 0);
}

/* 0x800D1364  The coin total: the sum of the operator counters of the (up to six) distinct counter indices of the coin
 * table, each multiplied by its pulse-count field when the first counter word's bit 0 is set; -1 when the base value
 * (ioasic_800d1348) is -1. */
int32_t ioasic_800d1364(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t base = ioasic_800d1348();
    uint32_t sum = 0, seen = 0, i;
    uint32_t tbl = IA_COIN_TABLE;

    if (base == -1)
        return -1;
    for (i = 0; i < 6; i++, tbl += 8) {
        int32_t idx = IA_I8(tbl + 7);
        uint32_t m, v;

        if (idx < 0)
            continue;
        m = 1u << (idx & 31);
        if (seen & m)
            continue;
        v = gdl_call_i4(FN_EEPROM_READ, (uint32_t)idx, 0, 0, 0);
        seen |= m;
        if ((uint32_t)base & 1) {
            int32_t sh = IA_I8(tbl + 6);

            if (sh >= 0)
                v = v * ((((uint32_t)base >> (sh & 31)) & 0x3F) + 1);
        }
        sum += v;
    }
    return (int32_t)sum;
}

/* 0x800D143C  Splits the coin total into the full-credit part and the rest: *p0, *p1, *p2 (each may be 0) are cleared;
 * with the total t (ioasic_800d1364) and the unit u = operator value 5 (0 when -1): t < u gives -1; otherwise
 * *p2 = u, *p0 = (u when p2 is 0), *p1 = t - u.  Returns the sum of the values that were not stored. */
int32_t ioasic_800d143c(uint32_t p0, uint32_t p1, uint32_t p2)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t t, unit, ret, v1;

    if (p0 != 0)
        IA_U32(p0) = 0;
    if (p1 != 0)
        IA_U32(p1) = 0;
    if (p2 != 0)
        IA_U32(p2) = 0;
    t = ioasic_800d1364();
    if (t == -1)
        return -1;
    unit = (int32_t)gdl_call_i4(FN_EEPROM_READ, 5, 0, 0, 0);
    if (unit == -1)
        unit = 0;
    if ((uint32_t)t < (uint32_t)unit)
        return -1;
    t -= unit;
    v1 = 0;
    ret = 0;
    if (p2 != 0)
        IA_I32(p2) = unit;
    else
        v1 = unit;
    if (p0 != 0)
        IA_I32(p0) = v1;
    else
        ret += v1;
    if (p1 != 0)
        IA_I32(p1) = t;
    else
        ret += t;
    return ret;
}

/* 0x800D1504  Writes 0 to the operator counters 0..5. */
void ioasic_800d1504(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t i = 0;

    do {
        gdl_call_i4(FN_EEPROM_WRITE, (uint32_t)i, 0, 0, 0);
        i++;
    } while (i < 6);
}

/* 0x800D1540  Swaps the mask of the counting inputs (IA_COIN_ENABLED) with v; returns the old mask. */
uint32_t ioasic_800d1540(uint32_t v)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t sr = irq_set(0x7F00);
    uint32_t old = IA_U32(IA_COIN_ENABLED);

    IA_U32(IA_COIN_ENABLED) = v;
    irq_set(sr);
    return old;
}

/* 0x800D1588  A debounced coin on input n: when the input counts (mask bit), the pulse counter of the input is
 * incremented and the slot of the input is fed once per pulse (one pulse when the option bit 0 is set or the
 * input has no pulse field, otherwise the pulse field + 1); an input that does not count is remembered in
 * IA_COIN_LAST. */
void ioasic_800d1588(uint32_t n)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (n < 8 && ((IA_U32(IA_COIN_ENABLED) >> n) & 1)) {
        uint32_t opts;

        IA_U8(IA_COIN_COUNTS + n) = (uint8_t)(IA_U8(IA_COIN_COUNTS + n) + 1);
        opts = IA_U32(IA_COIN_FLAGS);
        if (opts & 1) {
            ioasic_800d1164(n);
        } else {
            int32_t sh = IA_I8(IA_COIN_TABLE + n * 8 + 6);
            int32_t cnt;

            if (sh >= 0)
                cnt = (int32_t)(((opts >> (sh & 31)) & 0x3F) + 1);
            else
                cnt = 1;
            while (cnt > 0) {
                cnt--;
                ioasic_800d1164(n);
            }
        }
    } else {
        IA_U32(IA_COIN_LAST) = n + 1;
    }
}
