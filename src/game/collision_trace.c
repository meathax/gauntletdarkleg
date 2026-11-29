/* Core of the world trace: stepping through the level's collision grid. */
#include "gdl_fp.h"
#include "collision.h"
#include "math/gdl_math.h"
#include "math/gdl_fpx.h"
#include "engine/mb_assets.h"

#define FN_COLL_FATAL_ERROR 0x800C486Cu /* void FatalError(const char *msg) */
#define STR_GRID_ERROR 0x8012E3E8u      /* "GRID ERROR" */

/* 0x80076DD4
 * Advance (*col, *row) to the next cell of the level grid that a swept
 * segment touches.  The segment runs from G_LGRID_FROM to G_LGRID_TO with
 * `slope` (rise in v per unit of u) and a half width; `steep` is 0 for a
 * segment along v only, which then moves by the sign of `dv`.  First the
 * neighbouring row in the direction of travel is tried, if the band of the
 * segment inside the current column still reaches it; otherwise the next
 * column is entered, at the row where the band starts in it.  Returns 1 with
 * the new cell stored, 0 when the segment ends or leaves the grid (nothing
 * is stored then).  A negative column after the step is reported with
 * FatalError("GRID ERROR") after the row is stored, and 1 is returned. */
int32_t CollisionGridCheck(int32_t *pcol, int32_t *prow, float steep, float dv, float slope, float half_width)
{
    FX_DECL(fx);
    const uint8_t *hdr = GPTR(const uint8_t, G_WORLD_BOUNDS);
    int32_t col = *pcol, row = *prow, up, r;
    float w, v, edge, lim;

    if (FX_EQ(fx, 0x80076DFCu, steep, 0.0f)) {
        if (FX_LE(fx, 0x80076E08u, 0.0f, dv)) {
            up = 1;
            row = row + 1;
            w = half_width;
        } else {
            row = row - 1;
            up = 0;
            w = FX_NEG(half_width);
        }
        v = dv;
        edge = FX_MADD(fx, 0x80076E50u, FX_CVT_S_W(fx, 0x80076E48u, col + 1), *(const float *)(hdr + 0x44),
                       GVAR(float, G_LGRID_ORIGIN_U));
    } else {
        if (FX_LE(fx, 0x80076E54u, 0.0f, slope)) {
            up = 1;
            row = row + 1;
            w = half_width;
        } else {
            row = row - 1;
            up = 0;
            w = FX_NEG(half_width);
        }
        edge = FX_MADD(fx, 0x80076E9Cu, FX_CVT_S_W(fx, 0x80076E84u, col + 1), *(const float *)(hdr + 0x44),
                       GVAR(float, G_LGRID_ORIGIN_U));
        v = FX_MUL(fx, 0x80076EA4u, FX_SUB(fx, 0x80076EA0u, edge, GVAR(float, G_LGRID_FROM_U)), slope);
    }
    if (!(row < 0) && row < *(const int32_t *)(hdr + 0x50)) {
        float ww = FX_ADD(fx, 0x80076EC8u, w, w);
        lim = FX_ADD(fx, 0x80076ED4u, GVAR(float, G_LGRID_FROM_V), v);
        lim = FX_ADD(fx, 0x80076EDCu, lim, ww);
        if (up) {
            float end = GVAR(float, G_LGRID_TO_V);
            if (!FX_LE(fx, 0x80076EF0u, lim, end))
                lim = end;
            lim = FX_SUB(fx, 0x80076EF8u, lim, GVAR(float, G_LGRID_ORIGIN_V));
            r = FX_TRUNC_W(fx, 0x80076F04u, FX_MUL(fx, 0x80076F00u, lim, *(const float *)(hdr + 0x48)));
            if (!(r < row)) {
                *prow = row;
                FX_RETURN(fx, 1);
            }
        } else {
            float end = GVAR(float, G_LGRID_TO_V);
            if (!FX_LE(fx, 0x80076F30u, end, lim))
                lim = end;
            lim = FX_SUB(fx, 0x80076F38u, lim, GVAR(float, G_LGRID_ORIGIN_V));
            r = FX_TRUNC_W(fx, 0x80076F44u, FX_MUL(fx, 0x80076F40u, lim, *(const float *)(hdr + 0x48)));
            if (!(row < r)) {
                *prow = row;
                FX_RETURN(fx, 1);
            }
        }
    }
    if (FX_LT(fx, 0x80076F58u, GVAR(float, G_LGRID_TO_U), edge))
        FX_RETURN(fx, 0);
    col = col + 1;
    if (!(col < *(const int32_t *)(hdr + 0x4C)))
        FX_RETURN(fx, 0);
    {
        float start = GVAR(float, G_LGRID_FROM_V);
        if (!FX_EQ(fx, 0x80076F84u, steep, 0.0f)) {
            float hw2 = FX_ADD(fx, 0x80076F90u, half_width, half_width);
            float from_u = GVAR(float, G_LGRID_FROM_U);
            if (!FX_LT(fx, 0x80076FA0u, FX_SUB(fx, 0x80076F9Cu, edge, from_u), hw2)) {
                float e2 = FX_ADD(fx, 0x80076FB0u, edge, *(const float *)(hdr + 0x44));
                float d = FX_SUB(fx, 0x80076FB8u, e2, FX_ADD(fx, 0x80076FB4u, from_u, hw2));
                if (FX_LT(fx, 0x80076FBCu, 0.0f, d))
                    start = FX_MADD(fx, 0x80076FD0u, d, slope, GVAR(float, G_LGRID_FROM_V));
            }
        }
        lim = start;
    }
    if (up) {
        if (FX_LT(fx, 0x80076FE4u, GVAR(float, G_LGRID_TO_V), lim))
            lim = GVAR(float, G_LGRID_TO_V);
    } else {
        if (FX_LT(fx, 0x80076FFCu, lim, GVAR(float, G_LGRID_TO_V)))
            lim = GVAR(float, G_LGRID_TO_V);
    }
    lim = FX_SUB(fx, 0x80077018u, lim, GVAR(float, G_LGRID_ORIGIN_V));
    r = FX_TRUNC_W(fx, 0x8007702Cu, FX_MUL(fx, 0x80077024u, lim, *(const float *)(hdr + 0x48)));
    if (!(r < *(const int32_t *)(hdr + 0x50)))
        FX_RETURN(fx, 0);
    if (r < 0)
        FX_RETURN(fx, 0);
    *pcol = col;
    *prow = r;
    if (col < 0) {
        FX_SYNC(fx);
        gdl_call_i4(FN_COLL_FATAL_ERROR, STR_GRID_ERROR, gdl_guest(prow), (uint32_t)r, (uint32_t)col);
    }
    FX_RETURN(fx, 1);
}

