/* Module mb_debug (0x800AE304 .. 0x800B3110), part 6 (wave 2 round 3): the texture-page map of the renderer debug pages
 * (0x800B1828).  For one texture (`index`) the page keeps nine tables of screen positions (G_MB_PAGE + 172 .. + 204: per
 * entry a pointer word at 4*index and a point x, y at 8*index + 20, + 24).  The function draws the map in a 256 x 256 frame
 * (a background quad, optional grid ticks when the texture spans several pages) and, for every consecutive triple of
 * tables (a triangle), the three edges as thin quads, coloured by the byte at +13 of the third table.  Every quad is two
 * calls of the packed triangle writer 0x800B3984 on vertices of 40 bytes that live in this function's frame (8 vertices at
 * sp+24 .. sp+343); so the frame of the original is reproduced and 0x800B3984 / 0x800B4004 are given their addresses. */
#include <math.h>
#include "gdl_fp.h"
#include "debug_a.h"

#define MB_PAGE          0x80157AC8u /* table of pointers (and some values) of the debug page */
#define MB_ROW           0x80157BC0u /* int: selected row (13 = keep the bounding box) */
#define MB_VIEW_PTR      0x8021D1F4u /* gaddr: the current view; +208 = the value that grDepthBufferFunction gets back */
#define BOX_MAXX         0x80208760u /* float: bounding box of the points drawn: max x, max y, min x, min y */
#define BOX_MAXY         0x80208764u
#define BOX_MINX         0x80208768u
#define BOX_MINY         0x8020876Cu
#define FN_MB_TRI_PACKED 0x800B3984u /* MBEmitTriPackedC(v0, v1, v2): three vertices of 40 bytes */
#define FN_MB_COLOR01    0x800B4004u /* MBWriteColor01(c0, c1) */
#define FN_GR_DEPTH_FUNC 0x800FF8A0u /* grDepthBufferFunction */
#define FN_GR_ALPHA_COMBINE 0x800FE798u
#define FN_GR_COLOR_COMBINE 0x800FF360u
#define FN_GR_CONSTANT_COLOR 0x800FF668u
#define FN_SQRTF_ERROR   0x801170E4u

#define TBL(k) DBG_U32(MB_PAGE + 172u + 4u * (k)) /* table k (0..8) */
#define BITS(h) gdl_bits_float(h)

static void glide5(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t arg4)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = a0; r.a[1] = a1; r.a[2] = a2; r.a[3] = a3;
    r.stack[0] = arg4;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

/* the two calls that set the combine units: the combine record of the page keeps a "changed" word at +28 (alpha) / +4 (colour) */
static void combine(uint32_t alpha1, uint32_t alpha2, uint32_t alpha3, uint32_t alpha4, uint32_t alpha5,
                    uint32_t col1, uint32_t col2, uint32_t col3, uint32_t col4, uint32_t col5)
{
    DBG_I32(DBG_U32(MB_PAGE + 228) + 28) = 1;
    glide5(FN_GR_ALPHA_COMBINE, alpha1, alpha2, alpha3, alpha4, alpha5);
    DBG_I32(DBG_U32(MB_PAGE + 228) + 4) = 1;
    glide5(FN_GR_COLOR_COMBINE, col1, col2, col3, col4, col5);
}

static void tri(gaddr a, gaddr b, gaddr c) { gdl_call_i4(FN_MB_TRI_PACKED, a, b, c, 0); }

/* one edge of a triangle between the points (x0, y0) and (x1, y1) of the map (already moved into the page): the two
 * end points in the 256 x 256 frame (A, C and B, D), the unit normal scaled by 2 / length and the corner points of the quad.
 * Returns the normal offsets in nx, ny; A, B, C, D are the frame points. */
typedef struct {
    float ax, cy, bx, dy; /* A = (ax, cy) first point, B = (bx, dy) second point */
    float f20, f21;       /* normal offsets (dy-like, -dx-like) times 2 / length */
} edge_t;

