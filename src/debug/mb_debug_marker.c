/* Module mb_debug (0x800AE304 .. 0x800B3110), part 4: the milestone marker line of the renderer debug pages
 * (0x800B14A0): a segment between two projected points drawn as a quad of two triangles. */
#include <math.h>
#include "gdl_fp.h"
#include "debug_a.h"

#define MB_TABLE      0x80157AC8u /* pointer table of the debug page */
#define MB_CONTEXT    0x80157E84u /* the assembly mesh context (+0x84 / +0x88: indices of the two points) */
#define FN_MB_TRI_PACKED 0x800B3984u /* packed triangle writer (three vertices of 40 bytes) */
#define FN_GR_ALPHA_COMBINE 0x800FE798u
#define FN_GR_COLOR_COMBINE 0x800FF360u
#define FN_GR_CONSTANT_COLOR 0x800FF668u
#define FN_SQRTF_ERROR 0x801170E4u

static void glide5(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t arg4)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = a0; r.a[1] = a1; r.a[2] = a2; r.a[3] = a3;
    r.stack[0] = arg4;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

/* 0x800B14A0
 * Draw the marker line between the two points that the context selects (an index into two tables of 12-byte points),
 * with the point scaled about the first one until both project on screen (the scale starts at 1.2 for mode 0 ... 0.72,
 * halves each failed attempt and gives up below 1.0).  `mode` selects the colour (1 red, 2 green, 3 blue, else cyan).
 * The graphics state of the page is saved in the page cells and restored afterwards. */
void mb_debug_800b14a0(int32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(248);
    float f20, f21, f22, f23, half = gdl_bits_float(0x3F000000u), one = gdl_bits_float(0x3F800000u);
    float dx, dy, len, inv, k, nx, ny, zero = gdl_bits_float(0);
    gaddr q;
    uint32_t colour;

    f20 = mode == 0 ? gdl_bits_float(0x3F3851ECu) : gdl_bits_float(0x3F99999Au);
    for (;;) {
        gaddr ctx = DBG_U32(MB_CONTEXT), a, b;
        float bx, by, bz;
        int32_t i1, i2;

        i1 = DBG_I32(ctx + 136);
        a = DBG_U32(MB_TABLE + 0xF0) + (uint32_t)i1 * 12u;
        f21 = DBG_F32(a);
        f23 = DBG_F32(a + 4);
        f22 = DBG_F32(a + 8);
        i2 = DBG_I32(ctx + 132);
        b = DBG_U32(MB_TABLE + 0xEC) + (uint32_t)i2 * 12u;
        bx = DBG_F32(b);
        by = DBG_F32(b + 4);
        bz = DBG_F32(b + 8);
        f21 = f21 * f20 + bx;
        f23 = f23 * f20 + by;
        f22 = f22 * f20 + bz;
        if (mb_debug_800b131c(GPTR(float, frame + 24), GPTR(float, frame + 28), GPTR(float, frame + 44), bx, by, bz) == 0) {
            if (mb_debug_800b131c(GPTR(float, frame + 104), GPTR(float, frame + 108), GPTR(float, frame + 124), f21, f23, f22) == 0)
                break;
        }
        f20 = f20 * half;
        if (f20 < one) {
            gdl_guest_frame_release();
            return;
        }
    }

    q = DBG_U32(MB_TABLE + 0xE4);
    DBG_I32(q + 0x1C) = 1;
    glide5(FN_GR_ALPHA_COMBINE, 3, 8, 1, 2, 0);
    q = DBG_U32(MB_TABLE + 0xE4);
    DBG_I32(q + 4) = 1;
    glide5(FN_GR_COLOR_COMBINE, 3, 8, 1, 2, 0);
    if (mode == 1) colour = 0xFFFF0000u;
    else if (mode == 2) colour = 0xFF00FF00u;
    else colour = mode == 3 ? 0xFF0000FFu : 0xFF00FFFFu;
    gdl_call_i4(FN_GR_CONSTANT_COLOR, colour, 0, 0, 0);

    dx = GVAR(float, frame + 24) - GVAR(float, frame + 104);
    dy = GVAR(float, frame + 28) - GVAR(float, frame + 108);
    f21 = -dx;
    {
        float sq = f21 * f21;
        float sum = dy * dy + sq;
        float c = gdl_bits_float(0x3F7D70A4u);

        len = sqrtf(sum);
        GVAR(float, frame + 72) = zero;
        GVAR(float, frame + 32) = zero;
        GVAR(float, frame + 152) = one;
        GVAR(float, frame + 112) = one;
        GVAR(float, frame + 156) = c;
        GVAR(float, frame + 116) = c;
        GVAR(float, frame + 76) = c;
        GVAR(float, frame + 36) = c;
        GVAR(float, frame + 160) = c;
        GVAR(float, frame + 120) = c;
        GVAR(float, frame + 80) = c;
        GVAR(float, frame + 40) = c;
        if (!(len == len)) len = gdl_call_f1(FN_SQRTF_ERROR, sum);
    }
    if (len < gdl_bits_float(0x358637BDu)) inv = zero;
    else inv = one / len;
    k = inv + inv;
    dy = dy * k;
    nx = f21 * k;
    ny = nx;
    GVAR(float, frame + 84) = GVAR(float, frame + 44);
    GVAR(float, frame + 164) = GVAR(float, frame + 124);
    GVAR(float, frame + 64) = GVAR(float, frame + 24) + dy;
    GVAR(float, frame + 68) = GVAR(float, frame + 28) + ny;
    GVAR(float, frame + 144) = GVAR(float, frame + 104) + dy;
    GVAR(float, frame + 148) = GVAR(float, frame + 108) + ny;
    gdl_call_i4(FN_MB_TRI_PACKED, frame + 64, frame + 24, frame + 144, 0);
    gdl_call_i4(FN_MB_TRI_PACKED, frame + 24, frame + 104, frame + 144, 0);

    if (DBG_I32(0x80157BBCu) > 0) {
        q = DBG_U32(MB_TABLE + 0xE4);
        if (DBG_U32(q + 4) != 0) {
            DBG_U32(q + 4) = 0;
            q = DBG_U32(MB_TABLE + 0xE4);
            glide5(FN_GR_COLOR_COMBINE, DBG_U32(q + 8), DBG_U32(q + 12), DBG_U32(q + 16), DBG_U32(q + 20), DBG_U32(q + 24));
            q = DBG_U32(MB_TABLE + 0xE4);
            gdl_call_i4(FN_GR_CONSTANT_COLOR, DBG_U32(q + 0x34), 0, 0, 0);
        }
    }
    q = DBG_U32(MB_TABLE + 0xE4);
    if (DBG_U32(q + 0x1C) != 0) {
        DBG_U32(q + 0x1C) = 0;
        q = DBG_U32(MB_TABLE + 0xE4);
        glide5(FN_GR_ALPHA_COMBINE, DBG_U32(q + 32), DBG_U32(q + 36), DBG_U32(q + 40), DBG_U32(q + 44), DBG_U32(q + 48));
        q = DBG_U32(MB_TABLE + 0xE4);
        gdl_call_i4(FN_GR_CONSTANT_COLOR, DBG_U32(q + 0x34), 0, 0, 0);
    }
    gdl_guest_frame_release();
}