/* 0x80078D74
 * Swept-sphere test of the trace in progress (G_COLL_TRACE_FROM to G_COLL_TRACE_TO) against one
 * triangle.  Both ends are turned into the triangle's plane frame (VecAlignFromNormal: y is the
 * height above the plane, x and z lie in it; the triangle is (0,0), (x1,z1), (x2,z2)).  Returns -1
 * for a miss, otherwise the squared distance in the plane between the trace and the triangle (0 when
 * the point where the trace meets the plane lies inside it, or, for a trace that stays on one side of
 * the plane, when it ends over a corner region) and, if `hit` is given, the closest point on the
 * triangle in world coordinates.  A trace that rises from the plane (start below the plane, or the
 * start lower than the end) misses; one that stays farther than `radius` from the plane misses. */
float CollSweepSphereTri(const CollTri *tri, float *hit, float radius)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    FX_DECL(fx);
    float a[3], p1[3], p2[3], best[3], t[3];
    float hx = 0.0f, hz = 0.0f, dist = 0.0f, r2, nr;
    float x1, z1, x2, z2, c;
    int32_t inside;

    a[0] = FX_SUB(fx, 0x80078DC0u, GVAR(float, G_COLL_TRACE_FROM), tri->origin[0]);
    a[1] = FX_SUB(fx, 0x80078DD8u, GVAR(float, G_COLL_TRACE_FROM + 4), tri->origin[1]);
    a[2] = FX_SUB(fx, 0x80078DF8u, GVAR(float, G_COLL_TRACE_FROM + 8), tri->origin[2]);
    FX_SYNC(fx);
    VecAlignFromNormal(a, p1, tri->normal, tri->k);
    if (FX_LT(fx, 0x80078E20u, p1[1], 0.0f))
        FX_RETURN(fx, -1.0f);
    a[0] = FX_SUB(fx, 0x80078E34u, GVAR(float, G_COLL_TRACE_TO), tri->origin[0]);
    a[1] = FX_SUB(fx, 0x80078E48u, GVAR(float, G_COLL_TRACE_TO + 4), tri->origin[1]);
    a[2] = FX_SUB(fx, 0x80078E58u, GVAR(float, G_COLL_TRACE_TO + 8), tri->origin[2]);
    FX_SYNC(fx);
    VecAlignFromNormal(a, p2, tri->normal, tri->k);
    if (FX_LT(fx, 0x80078E7Cu, p1[1], p2[1]))
        FX_RETURN(fx, -1.0f);
    {
        /* both ends above the plane, or both below: the segment does not cross it (r2 is formed in the delay slot
         * of the first test) */
        int above1 = FX_LT(fx, 0x80078E88u, 0.0f, p1[1]);
        int one_side;

        r2 = FX_MUL(fx, 0x80078E90u, radius, radius);
        one_side = (above1 && FX_LT(fx, 0x80078E94u, 0.0f, p2[1])) ||
                   (FX_LT(fx, 0x80078EA0u, p1[1], 0.0f) && FX_LT(fx, 0x80078EACu, p2[1], 0.0f));
        if (one_side) {
            if (FX_LT(fx, 0x80078EBCu, radius, p1[1]) && FX_LT(fx, 0x80078ECCu, radius, p2[1]))
                FX_RETURN(fx, -1.0f);
            nr = FX_NEG(radius);
            inside = 0;
            if (FX_LT(fx, 0x80078EDCu, p1[1], nr) && FX_LT(fx, 0x80078EECu, p2[1], nr))
                FX_RETURN(fx, -1.0f);
        } else {
            float dx = FX_SUB(fx, 0x80078F08u, p2[0], p1[0]);
            float dz = FX_SUB(fx, 0x80078F14u, p2[2], p1[2]);
            float len;

            inside = 1;
            FX_SYNC(fx);
            len = ApproxLength2D(dx, dz);
            if (FX_LT(fx, 0x80078F30u, gdl_bits_float(0x3A83126Fu) /* 0.001 */, len)) {
                float ya = FX_ABS(p1[1]);
                float yb = FX_ABS(p2[1]);
                float sum = FX_ADD(fx, 0x80078F4Cu, ya, yb);

                if (FX_EQ(fx, 0x80078F54u, sum, 0.0f)) {
                    inside = 0;
                } else {
                    float f = FX_DIV(fx, 0x80078F5Cu, ya, sum);

                    hx = FX_MADD(fx, 0x80078F70u, dx, f, p1[0]);
                    hz = FX_MADD(fx, 0x80078F78u, dz, f, p1[2]);
                }
            } else {
                hx = p1[0];
                hz = p1[2];
            }
        }
    }
    x1 = FX_MUL(fx, 0x80078F98u, FX_CVT_S_W(fx, 0x80078F94u, (int32_t)tri->x1), gdl_bits_float(0x3C800000u)); /* 1 / 64 */
    z1 = FX_MUL(fx, 0x80078FA8u, FX_CVT_S_W(fx, 0x80078FA4u, (int32_t)tri->z1), gdl_bits_float(0x3C800000u));
    x2 = FX_MUL(fx, 0x80078FB8u, FX_CVT_S_W(fx, 0x80078FB4u, (int32_t)tri->x2), gdl_bits_float(0x3C800000u));
    z2 = FX_MUL(fx, 0x80078FCCu, FX_CVT_S_W(fx, 0x80078FC4u, (int32_t)tri->z2), gdl_bits_float(0x3C800000u));
    if (inside) {
        /* the trace meets the plane at (hx, hz): outside an edge, the nearest point of that edge */
        float ex, ez;

        c = FX_MSUB(fx, 0x80078FD8u, x1, hz, FX_MUL(fx, 0x80078FD0u, z1, hx));
        inside = 1;
        if (FX_LT(fx, 0x80078FDCu, 0.0f, c)) {
            FX_SYNC(fx);
            dist = SegmentFlatEdgeDistSq(p1, p2, best, 0.0f, 0.0f, x1, z1, 1);
            inside = 0;
        }
        ex = FX_SUB(fx, 0x80079014u, x2, x1);
        ez = FX_SUB(fx, 0x80079018u, z2, z1);
        {
            float u = FX_SUB(fx, 0x8007901Cu, hx, x1);
            float v = FX_SUB(fx, 0x80079020u, hz, z1);

            c = FX_MSUB(fx, 0x80079028u, ex, v, FX_MUL(fx, 0x80079024u, ez, u));
        }
        if (FX_LT(fx, 0x8007902Cu, 0.0f, c)) {
            float d;

            FX_SYNC(fx);
            d = SegmentFlatEdgeDistSq(p1, p2, t, x1, z1, x2, z2, 1);
            if (inside || FX_LT(fx, 0x80079064u, d, dist)) {
                best[0] = t[0]; best[1] = t[1]; best[2] = t[2];
                dist = d;
            }
            inside = 0;
        }
        {
            float u = FX_SUB(fx, 0x80079090u, hx, x2);
            float v = FX_SUB(fx, 0x80079094u, hz, z2);

            c = FX_MUL(fx, 0x8007909Cu, -z2, u);
            c = FX_MSUB(fx, 0x800790A8u, -x2, v, c);
        }
        if (FX_LT(fx, 0x800790ACu, 0.0f, c)) {
            float d;

            FX_SYNC(fx);
            d = SegmentFlatEdgeDistSq(p1, p2, t, 0.0f, 0.0f, x2, z2, 1);
            if (inside || FX_LT(fx, 0x800790E4u, d, dist)) {
                best[0] = t[0]; best[1] = t[1]; best[2] = t[2];
                dist = d;
            }
            inside = 0;
        }
        if (inside) {
            best[0] = hx;
            best[1] = 0.0f;
            best[2] = hz;
            goto finish;
        }
    } else {
        /* the segment stays on one side: which ends are outside which edges (bit 1 = the end with the
         * larger |y| is the second, bit 2 = the first, both when equal); the edge vectors of the second edge
         * are formed once, when that edge is reached */
        int32_t first_ok = 1, second_ok = 1, flags;
        float ex, ez;

        if (FX_LT(fx, 0x8007913Cu, FX_ABS(p1[1]), FX_ABS(p2[1]))) {
            flags = 1;
        } else {
            flags = 2;
            if (FX_EQ(fx, 0x80079158u, p1[1], p2[1]))
                flags = 3;
        }
        for (;;) {
            c = FX_MSUB(fx, 0x80079178u, x1, p1[2], FX_MUL(fx, 0x80079168u, z1, p1[0]));
            if (FX_LT(fx, 0x8007917Cu, 0.0f, c)) {
                first_ok = 0;
                if ((flags & 2) == 0)
                    break;
            }
            c = FX_MSUB(fx, 0x80079194u, x1, p2[2], FX_MUL(fx, 0x80079190u, z1, p2[0]));
            if (FX_LT(fx, 0x80079198u, 0.0f, c)) {
                second_ok = 0;
                if ((flags & 1) == 0)
                    break;
            }
            ex = FX_SUB(fx, 0x800791ACu, x2, x1);
            ez = FX_SUB(fx, 0x800791B0u, z2, z1);
            {
                float u = FX_SUB(fx, 0x800791B4u, p1[0], x1);
                float v = FX_SUB(fx, 0x800791B8u, p1[2], z1);

                c = FX_MSUB(fx, 0x800791C0u, ex, v, FX_MUL(fx, 0x800791BCu, ez, u));
            }
            if (FX_LT(fx, 0x800791C4u, 0.0f, c)) {
                first_ok = 0;
                if ((flags & 2) == 0)
                    break;
            }
            {
                float u = FX_SUB(fx, 0x800791D8u, p2[0], x1);
                float v = FX_SUB(fx, 0x800791DCu, p2[2], z1);

                c = FX_MSUB(fx, 0x800791E4u, ex, v, FX_MUL(fx, 0x800791E0u, ez, u));
            }
            if (FX_LT(fx, 0x800791E8u, 0.0f, c)) {
                second_ok = 0;
                if ((flags & 1) == 0)
                    break;
            }
            {
                float u = FX_SUB(fx, 0x800791FCu, p1[0], x2);
                float v = FX_SUB(fx, 0x80079200u, p1[2], z2);

                c = FX_MUL(fx, 0x80079208u, -z2, u);
                c = FX_MSUB(fx, 0x80079210u, -x2, v, c);
            }
            if (FX_LT(fx, 0x80079214u, 0.0f, c)) {
                first_ok = 0;
                if ((flags & 2) == 0)
                    break;
            }
            {
                float u = FX_SUB(fx, 0x80079228u, p2[0], x2);
                float v = FX_SUB(fx, 0x8007922Cu, p2[2], z2);

                c = FX_MUL(fx, 0x80079230u, -z2, u);
                c = FX_MSUB(fx, 0x80079234u, -x2, v, c);
            }
            if (!FX_LE(fx, 0x80079238u, c, 0.0f))
                second_ok = 0;
            break;
        }
        if (first_ok && (flags & 1)) {
            best[0] = p1[0];
            best[1] = 0.0f;
            best[2] = p1[2];
            goto finish;
        }
        if (second_ok && (flags & 2)) {
            best[0] = p2[0];
            best[1] = 0.0f;
            best[2] = p2[2];
            goto finish;
        }
        FX_SYNC(fx);
        dist = SegmentFlatEdgeDistSq(p1, p2, best, 0.0f, 0.0f, x1, z1, 0);
        {
            float d = SegmentFlatEdgeDistSq(p1, p2, t, x1, z1, x2, z2, 0);

            if (FX_LT(fx, 0x800792F0u, d, dist)) {
                best[0] = t[0]; best[1] = t[1]; best[2] = t[2];
                dist = d;
            }
            FX_SYNC(fx);
            d = SegmentFlatEdgeDistSq(p1, p2, t, 0.0f, 0.0f, x2, z2, 0);
            if (FX_LT(fx, 0x8007933Cu, d, dist)) {
                best[0] = t[0]; best[1] = t[1]; best[2] = t[2];
                dist = d;
            }
        }
    }
    if (FX_LT(fx, 0x80079364u, r2, dist))
        FX_RETURN(fx, -1.0f);
