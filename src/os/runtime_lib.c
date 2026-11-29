/* Runtime library helpers: number formatting, the game's random-number generator, bit counting. */
#include "gdl_os.h"

/* 0x800CD400
 * Unsigned decimal conversion without division: ten digits are found by subtracting 4e9,2e9,1e9, then 8e8..1e8,
 * ..., 80..10 (the table at 0x8013E580 holds 4e9, 8e8, 8e7, ..., 80; each entry is halved to get the next
 * weights 4, 2, 1), the units digit is what is left.  Writes the digits without leading zeros ("0" for 0), a NUL,
 * and returns the number of digits. */
int32_t OsUtoa(uint32_t value, char *out)
{
    static const uint32_t weight[] = { 4000000000u, 800000000u, 80000000u, 8000000u, 800000u, 80000u, 8000u, 800u, 80u, 0u };
    uint8_t d[10];
    int n = 0, first, widx = 1;
    uint32_t w = weight[0], bit = 4;

    for (;;) {
        uint32_t digit = 0;
        for (;;) {
            if (value >= w) {
                digit |= bit;
                value -= w;
            }
            bit >>= 1;
            w >>= 1;
            if (bit == 0)
                break;
        }
        d[n++] = (uint8_t)digit;
        w = weight[widx++];
        if (w == 0)
            break;
        bit = 8;
    }
    d[9] = (uint8_t)value;
    /* first = lowest index below 9 holding a non-zero digit, else the units digit */
    first = 9;
    for (int i = 8; i >= 0; i--)
        if ((int8_t)d[i] != 0)
            first = i;
    for (int i = first; i <= 9; i++)
        *out++ = (char)(d[i] + '0');
    *out = 0;
    return 10 - first;
}

/* 0x800CD4D8
 * value as upper-case hexadecimal, right-aligned in buf[0..width): digits from the end, stopping at the field start
 * or when the value is used up; the rest of the field is filled with '0' when pad == 0, else with spaces.  NUL at
 * buf[width].  Returns the number of digits written. */
int32_t OsHexFormat(uint32_t value, char *buf, int32_t width, int32_t pad)
{
    static const char digits[] = "0123456789ABCDEF";
    char fill = pad == 0 ? '0' : ' ';
    int32_t i = width;

    buf[width] = 0;
    do {
        i--;
        buf[i] = digits[value & 0xF];
        value >>= 4;
        if (i < 1)
            break;
    } while (value != 0);
    {
        int32_t digits_written = width - i;
        while (i > 0) {
            i--;
            buf[i] = fill;
        }
        return digits_written;
    }
}

/* 0x800CD544
 * Signed decimal in a field of |width| characters.  A negative width allows the minus sign, which then takes one
 * character of the field.  mode 0: zero fill on the left, 1: spaces on the left (the sign next to the digits),
 * 2: left-justified, spaces on the right, 3: no field (just the digits).  A number longer than the field keeps its
 * low digits.  Other modes write only the NUL at buf[width].  NUL-terminates; returns the number of digits. */
int32_t OsNumFormat(int32_t value, char *buf, int32_t width, int32_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    char tmp[48];
    int neg = 0;
    int32_t len, pad;

    if (width < 0) {
        width = (int32_t)(0u - (uint32_t)width);
        if (value < 0) {
            *buf++ = '-';
            value = (int32_t)(0u - (uint32_t)value);
            width--;
            neg = 1;
        }
    }
    len = OsUtoa((uint32_t)value, tmp);
    pad = width - len;
    if (pad < 1) {
        OsMemcpy(buf, tmp - pad, width);
        buf += width;
    } else if (mode == 1) {
        if (neg) {
            OsMemset(buf - 1, ' ', pad);
            buf[pad - 1] = '-';
        } else {
            OsMemset(buf, ' ', pad);
        }
        OsMemcpy(buf + pad, tmp, len);
        buf += width;
    } else if (mode == 0) {
        OsMemcpy(buf + pad, tmp, len);
        OsMemset(buf, '0', pad);
        buf += width;
    } else if (mode == 2) {
        OsMemcpy(buf, tmp, len);
        OsMemset(buf + len, ' ', pad);
        buf += width;
    } else if (mode == 3) {
        OsMemcpy(buf, tmp, len);
        buf += len;
    } else {
        buf[width] = 0;
        return len;
    }
    *buf = 0;
    return len;
}

#define G_GAME_RANDOM_STATE 0x8020DFD4u

/* 0x800CD6D8 */
void GameRandomSeed(int32_t seed) { GVAR(uint32_t, G_GAME_RANDOM_STATE) = (uint32_t)seed - 1u; }

/* 0x800CD6E8
 * Park-Miller "minimal standard" generator, x' = 48271 * x mod (2^31 - 1), computed in 16-bit halves with 32-bit
 * arithmetic; the state word holds x - 1.  Returns x'. */
uint32_t GameRandom(void)
{
    uint32_t x = GVAR(uint32_t, G_GAME_RANDOM_STATE) + 1u;
    uint32_t lo = (x & 0xFFFFu) * 0xBC8Fu;
    uint32_t hi = (x >> 16) * 0xBC8Fu + (lo >> 16);
    uint32_t r = (lo & 0xFFFFu) | (hi << 16);
    r = (r + ((hi >> 16) * 2u - (uint32_t)((int32_t)r >> 31))) & 0x7FFFFFFFu;
    GVAR(uint32_t, G_GAME_RANDOM_STATE) = r - 1u;
    return r;
}

/* 0x800CD758  number of significant bits (0 for 0). */
int32_t OsBitLength(uint32_t v)
{
    int32_t n = 0;
    for (; v != 0; v >>= 1)
        n++;
    return n;
}

#define G_BIT_TABLE 0x8013E5F4u /* u32[]: values indexed by bit length */

/* 0x800CD774
 * rec[0] = base (1 when base is 0); rec[1] = G_BIT_TABLE[bit length of limit]. */
void OsScaleRecord(uint32_t *rec, int32_t base, uint32_t limit)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t t = GVAR(uint32_t, G_BIT_TABLE + 4u * (uint32_t)OsBitLength(limit));
    rec[0] = (uint32_t)base;
    rec[1] = t;
    if (base == 0)
        rec[0] = 1;
}