/* ---- 0x800B0BBC: the per-object debug draw hook ---- */
#define MB_ROWS_BASE 0x80157640u

/* 0x800B0BBC
 * Decide whether the debug page highlights an object: compares the object's id halfwords (+0x10, +0x12) with the values
 * of the selected page rows, keeps the four points of the object (`points`, 4 x 3 floats) and the view's matching floats
 * in the page cells, and sets the highlight word (T+0x18) from the flag test that the page row 0x8015771C selects. */
void mb_debug_800b0bbc(gaddr points, gaddr obj)
{
    int32_t t0 = 0, t3 = 0, sel;
    float f0, f1, f2;
    uint32_t flags, h10;
    uint32_t t = MB_TABLE;

    DBG_U32(0x80157BC8u) = 0;
    sel = DBG_I32(0x80157BC0u);
    DBG_U32(t) = 0;
    DBG_U32(t + 4) = 0;
    DBG_U32(t + 8) = 0;
    DBG_U32(t + 12) = 0;
    DBG_U32(t + 16) = 0;
    DBG_U32(t + 20) = 0;
    DBG_U32(t + 0x6C) = 0;
    if (sel == 12) t0 = DBG_I32(t + 0x4C) - 1;
    f1 = DBG_F32(MB_ROWS_BASE + 0x1CC);
    f2 = gdl_bits_float(0xBF800000u);
    if (f1 == f2) {
        DBG_U32(t) = 1;
        DBG_U32(t + 12) = 1;
    }
    f0 = (float)(int32_t)GVAR(uint16_t, obj + 0x12);
    if (f1 == f0) DBG_U32(t) = 1;
    h10 = GVAR(uint16_t, obj + 0x10);
    if (DBG_U32(t) != 0) {
        f0 = DBG_F32(MB_ROWS_BASE + 0x294);
        if (f0 == f2) {
            DBG_U32(t + 4) = 1;
            DBG_U32(t + 16) = 1;
        } else {
            f2 = DBG_F32(MB_ROWS_BASE + 0x1F4);
            f1 = (float)(int32_t)h10;
            if (f2 <= f1) {
                f0 = (float)t0;
                f0 = f2 + f0;
                if (f1 <= f0) DBG_U32(t + 4) = 1;
            }
        }
    }
    if (DBG_U32(t + 4) != 0) {
        if (DBG_F32(0x8015785Cu) == gdl_bits_float(0xBF800000u)) DBG_U32(t + 20) = 1;
    }
    DBG_U32(t + 0x28) = DBG_U32(DBG_U32(obj + 0x14) + 40);
    if (DBG_U32(t + 4) != 0) {
        uint32_t count = DBG_U32(t + 0x60), at = DBG_U32(t + 0x5C);

        DBG_U32(t + 0x60) = count + 1;
        f1 = DBG_F32(0x80157884u);
        f0 = (float)(int32_t)at;
        if (f0 < f1) {
            uint32_t prev = DBG_U32(t + 0x54), view, p, k;

            DBG_U32(t + 0x5C) = at + 1;
            if (prev != obj) DBG_U32(t + 0x58) = prev;
            view = DBG_U32(0x8021D1F4u);
            DBG_U32(t + 0x54) = obj;
            for (p = 0; p < 4; p++) {
                for (k = 0; k < 3; k++) {
                    DBG_U32(DBG_U32(t + 0x68) + 12u * p + 4u * k) = DBG_U32(points + 12u * p + 4u * k);
                    DBG_U32(DBG_U32(t + 0x64) + 12u * p + 4u * k) = DBG_U32(view + 12u * p + 4u * k + 0x94);
                }
            }
            f1 = DBG_F32(MB_ROWS_BASE + 0x244);
            f0 = (float)(int32_t)DBG_I32(t + 0x5C);
            if (f0 == f1) {
                float a, b;
                int mark;

                DBG_U32(t + 8) = 1;
                DBG_U32(t + 0x1C) = 1;
                a = DBG_F32(MB_ROWS_BASE + 0x26C);
                b = DBG_F32(MB_ROWS_BASE + 0x104);
                mark = a == gdl_bits_float(0x40800000u) || a == gdl_bits_float(0x40000000u) || a == gdl_bits_float(0x40400000u) ||
                       b == gdl_bits_float(0x40000000u) || b == gdl_bits_float(0x40A00000u) || b == gdl_bits_float(0x40E00000u);
                if (mark) DBG_U32(0x80157BC8u) = 1;
            }
        }
        f1 = DBG_F32(0x80157884u);
        if (!(f1 == 0.0f)) {
            f0 = (float)(int32_t)DBG_I32(t + 0x60);
            if (!(f1 == f0)) {
                DBG_U32(t) = 0;
                DBG_U32(t + 4) = 0;
                DBG_U32(t + 12) = 0;
                DBG_U32(t + 16) = 0;
                DBG_U32(t + 20) = 0;
            }
        }
    }

    flags = DBG_U32(obj + 4);
    {
        uint32_t sel_kind = (uint32_t)(int32_t)DBG_F32(0x8015771Cu);

        if (sel_kind < 20u) {
            switch (sel_kind) {
            case 0: break;
            case 1: if (flags & 0x800u) t3 = 1; break;
            case 2: if (!(flags & 0x800u)) t3 = 1; break;
            case 3: if ((flags & 0x480800u) != 0x800u) t3 = 1; break;
            case 4: if (!(flags & 0x80000u)) t3 = 1; break;
            case 5: if (!(flags & 0x400000u)) t3 = 1; break;
            case 6: if (!(flags & 0x400u)) t3 = 1; break;
            case 7: if (!(flags & 0x100000u)) t3 = 1; break;
            case 8: if (DBG_U32(t + 0x20) == 0) t3 = 1; break;
            case 9: if (DBG_U32(t + 0x20) != 0) t3 = 1; break;
            case 10: if (!(flags & 0x40u)) t3 = 1; break;
            case 11: if (!(flags & 0x80u)) t3 = 1; break;
            case 12: if (!(flags & 0x800000u)) t3 = 1; break;
            default: /* 13 .. 19: the type field (bits 24..27) is not 1 .. 7 */
                if ((flags & 0x0F000000u) != (sel_kind - 12u) << 24) t3 = 1;
                break;
            }
        }
    }
    DBG_U32(t + 0x18) = 0;
    if (t3 != 0) DBG_U32(t + 0x18) = 1;
    if (DBG_U32(t + 4) != 0) stub_mb_debug_800b0b8c();
    mb_debug_800b12cc();
}