finish:
    if (hit != 0) {
        FX_SYNC(fx);
        VecAlignToNormal(best[0], best[1], best[2], hit, tri->normal, tri->k);
        hit[0] = FX_ADD(fx, 0x800793ACu, hit[0], tri->origin[0]);
        hit[1] = FX_ADD(fx, 0x800793BCu, hit[1], tri->origin[1]);
        hit[2] = FX_ADD(fx, 0x800793CCu, hit[2], tri->origin[2]);
    }
    FX_RETURN(fx, dist);
}

/* 0x80076660
 * Test `count` triangles of the level's triangle table against the trace in
 * progress and keep the best hit.  The triangles are base + i, or base +
 * indices[i] when `indices` (int16) is given.  Each triangle is tested once
 * per trace: its byte in the mark array (level header +0x58) is compared
 * with G_COLL_MARK and set to it.  Unless `unfiltered`, a triangle is skipped
 * when its normal.y is outside [G_COLL_TRACE_MIN_NY, G_COLL_TRACE_MAX_NY] or
 * its height range [min_y, max_y] misses [lo, hi].
 *   - With bit 0x20 of G_COLL_TRACE_MASK the test is CollTraceCrossesTri and
 *     the first triangle crossed ends the search: 0 is returned and the
 *     triangle and crossing point are stored.
 *   - Otherwise 0x80078D74 gives a value >= 0 for a hit.  The hit is scored by
 *     its squared distance from G_COLL_TRACE_FROM, or by value * 10000 when
 *     bit 0x10 of the mask is set and the value is not 0; the score of a
 *     surface nearly parallel to G_COLL_TRACE_DIR (|dot| < 0.25) is reduced
 *     by 5%.  The lowest score wins: it is returned, and the triangle
 *     (*out_tri) and hit point (*out_hit) are stored when given.
 * Returns -1 when nothing is hit. */