static edge_t edge_points(float x0, float y0, float x1, float y1, float pagesx, float pagesy)
{
    edge_t e;
    float f30 = BITS(0x43800000u), f24 = BITS(0x3F800000u), f25 = BITS(0x41A00000u), f27 = BITS(0x43BC0000u);
    float f6 = pagesx * f30, f0 = pagesy * f30, f7, f1, f4, f2, f3, f5, f12, len, k;

    f6 = f24 / f6;
    f7 = BITS(0x438A0000u) - f25;
    f0 = f24 / f0;
    f1 = f27 - BITS(0x42F00000u);
    f4 = x0 * f7;
    f2 = x1 * f7;
    f3 = y0 * f1;
    f5 = y1 * f1;
    f4 = f4 * f6 + f25;
    f2 = f2 * f6 + f25;
    f12 = f4 - f2;
    f3 = -(f3 * f0 - f27);
    f5 = -(f5 * f0 - f27);
    e.f21 = -f12;
    e.f20 = f3 - f5;
    f12 = e.f20 * e.f20 + e.f21 * e.f21;
    len = sqrtf(f12);
    if (!(len == len)) len = gdl_call_f1(FN_SQRTF_ERROR, f12);
    if (len < BITS(0x358637BDu)) k = BITS(0) + BITS(0);
    else { float inv = f24 / len; k = inv + inv; }
    e.f20 = e.f20 * k;
    e.f21 = e.f21 * k;
    e.ax = f4;
    e.cy = f3;
    e.bx = f2;
    e.dy = f5;
    return e;
}

/* 0x800B1828 */
void mb_debug_800b1828(int32_t index)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr fr = gdl_guest_frame(496);
    uint32_t off4 = (uint32_t)index << 2, off8 = (uint32_t)index << 3, blink = 0;
    float offx = BITS(0), offy = BITS(0), pagesx, pagesy;
    float one = BITS(0x3F800000u), z = BITS(0), c256 = BITS(0x43800000u);
    uint32_t colour_a = 0xFF7F7F7Fu, colour_b = 0xFF7F7F7Fu, colour_c = 0xFF7F7F7Fu;
    uint32_t k;
    gaddr V0 = fr + 24, V1 = fr + 64, V2 = fr + 104, V3 = fr + 144, V4 = fr + 184, V5 = fr + 224, V6 = fr + 264, V7 = fr + 304;

