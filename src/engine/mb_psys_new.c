/* Particle systems, part 8 (wave 1): MBNewPsys, the sizing of a system (0x800BE990).  See mb_psys.h. */
#include "gdl_fp.h"
#include "mb_psys.h"

#define FN_MALLOC_PSYS 0x800C54A0u      /* game heap allocation (size) */
#define FN_DEBUG_PRINTF_PSYS 0x800C4784u /* DebugPrintf(format, ...) */
#define S_NO_MEM_WORLD 0x80135B20u      /* "No mem for world psys %s" */
#define S_NO_MEM_ID 0x80135B3Cu         /* "No mem for psys id=%d" */
#define S_TOO_MANY_BITS 0x80135B54u     /* "PSYS requires too many bits (%d+%d+1=%d > %d)\n" */
#define G_PSYS_COUNT_A 0x80157F14u      /* u32: default capacities / tables of the first canned effect kind [I] */
#define G_PSYS_TAG_B 0x80157F18u        /* u32 */
#define G_PSYS_TABLE_C 0x80157F1Cu      /* u32 */

#define P8(a) GVAR(uint8_t, a)
#define P16(a) GVAR(uint16_t, a)
#define P32(a) GVAR(uint32_t, a)
#define PF(a) GVAR(float, a)

/* emission functions chosen by the sizing (guest addresses, stored at psys +0x64, +0x68 and +0x6C) */
#define FN_PSYS_EMIT_NONE 0x800BFEB0u
#define FN_PSYS_ORIGIN_1 0x800BFEF4u
#define FN_PSYS_ORIGIN_SLOT 0x800BFF8Cu
#define FN_PSYS_ORIGIN_DEFAULT 0x800C013Cu
#define FN_PSYS_VEL_1 0x800BF8D0u
#define FN_PSYS_VEL_2 0x800BF910u
#define FN_PSYS_VEL_SHARED 0x800BF9A4u
#define FN_PSYS_VEL_SLOT 0x800BFBF0u
#define FN_PSYS_VEL_DEFAULT 0x800BFDF8u
#define FN_PSYS_DRAW_A 0x800C01ACu
#define FN_PSYS_DRAW_B 0x800C0224u
#define FN_PSYS_DRAW_C 0x800C01E4u
#define FN_PSYS_DRAW_D 0x800C0274u

/* number of bits needed for the largest of count values 0..count-1 plus one: smallest k >= 1 with 2^k >= count + 1, or 0 */
static uint32_t bits_for(int32_t n)
{
    int32_t a = n + 1;
    uint32_t k = 0;

    if (1 < a) {
        k = 1;
        while ((1 << k) < a)
            k++;
    }
    return k;
}

/* 0x800BE990
 * Size a system and pick its emission functions.  From the ring capacity (+0x2E; when zero, the number of particles alive
 * at once estimated from the rates and lifetimes: attack +0x3A, sustain +0x3C, the four size/rate pairs at +0xC8 .. +0xD4,
 * integrated with MBNewPsys_helper_e930 over the phases), the velocity and origin variance flags (+0x2C bits 6, 7, the
 * floats at +0x40, +0x50 .. +0x58, +0x90, +0x94) it chooses the three function pointers (+0x64 velocity, +0x68 origin,
 * +0x6C draw) and the sizes of the velocity table (+0x30), origin table (+0x32) and their index bit counts, allocates one
 * zeroed block (game heap or the particle heap) and cuts it into the ring (+0x08), the reference tables (+0x0C, +0x10),
 * the use counts (+0x14) and the slot array (+0x18).  The block comes from the particle heap unless the system has a name
 * string at +0x04.  The cursor fields (+0x1C ..) start at the table sizes minus one; when the three index fields do not fit
 * 16 bits the system is released. */