float CollTraceTriList(int32_t base, int32_t count, float radius, gaddr out_tri, gaddr indices, gaddr out_hit,
                       int32_t lo, int32_t hi, int32_t unfiltered)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const uint8_t *hdr = GPTR(const uint8_t, G_WORLD_BOUNDS);
    FX_DECL(fx);
    gaddr stack_mark = gdl_guest_stack_save();
    gaddr hitbuf = gdl_guest_alloca(16);
    float *hit = GPTR(float, hitbuf);
    float best = gdl_bits_float(0x6258D727u), result = -1.0f;
    int32_t i;

    for (i = 0; i < count; i++) {
        int32_t idx = indices != 0 ? base + GPTR(int16_t, indices)[i] : base + i;
        int8_t *mark = GPTR(int8_t, *(const gaddr *)(hdr + 0x58) + (uint32_t)idx);
        gaddr tri_addr;
        const CollTri *tri;
        float v;

        if (*mark == GVAR(int8_t, G_COLL_MARK))
            continue;
        *mark = GVAR(int8_t, G_COLL_MARK);
        tri_addr = *(const gaddr *)(hdr + 4) + (uint32_t)idx * 0x28u;
        tri = GPTR(const CollTri, tri_addr);
        if (unfiltered == 0) {
            float ny = tri->normal[1];
            if (FX_LT(fx, 0x8007675Cu, ny, GVAR(float, G_COLL_TRACE_MIN_NY)))
                continue;
            if (FX_LT(fx, 0x8007676Cu, GVAR(float, G_COLL_TRACE_MAX_NY), ny))
                continue;
            if (tri->max_y < lo)
                continue;
            if (hi < tri->min_y)
                continue;
        }
        FX_SYNC(fx);
        if (GVAR(uint32_t, G_COLL_TRACE_MASK) & 0x20) {
            v = CollTraceCrossesTri(tri, hitbuf) != 0 ? 0.0f : -1.0f;
        } else {
            v = CollSweepSphereTri(tri, hit, radius);
        }
        if (!FX_LE(fx, 0x800767E0u, 0.0f, v))
            continue;
        if (GVAR(uint32_t, G_COLL_TRACE_MASK) & 0x20) {
            result = v;
            if (out_tri != 0)
                GVAR(gaddr, out_tri) = tri_addr;
            if (out_hit != 0) {
                GPTR(float, out_hit)[0] = hit[0];
                GPTR(float, out_hit)[1] = hit[1];
                GPTR(float, out_hit)[2] = hit[2];
            }
            gdl_guest_stack_restore(stack_mark);
            FX_RETURN(fx, result);
        } else {
            const float *from = GPTR(float, G_COLL_TRACE_FROM);
            const float *dir = GPTR(float, G_COLL_TRACE_DIR);
            float score, dot;

            if ((GVAR(uint32_t, G_COLL_TRACE_MASK) & 0x10) && !FX_EQ(fx, 0x80076834u, v, 0.0f)) {
                score = FX_MUL(fx, 0x80076850u, v, 10000.0f);
            } else {
                float dx = FX_SUB(fx, 0x8007685Cu, hit[0], from[0]);
                float dy = FX_SUB(fx, 0x80076868u, hit[1], from[1]);
                float dz = FX_SUB(fx, 0x80076874u, hit[2], from[2]);
                score = FX_MADD(fx, 0x80076888u, dx, dx, FX_MUL(fx, 0x80076878u, dy, dy));
                score = FX_MADD(fx, 0x8007688Cu, dz, dz, score);
            }
            dot = FX_MUL(fx, 0x800768A0u, dir[1], tri->normal[1]);
            dot = FX_MADD(fx, 0x800768B0u, dir[0], tri->normal[0], dot);
            dot = FX_MADD(fx, 0x800768B4u, dir[2], tri->normal[2], dot);
            if (FX_LT(fx, 0x800768B8u, dot, 0.0f))
                dot = FX_NEG(dot);
            if (FX_LT(fx, 0x800768CCu, dot, 0.25f))
                score = FX_MUL(fx, 0x800768E4u, score, gdl_bits_float(0x3F733333u)); /* 0.95 */
            if (FX_LT(fx, 0x800768E8u, score, best)) {
                best = score;
                result = best;
                if (out_tri != 0)
                    GVAR(gaddr, out_tri) = tri_addr;
                if (out_hit != 0) {
                    GPTR(float, out_hit)[0] = hit[0];
                    GPTR(float, out_hit)[1] = hit[1];
                    GPTR(float, out_hit)[2] = hit[2];
                }
            }
        }
    }
    gdl_guest_stack_restore(stack_mark);
    FX_RETURN(fx, result);
}

/* 0x8007697C
 * Test the trace in progress against the triangles `indices[0..count)` of one object of the level (a
 * moving or static piece of collision geometry; `obj` is its record: +0x10 flags, +0x1C position, +0x28 node,
 * +0x30 radius, +0x38 first triangle, < 0 for none).  The object is skipped when the trace line, widened
 * by `radius` and the object's radius, misses its position.  The trace ends are moved into the object's
 * frame (G_COLL_TRACE_FROM / _TO: its world matrix with flag 0x1000000, the node matrix with 0x1000 and 1
 * clear, the node offset with 0x1000 and 1 set, unchanged otherwise), the height range of the trace is
 * scaled by the frame and by 64 (the unit of the triangle heights) and CollTraceTriList is run.  A hit
 * closer than the best so far is kept: in G_TRACE_OBJ_HIT (flag 0x200 objects) or in G_TRACE_BEST_* with the
 * object, the triangle and its index (triangle number within the table, 0x28 bytes each). */