#define F(off) GVAR(float, fr + (off))
#define W(off) GVAR(uint32_t, fr + (off))

    if (DBG_U32(TBL(0) + off4) != 0 && DBG_U32(TBL(1) + off4) != 0 && DBG_U32(TBL(2) + off4) != 0) {
        /* the bounding box of the points of all tables for this index, wrapped into the 256 x 256 frame */
        float minx, miny, maxx, maxy;

        if (DBG_I32(MB_ROW) != 13) {
            gaddr t0 = TBL(0) + off8;

            DBG_F32(BOX_MAXX) = DBG_F32(t0 + 20);
            DBG_F32(BOX_MINX) = DBG_F32(t0 + 20);
            DBG_F32(BOX_MAXY) = DBG_F32(t0 + 24);
            DBG_F32(BOX_MINY) = DBG_F32(t0 + 24);
        }
        for (k = 0; k < 8; k++) {
            gaddr t = TBL(k + 1);
            float x, y, cur;

            if (DBG_U32(t + off4) == 0) continue;
            x = DBG_F32(t + off8 + 20);
            y = DBG_F32(t + off8 + 24);
            cur = DBG_F32(BOX_MAXX);
            DBG_F32(BOX_MAXX) = cur <= x ? x : cur;
            cur = DBG_F32(BOX_MAXY);
            DBG_F32(BOX_MAXY) = cur <= y ? y : cur;
            cur = DBG_F32(BOX_MINX);
            DBG_F32(BOX_MINX) = x <= cur ? x : cur;
            cur = DBG_F32(BOX_MINY);
            DBG_F32(BOX_MINY) = y <= cur ? y : cur;
        }
        minx = DBG_F32(BOX_MINX);
        while (c256 < minx + offx) offx = offx - c256;
        miny = DBG_F32(BOX_MINY);
        while (c256 < miny + offy) offy = offy - c256;
        minx = DBG_F32(BOX_MINX);
        while (minx + offx < z) offx = offx + c256;
        miny = DBG_F32(BOX_MINY);
        while (miny + offy < z) offy = offy + c256;
        maxx = DBG_F32(BOX_MAXX);
        maxy = DBG_F32(BOX_MAXY);
        pagesx = (float)((int32_t)((maxx + offx) * BITS(0x3B800000u)) + 1);
        pagesy = (float)((int32_t)((maxy + offy) * BITS(0x3B800000u)) + 1);
    } else {
        pagesy = one;
        pagesx = one;
    }

    gdl_call_i4(FN_GR_DEPTH_FUNC, 7, 0, 0, 0);
    combine(3, 0, 0, 2, 1, 1, 8, 1, 1, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR, 0xFF7F7F7Fu, 0, 0, 0);

    /* the background of the map: a quad (10, 110) .. (286, 386) with the texture coordinates 0 .. pages * 256 */
    F(68) = BITS(0x43C10000u); F(28) = BITS(0x43C10000u);
    F(104) = BITS(0x41200000u); F(24) = BITS(0x41200000u);
    F(144) = BITS(0x438F0000u); F(64) = BITS(0x438F0000u);
    F(124) = BITS(0x3F7D70A4u); F(164) = BITS(0x3F7D70A4u); F(84) = BITS(0x3F7D70A4u); F(44) = BITS(0x3F7D70A4u);
    F(116) = z; F(36) = z; F(80) = z; F(40) = z;
    F(148) = BITS(0x42DC0000u); F(108) = BITS(0x42DC0000u);
    F(112) = BITS(0x437F0000u); F(152) = BITS(0x437F0000u); F(72) = BITS(0x437F0000u); F(32) = BITS(0x437F0000u);
    F(156) = pagesx * c256; F(76) = pagesx * c256;
    F(160) = pagesy * c256; F(120) = pagesy * c256;
    tri(V0, V3, V1);
    tri(V0, V2, V3);

    /* the frame of the map: a second quad (20, 120) .. (276, 376) in white */
    combine(3, 4, 1, 2, 0, 3, 8, 1, 1, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR, 0xFFFFFFFFu, 0, 0, 0);
    F(144) = BITS(0x438A0000u);
    F(104) = BITS(0x41A00000u); F(24) = BITS(0x41A00000u);
    F(64) = BITS(0x438A0000u);
    F(68) = BITS(0x43BC0000u); F(28) = BITS(0x43BC0000u);
    F(124) = one; F(164) = one; F(84) = one; F(44) = one;
    F(148) = BITS(0x42F00000u); F(108) = BITS(0x42F00000u);
    tri(V0, V3, V1);
    tri(V0, V2, V3);

    /* the outlines and the grid ticks: vertices V4 .. V7 are set up once */
    combine(3, 0, 0, 2, 1, 7, 3, 1, 2, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR, 0xFFFFu, 0, 0, 0);
    F(316) = BITS(0x3F7D70A4u); F(276) = BITS(0x3F7D70A4u); F(236) = BITS(0x3F7D70A4u); F(196) = BITS(0x3F7D70A4u);
    F(320) = BITS(0x3F7D70A4u); F(280) = BITS(0x3F7D70A4u); F(240) = BITS(0x3F7D70A4u); F(200) = BITS(0x3F7D70A4u);
    F(232) = z; F(192) = z;
    F(312) = one; F(272) = one;
    W(348) = one < pagesx ? 1u : 0u;
    F(324) = BITS(0x3F7FBE77u); F(284) = BITS(0x3F7FBE77u); F(244) = BITS(0x3F7FBE77u); F(204) = BITS(0x3F7FBE77u);
    if (one < pagesx || one < pagesy) { /* ticks along the right and bottom edge: one per page */
        float f0 = c256 / pagesy, f1 = c256 / pagesx, f2;
        float two = BITS(0x40000000u);

        f0 = f0 + BITS(0x42F00000u);
        f1 = f1 + BITS(0x41A00000u);
        f2 = f0 + two;
        F(184) = BITS(0x41A00000u); F(224) = BITS(0x41A00000u);
        F(188) = f0; F(264) = f1; F(268) = f0; F(304) = f1; F(228) = f2; F(308) = f2;
        if (one < pagesy) {
            tri(V5, V4, V7);
            tri(V4, V6, V7);
        }
        f0 = F(264);
        f2 = F(268);
        f1 = f0 + two;
        F(188) = BITS(0x43BC0000u); F(228) = BITS(0x43BC0000u);
        F(184) = f0; F(308) = f2; F(224) = f1; F(304) = f1;
        if (z < gdl_bits_float(W(348))) {
            tri(V5, V4, V7);
            tri(V4, V6, V7);
        }
    }

    /* the triangles: tables k, k+1, k+2 (k = 0..6) */
    {
        float ax = DBG_F32(TBL(0) + off8 + 20), ay = DBG_F32(TBL(0) + off8 + 24);
        float bx = DBG_F32(TBL(1) + off8 + 20), by = DBG_F32(TBL(1) + off8 + 24);
        float cx = DBG_F32(TBL(2) + off8 + 20), cy = DBG_F32(TBL(2) + off8 + 24);
        float sum = (ax - bx) * (ax - bx);

        sum = (ay - by) * (ay - by) + sum;
        sum = (cx - bx) * (cx - bx) + sum;
        sum = (cy - by) * (cy - by) + sum;
        sum = (ax - cx) * (ax - cx) + sum;
        sum = (ay - cy) * (ay - cy) + sum;
        DBG_I32(DBG_U32(MB_PAGE + 228) + 28) = 1;
        if (!(BITS(0x41100000u) <= sum)) blink = 1; /* a tiny triangle: draw its edges as wide marks */
    }
    glide5(FN_GR_ALPHA_COMBINE, 3, 0, 0, 2, 1);
    DBG_I32(DBG_U32(MB_PAGE + 228) + 4) = 1;
    glide5(FN_GR_COLOR_COMBINE, 3, 3, 1, 2, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR, 0xFF7F7F7Fu, 0, 0, 0);

    for (k = 0; k < 7; k++) {
        gaddr t0 = TBL(k), t1 = TBL(k + 1), t2 = TBL(k + 2);
        int32_t kind;
        edge_t e;
        float a, b, c, d;

        colour_a = colour_b = colour_c = 0xFF7F7F7Fu;
        if (DBG_U32(t0 + off4) == 0) continue;
        if (DBG_U32(t1 + off4) == 0) continue;
        if (DBG_U32(t2 + off4) == 0) continue;
        kind = (int8_t)GVAR(uint8_t, t2 + 13);
        if (kind >= 3) kind = kind % 3;
        switch (kind) {
        case -3: colour_a = colour_b = colour_c = 0xFFFFFFFFu; break;
        case -2:
        case -1: continue;
        case 0: colour_a = 0xFF0000FFu; colour_b = 0xFF00FF00u; colour_c = 0xFF00FFFFu; break;
        case 1: colour_a = 0xFF00FF00u; colour_b = 0xFF00FFFFu; colour_c = 0xFF0000FFu; break;
        case 2: colour_a = 0xFF00FFFFu; colour_b = 0xFF0000FFu; colour_c = 0xFF00FF00u; break;
        default: break;
        }
        gdl_call_i4(FN_GR_CONSTANT_COLOR, colour_c, 0, 0, 0);

        /* edge 0 -> 1 */
        e = edge_points(DBG_F32(t0 + off8 + 20) + offx, DBG_F32(t0 + off8 + 24) + offy,
                        DBG_F32(t1 + off8 + 20) + offx, DBG_F32(t1 + off8 + 24) + offy, pagesx, pagesy);
        F(184) = e.ax; F(188) = e.cy; F(264) = e.bx; F(268) = e.dy;
        a = e.ax + e.f20; b = e.bx + e.f20; c = e.dy + e.f21; d = e.cy + e.f21;
        F(224) = a; F(304) = b; F(308) = c; F(228) = d;
        if (blink) {
            F(268) = e.dy + BITS(0x41700000u);
            F(308) = c + BITS(0x41700000u);
            F(224) = a + BITS(0x40000000u);
            F(304) = b + BITS(0x40000000u);
        }
        tri(V5, V4, V7);
        tri(V4, V6, V7);
        gdl_call_i4(FN_MB_COLOR01, colour_b, colour_a, 0, 0);

        /* edge 1 -> 2 */
        e = edge_points(DBG_F32(t1 + off8 + 20) + offx, DBG_F32(t1 + off8 + 24) + offy,
                        DBG_F32(t2 + off8 + 20) + offx, DBG_F32(t2 + off8 + 24) + offy, pagesx, pagesy);
        F(184) = e.ax; F(188) = e.cy; F(264) = e.bx; F(268) = e.dy;
        a = e.ax + e.f20; d = e.cy + e.f21; b = e.bx + e.f20; c = e.dy + e.f21;
        F(224) = a; F(228) = d; F(304) = b; F(308) = c;
        if (blink) {
            float t_dy = e.dy - BITS(0x41200000u), t_c = c - BITS(0x41200000u), t_bx = e.bx - BITS(0x41200000u);
            float t_b = b - BITS(0x41200000u), t_a = a - BITS(0x40400000u);

            F(268) = t_dy; F(308) = t_c;
            F(264) = t_bx; F(304) = t_b; F(224) = t_a;
            F(304) = t_b - BITS(0x40400000u);
        }
        tri(V5, V4, V7);
        tri(V4, V6, V7);
        gdl_call_i4(FN_MB_COLOR01, colour_a, colour_c, 0, 0);

        /* edge 2 -> 0 */
        e = edge_points(DBG_F32(t2 + off8 + 20) + offx, DBG_F32(t2 + off8 + 24) + offy,
                        DBG_F32(t0 + off8 + 20) + offx, DBG_F32(t0 + off8 + 24) + offy, pagesx, pagesy);
        F(184) = e.ax; F(188) = e.cy; F(264) = e.bx; F(268) = e.dy;
        a = e.ax + e.f20; d = e.cy + e.f21; b = e.bx + e.f20; c = e.dy + e.f21;
        F(224) = a; F(228) = d; F(304) = b; F(308) = c;
        if (blink) {
            float t_dy = e.dy - BITS(0x41200000u), t_c = c - BITS(0x41200000u), t_bx = e.bx + BITS(0x41200000u);
            float t_b = b + BITS(0x41200000u), t_a = a - BITS(0x40400000u);

            F(268) = t_dy; F(308) = t_c;
            F(264) = t_bx; F(304) = t_b; F(224) = t_a;
            F(304) = t_b - BITS(0x40400000u);
        }
        tri(V5, V4, V7);
        tri(V4, V6, V7);
    }

    combine(3, 4, 1, 2, 0, 3, 8, 1, 1, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR, 0xFFFFFFFFu, 0, 0, 0);
    gdl_call_i4(FN_GR_DEPTH_FUNC, DBG_U32(DBG_U32(MB_VIEW_PTR) + 208), 0, 0, 0);
    gdl_guest_frame_release();
#undef F
#undef W
}