void MBNewPsys(gaddr p)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t flags = P16(p + 0x2C);
    float f2 = 0.0f, f27 = 0.0f;
    int32_t t0, a1, s2, s3, s5, s6, s7, fp, var24;
    uint32_t a2, a0, v1, t1;

    if (!(flags & 1) && P16(p + 0x2E) == 0) {
        float f26 = PF(p + 200), f25 = PF(p + 204), f29 = PF(p + 208), f28 = PF(p + 212);
        float A = (float)(int32_t)P8(p + 0x60) + (float)(int32_t)P8(p + 0x61);
        float f20 = (float)(int32_t)P16(p + 0x3A), f22 = (float)(int32_t)P16(p + 0x3C);
        float B = f20 + f22, f21, f23, f24, t;

        f27 = B;
        if (A < B) {
            f27 = A;
            if (f25 <= f2 && f28 < f2) {
                if (f20 < f27) {
                    f21 = f27 - f20;
                    f23 = MBNewPsys_helper_e930(f26, f25, f20, f20, 2);
                    t = MBNewPsys_helper_e930(f29, f28, f22, f21, 0) * f21;
                    t = f23 * f20 + t;
                    f2 = t / f27;
                } else {
                    f2 = MBNewPsys_helper_e930(f26, f25, f20, f27, 0);
                }
            } else if (f25 <= 0.0f) {
                if (f20 < f27) {
                    f21 = f27 - f20;
                    f23 = MBNewPsys_helper_e930(f26, f25, f20, f20, 2);
                    t = MBNewPsys_helper_e930(f29, f28, f22, f21, 0) * f21;
                    t = f23 * f20 + t;
                    f21 = t / f27;
                } else {
                    f21 = MBNewPsys_helper_e930(f26, f25, f20, f27, 0);
                }
                if (f22 < f27) {
                    f24 = f27 - f22;
                    f23 = MBNewPsys_helper_e930(f26, f25, f20, f24, 1);
                    t = MBNewPsys_helper_e930(f29, f28, f22, f22, 2) * f22;
                    t = f23 * f24 + t;
                    f2 = t / f27;
                } else {
                    f2 = MBNewPsys_helper_e930(f29, f28, f22, f27, 1);
                }
                if (!(f21 <= f2))
                    f2 = f21;
            } else if (f28 < 0.0f) {
                float q = f28 / f29;

                q = -q;
                f24 = f27 * q;
                if (f20 < f24) {
                    f24 = f20;
                    f21 = f27 - f20;
                } else {
                    f21 = f27 - f24;
                    if (f22 < f21) {
                        f21 = f22;
                        f24 = f27 - f22;
                    }
                }
                f23 = MBNewPsys_helper_e930(f26, f25, f20, f24, 1);
                t = MBNewPsys_helper_e930(f29, f28, f22, f21, 0) * f21;
                t = f23 * f24 + t;
                f2 = t / f27;
            } else {
                if (f22 < f27) {
                    f24 = f27 - f22;
                    f23 = MBNewPsys_helper_e930(f26, f25, f20, f24, 1);
                    t = MBNewPsys_helper_e930(f29, f28, f22, f22, 2) * f22;
                    t = f23 * f24 + t;
                    f2 = t / f27;
                } else {
                    f2 = MBNewPsys_helper_e930(f29, f28, f22, f27, 1);
                }
            }
        } else {
            f23 = MBNewPsys_helper_e930(f26, f25, f20, f20, 2);
            t = MBNewPsys_helper_e930(f29, f28, f22, f22, 2) * f22;
            t = f23 * f20 + t;
            f2 = t / f27;
        }
        t0 = (int32_t)(f2 * f27);
        a1 = (P16(p + 0x2E) != 0) ? (int32_t)P16(p + 0x2E) : 300;
        if (!(t0 < a1))
            t0 = a1;
    } else if (P16(p + 0x2E) != 0) {
        t0 = (int32_t)P16(p + 0x2E);
    } else {
        t0 = (int32_t)(PF(p + 200) * 30.0f);
    }
    if (!(0 < t0))
        t0 = 1;

    a2 = (flags >> 7) & 1;
    {
        float f40 = PF(p + 0x40);

        if (f40 != 0.0f)
            a2 |= (f40 == -1.0f) ? 2u : 4u;
    }
    a0 = (PF(p + 0x50) != 0.0f || PF(p + 0x54) != 0.0f || PF(p + 0x58) != 0.0f) ? 1u : 0u;
    v1 = (flags >> 6) & 1;
    if (a0 != 0)
        v1 |= 2;
    if (flags & 1) {
        float f40 = PF(p + 0x40);

        if (f40 == 0.0f)
            a2 = 0;
        else
            a2 = (f40 == -1.0f) ? 3u : 5u;
        v1 = (a0 != 0) ? 3u : 0u;
    }
    var24 = 0;
    a1 = (P16(p + 0x32) != 0) ? (int32_t)P16(p + 0x32) : 100;
    if (t0 < a1)
        a1 = t0;
    s3 = 0;
    t1 = 0;
    switch (v1) {
    case 0:
        t1 = FN_PSYS_EMIT_NONE;
        s3 = 1;
        break;
    case 1:
        t1 = FN_PSYS_ORIGIN_1;
        s3 = (int32_t)f27;
        break;
    case 2:
    case 4: {
        int32_t b;

        s3 = t0;
        if (!(f27 < 10.0f))
            s3 = (int32_t)(f2 * 10.0f);
        if (!(7 < s3))
            s3 = 8;
        b = (s3 > 0) ? (t0 < s3 ? t0 : s3) : 1;
        s3 = (P16(p + 0x32) != 0) ? (int32_t)P16(p + 0x32) : b;
        t1 = FN_PSYS_ORIGIN_SLOT;
        var24 = 1;
        break;
    }
    default:
        t1 = FN_PSYS_ORIGIN_DEFAULT;
        s3 = t0;
        break;
    }
    P16(p + 0x2C) = (uint16_t)(P16(p + 0x2C) | 4);
    if (a1 < s3)
        s3 = a1;
    s5 = 1;
    s6 = 0;
    a1 = (P16(p + 0x30) != 0) ? (int32_t)P16(p + 0x30) : 100;
    if (t0 < a1)
        a1 = t0;
    s2 = 0;
    switch (a2) {
    case 0:
        a2 = FN_PSYS_VEL_1;
        s2 = 1;
        P16(p + 0x2C) = (uint16_t)(P16(p + 0x2C) | 8);
        break;
    case 1:
        a2 = FN_PSYS_VEL_2;
        s2 = (int32_t)f27;
        P16(p + 0x2C) = (uint16_t)(P16(p + 0x2C) | 8);
        break;
    case 2:
    case 3:
        a2 = FN_PSYS_VEL_SHARED;
        s2 = (int32_t)P32(G_PSYS_COUNT_A);
        P32(p + 0xC) = P32(G_PSYS_TAG_B);
        s5 = 0;
        P32(p + 0x14) = P32(G_PSYS_TABLE_C);
        a1 = s2;
        break;
    case 4: {
        int32_t b;

        s2 = t0;
        if (!(f27 < 10.0f))
            s2 = (int32_t)(f2 * 10.0f);
        if (!(7 < s2))
            s2 = 8;
        b = (s2 > 0) ? (t0 < s2 ? t0 : s2) : 1;
        s2 = (P16(p + 0x30) != 0) ? (int32_t)P16(p + 0x30) : b;
        a2 = FN_PSYS_VEL_SLOT;
        s6 = 1;
        P16(p + 0x2C) = (uint16_t)(P16(p + 0x2C) | 8);
        break;
    }
    default:
        a2 = FN_PSYS_VEL_DEFAULT;
        s2 = t0;
        P16(p + 0x2C) = (uint16_t)(P16(p + 0x2C) | 8);
        break;
    }
    if (a1 < s2)
        s2 = a1;
    if (!(0 < s2))
        s2 = 1;
    {
        uint32_t cnt = P16(p + 0x32);

        if (cnt == 0) {
            if (!(s3 < 101))
                s3 = 100;
        }
        a1 = (cnt != 0) ? (int32_t)cnt : 100;
        if (!(s3 < a1))
            s3 = a1;
    }
    v1 = (P32(p + 0xC) == P32(G_PSYS_TAG_B)) ? 1u : 0u;
    if (PF(p + 0x94) != 0.0f)
        v1 |= 2;
    if (PF(p + 0x90) != 0.0f)
        v1 |= 4;
    switch (v1) {
    case 0:
    case 2: P32(p + 0x6C) = FN_PSYS_DRAW_A; break;
    case 1:
    case 3: P32(p + 0x6C) = FN_PSYS_DRAW_B; break;
    case 4:
    case 6: P32(p + 0x6C) = FN_PSYS_DRAW_C; break;
    default: P32(p + 0x6C) = FN_PSYS_DRAW_D; break;
    }
    s7 = s3;
    if (s5 != 0)
        s5 = s2;
    if (s6 != 0)
        s6 = s2;
    fp = (t0 + 1) & ~1;
    {
        int32_t total = fp * 2 + s5 * 12 + s7 * 12 + s6;
        gaddr s0;

        if (var24 != 0)
            var24 = s3;
        total += var24;
        P16(p + 0x2E) = (uint16_t)t0;
        P16(p + 0x32) = (uint16_t)s3;
        P16(p + 0x30) = (uint16_t)s2;
        P32(p + 0x68) = t1;
        P32(p + 0x64) = a2;
        if (P32(p + 4) != 0) {
            s0 = gdl_call_i4(FN_MALLOC_PSYS, (uint32_t)total, 0, 0, 0);
            P16(G_PSYS_HEAP) = (uint16_t)(P16(G_PSYS_HEAP) + (uint32_t)total);
        } else {
            s0 = mb_psys_800bb9cc((int64_t)total, P32(p));
        }
        if (s0 == 0) {
            if (P32(p + 4) != 0)
                gdl_call_i4(FN_DEBUG_PRINTF_PSYS, S_NO_MEM_WORLD, P32(p + 4), 0, 0);
            else
                gdl_call_i4(FN_DEBUG_PRINTF_PSYS, S_NO_MEM_ID, P32(p), 0, 0);
            P32(p + 8) = 0;
            return;
        }
        gdl_call_i4(0x800CD8D0u, s0, 0, (uint32_t)total, 0); /* memset(block, 0, total) */
        P32(p + 8) = s0;
        s0 += (uint32_t)fp << 1;
        if (s5 != 0) {
            P32(p + 0xC) = s0;
            s0 += (uint32_t)s5 * 12u;
        }
        if (s7 != 0) {
            P32(p + 0x10) = s0;
            s0 += (uint32_t)s7 * 12u;
        }
        if (s6 != 0) {
            P32(p + 0x14) = s0;
            s0 += (uint32_t)s6;
        }
        if (var24 != 0)
            P32(p + 0x18) = s0;
    }
    P8(p + 0x35) = (uint8_t)bits_for(s2);
    P8(p + 0x36) = (uint8_t)bits_for(s3);
    {
        int32_t room = 16 - (int32_t)P8(p + 0x36) - (int32_t)P8(p + 0x35);

        P8(p + 0x34) = (uint8_t)room;
        if (room <= 0) {
            gdl_guest_regs r = { { S_TOO_MANY_BITS, P8(p + 0x36), P8(p + 0x35), (uint32_t)P8(p + 0x35) + P8(p + 0x36) + 1 } };

            r.stack[0] = 16;
            r.stack_words = 1;
            gdl_guest_call(FN_DEBUG_PRINTF_PSYS, &r);
            MBNewPsys_helper_bcc4(P32(p + 0x28));
            return;
        }
    }
    P16(p + 0x1C) = (uint16_t)(s2 - 1);
    P16(p + 0x20) = (uint16_t)(s3 - 1);
    P16(p + 0x1E) = 0xFFFF;
    P16(p + 0x22) = 0xFFFF;
}