void CollTraceObject(gaddr obj, float radius, int32_t count, gaddr indices)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    float mat[12];
    gaddr posb, trib;
    float *pos;
    float px, py, pz, d0, d1, d2, t, reach, v, scale_lo, scale_hi;
    uint32_t flags;
    gaddr node, mark;
    FX_DECL(fx);

    if ((int32_t)GVAR(uint32_t, obj + 0x38) < 0)
        return;
    mark = gdl_guest_stack_save();
    posb = gdl_guest_alloca(16);
    trib = posb + 12;
    pos = GPTR(float, posb);
    if ((GVAR(uint32_t, obj + 0x10) & 0x1000000u) != 0) {
        FX_SYNC(fx);
        MBNodeWorldMatrix(GVAR(gaddr, obj + 0x28), mat, 0);
        if ((GVAR(uint32_t, obj + 0x10) & 0x1000000u) != 0) {
            pos[0] = mat[9];
            pos[1] = mat[10];
            pos[2] = mat[11];
            goto have_pos;
        }
    }
    if ((GVAR(uint32_t, obj + 0x10) & 0x1000u) != 0) {
        pos[0] = GVAR(float, GVAR(gaddr, obj + 0x28) + 0x60);
        pos[1] = GVAR(float, GVAR(gaddr, obj + 0x28) + 0x64);
        pos[2] = GVAR(float, GVAR(gaddr, obj + 0x28) + 0x68);
    } else {
        pos[0] = GVAR(float, obj + 0x1C);
        pos[1] = GVAR(float, obj + 0x20);
        pos[2] = GVAR(float, obj + 0x24);
    }
have_pos:
    px = GVAR(float, G_TRACE_LINE_P0);
    py = GVAR(float, G_TRACE_LINE_P0 + 4);
    pz = GVAR(float, G_TRACE_LINE_P0 + 8);
    d0 = GVAR(float, G_TRACE_LINE_DIR);
    d1 = GVAR(float, G_TRACE_LINE_DIR + 4);
    d2 = GVAR(float, G_TRACE_LINE_DIR + 8);
    /* closest point of the trace line to the object's position, then the squared distance to it */
    {
        float e0 = FX_SUB(fx, 0x80076A5Cu, pos[0], px);
        float e1 = FX_SUB(fx, 0x80076A78u, pos[1], py);
        float e2, cx, cy, cz;

        t = FX_MUL(fx, 0x80076A88u, e1, d1);
        e2 = FX_SUB(fx, 0x80076A8Cu, pos[2], pz);
        t = FX_MADD(fx, 0x80076A98u, e0, d0, t);
        t = FX_MADD(fx, 0x80076A9Cu, e2, d2, t);
        cx = FX_SUB(fx, 0x80076AA4u, pos[0], FX_MADD(fx, 0x80076AA0u, d0, t, px));
        cy = FX_SUB(fx, 0x80076AACu, pos[1], FX_MADD(fx, 0x80076AA8u, d1, t, py));
        cz = FX_SUB(fx, 0x80076ABCu, pos[2], FX_MADD(fx, 0x80076AB8u, d2, t, pz));
        v = FX_MUL(fx, 0x80076ADCu, cy, cy);
        reach = FX_ADD(fx, 0x80076AE0u, GVAR(float, obj + 0x30), radius);
        reach = FX_MUL(fx, 0x80076AE4u, reach, reach);
        v = FX_MADD(fx, 0x80076AE8u, cx, cx, v);
        v = FX_MADD(fx, 0x80076AECu, cz, cz, v);
    }
    if (!FX_LT(fx, 0x80076AF0u, v, reach))
        goto out;
    flags = GVAR(uint32_t, obj + 0x10);
    node = GVAR(gaddr, obj + 0x28);
    if ((flags & 0x1000000u) != 0 || ((flags & 0x1000u) != 0 && (flags & 1u) == 0)) {
        /* through a matrix: the world matrix, or the node matrix at node + 0x3C (both paths share the tail) */
        const float *m = (flags & 0x1000000u) != 0 ? mat : GPTR(const float, node + 0x3C);
        float m10, m4;

        FX_SYNC(fx);
        MatInverseTransformPoint(GPTR(float, G_TRACE_LINE_P0), GPTR(float, G_COLL_TRACE_FROM), m);
        MatInverseTransformPoint(GPTR(float, G_TRACE_LINE_P1), GPTR(float, G_COLL_TRACE_TO), m);
        m10 = m[10];
        scale_lo = FX_SUB(fx, (flags & 0x1000000u) != 0 ? 0x80076B50u : 0x80076BA4u, GVAR(float, G_TRACE_Y_MAX), m10);
        m4 = m[4];
        scale_hi = FX_SUB(fx, 0x80076BB4u, GVAR(float, G_TRACE_Y_MIN), m10);
        scale_lo = FX_MUL(fx, 0x80076BB8u, scale_lo, m4);
        scale_hi = FX_MUL(fx, 0x80076BC0u, scale_hi, m4);
    } else if ((flags & 0x1000u) != 0) {
        /* the node offset (stores between the subtractions, as the original) */
        GVAR(float, G_COLL_TRACE_FROM) = FX_SUB(fx, 0x80076BC8u, px, GVAR(float, node + 0x60));
        GVAR(float, G_COLL_TRACE_FROM + 4) = FX_SUB(fx, 0x80076BD4u, py, GVAR(float, node + 0x64));
        GVAR(float, G_COLL_TRACE_FROM + 8) = FX_SUB(fx, 0x80076BE4u, pz, GVAR(float, node + 0x68));
        GVAR(float, G_COLL_TRACE_TO) = FX_SUB(fx, 0x80076BF8u, GVAR(float, G_TRACE_LINE_P1), GVAR(float, node + 0x60));
        GVAR(float, G_COLL_TRACE_TO + 4) = FX_SUB(fx, 0x80076C10u, GVAR(float, G_TRACE_LINE_P1 + 4), GVAR(float, node + 0x64));
        GVAR(float, G_COLL_TRACE_TO + 8) = FX_SUB(fx, 0x80076C24u, GVAR(float, G_TRACE_LINE_P1 + 8), GVAR(float, node + 0x68));
        scale_lo = FX_SUB(fx, 0x80076C38u, GVAR(float, G_TRACE_Y_MAX), GVAR(float, node + 0x64));
        scale_hi = FX_SUB(fx, 0x80076C48u, GVAR(float, G_TRACE_Y_MIN), GVAR(float, node + 0x64));
    } else {
        scale_lo = GVAR(float, G_TRACE_Y_MAX);
        scale_hi = GVAR(float, G_TRACE_Y_MIN);
        GVAR(float, G_COLL_TRACE_FROM) = GVAR(float, G_TRACE_LINE_P0);
        GVAR(float, G_COLL_TRACE_FROM + 4) = GVAR(float, G_TRACE_LINE_P0 + 4);
        GVAR(float, G_COLL_TRACE_FROM + 8) = GVAR(float, G_TRACE_LINE_P0 + 8);
        GVAR(float, G_COLL_TRACE_TO) = GVAR(float, G_TRACE_LINE_P1);
        GVAR(float, G_COLL_TRACE_TO + 4) = GVAR(float, G_TRACE_LINE_P1 + 4);
        GVAR(float, G_COLL_TRACE_TO + 8) = GVAR(float, G_TRACE_LINE_P1 + 8);
    }
    {
        float lo = FX_MUL(fx, 0x80076CA0u, scale_lo, 64.0f);
        float hi = FX_MUL(fx, 0x80076CACu, scale_hi, 64.0f);
        int32_t ilo = FX_TRUNC_W(fx, 0x80076CB8u, lo);
        int32_t ihi = FX_TRUNC_W(fx, 0x80076CC0u, hi);

        FX_SYNC(fx);
        v = CollTraceTriList((int32_t)GVAR(uint32_t, obj + 0x38), count, radius, trib, indices, posb, ilo, ihi,
                             (int32_t)(GVAR(uint32_t, obj + 0x10) & 0x40u));
    }
    if (!FX_LE(fx, 0x80076CECu, 0.0f, v))
        goto out;
    if ((GVAR(uint32_t, obj + 0x10) & 0x200u) != 0) {
        if (!FX_LT(fx, 0x80076D10u, v, GVAR(float, G_TRACE_OBJ_HIT + 0xC)))
            goto out;
        GVAR(gaddr, G_TRACE_OBJ_HIT + 0x10) = obj;
        GVAR(float, G_TRACE_OBJ_HIT + 0xC) = v;
        GVAR(float, G_TRACE_OBJ_HIT) = pos[0];
        GVAR(float, G_TRACE_OBJ_HIT + 4) = pos[1];
        GVAR(float, G_TRACE_OBJ_HIT + 8) = pos[2];
    } else {
        int32_t tri;

        if (!FX_LT(fx, 0x80076D48u, v, GVAR(float, G_TRACE_BEST_DIST)))
            goto out;
        GVAR(float, G_TRACE_BEST_DIST) = v;
        tri = GVAR(int32_t, trib);
        GVAR(gaddr, G_TRACE_BEST_OBJ) = obj;
        GVAR(int32_t, G_TRACE_BEST_TRI) = tri;
        GVAR(float, G_TRACE_BEST_POS) = pos[0];
        GVAR(float, G_TRACE_BEST_POS + 8) = pos[2];
        GVAR(float, G_TRACE_BEST_POS + 4) = pos[1];
        GVAR(int32_t, G_TRACE_BEST_TRI_INDEX) = (int32_t)((uint32_t)(tri - GVAR(int32_t, G_WORLD_BOUNDS + 4)) * 0xCCCCCCCDu) >> 3;
    }
out:
    gdl_guest_stack_restore(mark);
    FX_SYNC(fx);
}

/* 0x80077074
 * The world trace: the segment from *from to *to, widened by `radius`, against the level.  The
 * segment is copied to G_TRACE_LINE_P0/P1, ordered by x and clipped to the level grid in the (u, v) =
 * (x, z) plane (G_LGRID_*), the triangle height range goes to G_TRACE_Y_MAX / G_TRACE_Y_MIN and a new mark
 * number is taken.  The grid cells along the segment are then walked (CollisionGridCheck): each cell
 * lists level objects with the triangles of the object that lie in it, and every object whose flags share
 * a bit with `flags` and whose kind byte (its own ORed with its parent's) has no bit of `kind_mask` is traced
 * (CollTraceObject).  Unless the trace mask G_COLL_TRACE_MASK has bit 0x20 and a hit at distance 0 was
 * found, the objects of cell 0 (those that are everywhere) are traced too.  With a non-null `result`:
 * bit 4 of the mask stores the hit surface frame at result + 0 (MatFromNormal of the hit normal turned into
 * world space, two rows normalised), bit 2 the hit point at result + 0x24, and result + 0x30 / +0x34 the
 * distance and the object.  Returns the object hit or 0. */
int32_t CollTrace(gaddr from, gaddr to, gaddr result, uint32_t flags, float radius, int32_t kind_mask)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    FX_DECL(fx);
    const float *f = GPTR(const float, from);
    const float *t = GPTR(const float, to);
    float *dir = GPTR(float, G_TRACE_LINE_DIR);
    float mat[12], slope, du, dv, y0, y1, fu, tu, fv, tv, org_u, org_v;
    int32_t col, row, v, flag;
    gaddr hdr = G_WORLD_BOUNDS;

    GVAR(float, G_TRACE_LINE_P0) = f[0];
    GVAR(float, G_TRACE_LINE_P0 + 4) = f[1];
    GVAR(float, G_TRACE_LINE_P0 + 8) = f[2];
    GVAR(float, G_TRACE_LINE_P1) = t[0];
    GVAR(float, G_TRACE_LINE_P1 + 4) = t[1];
    GVAR(float, G_TRACE_LINE_P1 + 8) = t[2];
    dir[0] = FX_SUB(fx, 0x8007710Cu, t[0], f[0]);
    dir[1] = FX_SUB(fx, 0x80077120u, t[1], f[1]);
    dir[2] = FX_SUB(fx, 0x80077134u, t[2], f[2]);
    FX_SYNC(fx);
    GVAR(float, G_COLL_TRACE_LEN) = VecNormalizeApprox(dir);
    fu = f[0];
    if (FX_LE(fx, 0x80077154u, fu, t[0])) {
        GVAR(float, G_LGRID_FROM_U) = fu;
        GVAR(float, G_LGRID_FROM_V) = f[2];
        GVAR(float, G_LGRID_TO_V) = t[2];
        GVAR(float, G_LGRID_TO_U) = t[0];
    } else {
        GVAR(float, G_LGRID_TO_U) = fu;
        GVAR(float, G_LGRID_TO_V) = f[2];
        GVAR(float, G_LGRID_FROM_V) = t[2];
        GVAR(float, G_LGRID_FROM_U) = t[0];
    }
    v = GVAR(int32_t, hdr + 0x54) + 1;
    GVAR(int32_t, hdr + 0x54) = v;
    if (!(v < 0x100))
        GVAR(int32_t, hdr + 0x54) = 1;
    /* the mark byte is stored after the height compare (in its branch delay slot) */
    flag = FX_LT(fx, 0x800771ECu, f[1], t[1]);
    GVAR(uint8_t, G_COLL_MARK) = GVAR(uint8_t, hdr + 0x54);
    if (flag) {
        y0 = FX_SUB(fx, 0x800771F8u, f[1], radius);
        y1 = FX_ADD(fx, 0x80077204u, t[1], radius);
    } else {
        y0 = FX_SUB(fx, 0x80077208u, t[1], radius);
        y1 = FX_ADD(fx, 0x80077210u, f[1], radius);
    }
    GVAR(float, G_TRACE_Y_MAX) = y0;
    GVAR(float, G_TRACE_Y_MIN) = y1;
    tu = GVAR(float, G_LGRID_TO_U);
    fu = GVAR(float, G_LGRID_FROM_U);
    du = FX_SUB(fx, 0x8007723Cu, tu, fu);
    tv = GVAR(float, G_LGRID_TO_V);
    fv = GVAR(float, G_LGRID_FROM_V);
    dv = FX_SUB(fx, 0x80077248u, tv, fv);
    slope = 0.0f;
    if (!FX_EQ(fx, 0x80077250u, du, 0.0f))
        slope = FX_DIV(fx, 0x8007725Cu, dv, du);
    /* widen by the radius; the u ends are stored after the direction compare */
    fu = FX_SUB(fx, 0x80077260u, fu, radius);
    tu = FX_ADD(fx, 0x80077264u, tu, radius);
    flag = FX_LE(fx, 0x80077268u, 0.0f, dv);
    GVAR(float, G_LGRID_FROM_U) = fu;
    GVAR(float, G_LGRID_TO_U) = tu;
    if (flag) {
        fv = FX_SUB(fx, 0x80077278u, fv, radius);
        tv = FX_ADD(fx, 0x80077280u, tv, radius);
    } else {
        fv = FX_ADD(fx, 0x80077284u, fv, radius);
        tv = FX_SUB(fx, 0x80077288u, tv, radius);
    }
    GVAR(float, G_LGRID_FROM_V) = fv;
    GVAR(float, G_LGRID_TO_V) = tv;
    org_u = GVAR(float, hdr + 0x14);
    org_v = GVAR(float, hdr + 0x1C);
    GVAR(float, G_LGRID_ORIGIN_U) = org_u;
    flag = FX_LT(fx, 0x800772B8u, GVAR(float, G_LGRID_TO_U), org_u);
    GVAR(float, G_LGRID_ORIGIN_V) = org_v; /* in the delay slot: stored on both paths */
    if (flag)
        FX_RETURN(fx, 0);
    /* clip the segment to the grid origin: the u start, then the v end and the v start */
    fu = GVAR(float, G_LGRID_FROM_U);
    if (FX_LT(fx, 0x800772CCu, fu, org_u)) {
        if (!FX_EQ(fx, 0x800772DCu, du, 0.0f)) {
            float q = FX_DIV(fx, 0x800772ECu, FX_SUB(fx, 0x800772E8u, org_u, fu), du);
            GVAR(float, G_LGRID_FROM_V) = FX_MADD(fx, 0x800772FCu, FX_ABS(q), dv, GVAR(float, G_LGRID_FROM_V));
        }
        GVAR(float, G_LGRID_FROM_U) = org_u;
    }
    tv = GVAR(float, G_LGRID_TO_V);
    org_v = GVAR(float, G_LGRID_ORIGIN_V);
    if (FX_LT(fx, 0x80077318u, tv, org_v)) {
        float q;

        if (FX_EQ(fx, 0x80077328u, dv, 0.0f))
            FX_RETURN(fx, 0);
        q = FX_DIV(fx, 0x8007733Cu, FX_SUB(fx, 0x80077330u, org_v, tv), dv);
        GVAR(float, G_LGRID_TO_V) = FX_ADD(fx, 0x8007734Cu, org_v, gdl_bits_float(0x3C23D70Au)); /* 0.01 */
        GVAR(float, G_LGRID_TO_U) = -FX_MSUB(fx, 0x80077360u, FX_ABS(q), du, GVAR(float, G_LGRID_TO_U)); /* NMSUB.S */
    }
    fv = GVAR(float, G_LGRID_FROM_V);
    org_v = GVAR(float, G_LGRID_ORIGIN_V);
    if (FX_LT(fx, 0x80077378u, fv, org_v)) {
        if (!FX_EQ(fx, 0x80077388u, dv, 0.0f)) {
            float q = FX_DIV(fx, 0x80077398u, FX_SUB(fx, 0x80077394u, org_v, fv), dv);
            GVAR(float, G_LGRID_FROM_U) = FX_MADD(fx, 0x800773A8u, FX_ABS(q), du, GVAR(float, G_LGRID_FROM_U));
        }
        GVAR(float, G_LGRID_FROM_V) = org_v;
    }
    {
        float rv = FX_SUB(fx, 0x800773D4u, GVAR(float, G_LGRID_FROM_V), GVAR(float, G_LGRID_ORIGIN_V));
        float cu = FX_SUB(fx, 0x800773E4u, GVAR(float, G_LGRID_FROM_U), GVAR(float, G_LGRID_ORIGIN_U));
        float inv = GVAR(float, hdr + 0x48);

        rv = FX_MUL(fx, 0x800773E8u, rv, inv);
        cu = FX_MUL(fx, 0x800773ECu, cu, inv);
        row = FX_TRUNC_W(fx, 0x800773F0u, rv);
        col = FX_TRUNC_W(fx, 0x800773F8u, cu);
    }
    if (col < 0)
        col = 0;
    else if (GVAR(int32_t, hdr + 0x4C) - 1 < col)
        col = GVAR(int32_t, hdr + 0x4C) - 1;
    if (row < 0)
        row = 0;
    else if (GVAR(int32_t, hdr + 0x50) - 1 < row)
        row = GVAR(int32_t, hdr + 0x50) - 1;
    GVAR(gaddr, G_TRACE_BEST_OBJ) = 0;
    GVAR(uint32_t, G_TRACE_OBJ_HIT + 0x10) = 0;
    GVAR(float, G_TRACE_BEST_DIST) = gdl_bits_float(0x6258D727u);
    GVAR(float, G_TRACE_OBJ_HIT + 0xC) = gdl_bits_float(0x6258D727u);
    do {
        gaddr rowrec = GVAR(gaddr, hdr + 8) + (uint32_t)row * 8u;
        int32_t first = (int32_t)GVAR(uint16_t, rowrec);

        if (!(col < first) && !((int32_t)GVAR(uint16_t, rowrec + 2) < col)) {
            uint32_t cell = GVAR(uint32_t, GVAR(gaddr, hdr + 0xC) + ((uint32_t)GVAR(int32_t, rowrec + 4) + (uint32_t)(col - first)) * 4u);
            uint32_t count = cell >> 22, off = cell & 0x3FFFFFu, n;

            for (n = 0; (int32_t)n < (int32_t)count;) {
                gaddr ent = GVAR(gaddr, hdr + 0x10) + off;
                int32_t k = (int32_t)GVAR(int16_t, ent + 2);
                uint32_t k16 = GVAR(uint16_t, ent + 2);

                if (k != 0) {
                    gaddr obj = GVAR(gaddr, hdr) + (uint32_t)((int32_t)GVAR(int16_t, ent)) * 0x3Cu;
                    int32_t kind = (int32_t)GVAR(int8_t, obj + 0x35);

                    if (GVAR(gaddr, obj + 0x18) != 0)
                        kind = kind | (int32_t)GVAR(int8_t, GVAR(gaddr, obj + 0x18) + 0x35);
                    if ((GVAR(uint32_t, obj + 0x10) & flags) != 0 && (kind & kind_mask) == 0) {
                        FX_SYNC(fx);
                        CollTraceObject(obj, radius, k, ent + 4);
                    }
                    /* a hit at distance 0 ends the cell; the check after the cell then ends the walk */
                    if ((GVAR(uint32_t, G_COLL_TRACE_MASK) & 0x20) != 0 && FX_EQ(fx, 0x80077580u, GVAR(float, G_TRACE_BEST_DIST), 0.0f))
                        break;
                    off = off + (uint32_t)(((int32_t)(k16 << 16)) >> 15) + 4u;
                }
                n++;
            }
        }
        if ((GVAR(uint32_t, G_COLL_TRACE_MASK) & 0x20) != 0 && FX_EQ(fx, 0x800775BCu, GVAR(float, G_TRACE_BEST_DIST), 0.0f))
            break;
        FX_SYNC(fx);
    } while (CollisionGridCheck(&col, &row, du, dv, slope, radius) != 0);
    if ((GVAR(uint32_t, G_COLL_TRACE_MASK) & 0x20) == 0 || !FX_EQ(fx, 0x80077600u, GVAR(float, G_TRACE_BEST_DIST), 0.0f)) {
        uint32_t cell = GVAR(uint32_t, GVAR(gaddr, hdr + 0xC));
        uint32_t count = cell >> 22, off = cell & 0x3FFFFFu, n;

        for (n = 0; (int32_t)n < (int32_t)count; n++, off += 2) {
            gaddr obj = GVAR(gaddr, hdr) + (uint32_t)((int32_t)GVAR(int16_t, GVAR(gaddr, hdr + 0x10) + off)) * 0x3Cu;
            int32_t kind = (int32_t)GVAR(int8_t, obj + 0x35);
            uint32_t of;

            if (GVAR(gaddr, obj + 0x18) != 0)
                kind = kind | (int32_t)GVAR(int8_t, GVAR(gaddr, obj + 0x18) + 0x35);
            of = GVAR(uint32_t, obj + 0x10);
            if ((of & flags) != 0 && (kind & kind_mask) == 0 && (of & 0x10000000u) == 0) {
                FX_SYNC(fx);
                CollTraceObject(obj, radius, (int32_t)GVAR(int16_t, obj + 0x36), 0);
            }
        }
    }
    FX_SYNC(fx);
    if (result == 0)
        return (int32_t)GVAR(gaddr, G_TRACE_BEST_OBJ);
    if (GVAR(gaddr, G_TRACE_BEST_OBJ) == 0)
        return 0;
    {
        gaddr obj = GVAR(gaddr, G_TRACE_BEST_OBJ);
        float *res = GPTR(float, result);
        uint32_t mask = GVAR(uint32_t, G_COLL_TRACE_MASK);
        uint32_t of;

        if ((GVAR(uint32_t, obj + 0x10) & 0x1000000u) != 0 && (mask & 6u) != 0)
            MBNodeWorldMatrix(GVAR(gaddr, obj + 0x28), mat, 0);
        if ((mask & 4u) != 0) {
            gaddr tri = GVAR(gaddr, G_TRACE_BEST_TRI);
            float rot[12];

            of = GVAR(uint32_t, GVAR(gaddr, G_TRACE_BEST_OBJ) + 0x10);
            if ((of & 0x1000000u) != 0) {
                MatRotateVec(GPTR(float, tri + 8), rot, mat);
            } else if ((of & 0x1000u) != 0 && (of & 1u) == 0) {
                MatRotateVec(GPTR(float, tri + 8), rot, GPTR(float, GVAR(gaddr, GVAR(gaddr, G_TRACE_BEST_OBJ) + 0x28) + 0x3C));
            } else {
                MatFromNormal(res, GPTR(float, tri + 8), GVAR(float, GVAR(gaddr, G_TRACE_BEST_TRI) + 4));
                goto frame_done;
            }
            MatFromNormal(res, rot, GVAR(float, GVAR(gaddr, G_TRACE_BEST_TRI) + 4));
            VecNormalizeApprox(res);
            VecNormalizeApprox(res + 6);
        }
    frame_done:
        obj = GVAR(gaddr, G_TRACE_BEST_OBJ);
        if ((mask & 2u) != 0) {
            of = GVAR(uint32_t, obj + 0x10);
            if ((of & 0x1000000u) != 0) {
                MatTransformPoint(GPTR(float, G_TRACE_BEST_POS), res + 9, mat);
            } else if ((of & 0x1000u) != 0) {
                if ((of & 1u) == 0) {
                    MatTransformPoint(GPTR(float, G_TRACE_BEST_POS), res + 9, GPTR(float, GVAR(gaddr, obj + 0x28) + 0x3C));
                } else {
                    res[9] = FX_ADD(fx, 0x80077848u, GVAR(float, G_TRACE_BEST_POS), GVAR(float, GVAR(gaddr, obj + 0x28) + 0x60));
                    res[10] = FX_ADD(fx, 0x80077860u, GVAR(float, G_TRACE_BEST_POS + 4), GVAR(float, GVAR(gaddr, obj + 0x28) + 0x64));
                    res[11] = FX_ADD(fx, 0x80077878u, GVAR(float, G_TRACE_BEST_POS + 8), GVAR(float, GVAR(gaddr, obj + 0x28) + 0x68));
                }
            } else {
                res[9] = GVAR(float, G_TRACE_BEST_POS);
                res[10] = GVAR(float, G_TRACE_BEST_POS + 4);
                res[11] = GVAR(float, G_TRACE_BEST_POS + 8);
            }
        }
        GVAR(gaddr, result + 0x34) = GVAR(gaddr, G_TRACE_BEST_OBJ);
        GVAR(float, result + 0x30) = GVAR(float, G_TRACE_BEST_DIST);
    }
    FX_RETURN(fx, (int32_t)GVAR(gaddr, G_TRACE_BEST_OBJ));
}
