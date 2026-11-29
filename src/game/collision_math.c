/* Geometry helpers of the world collision code. */
#include "gdl_fp.h"
#include "collision.h"
#include "math/gdl_math.h"
#include "math/gdl_fpx.h"

/* 0x800780B0
 * Squared distance from `point` to the segment that starts at `origin` and
 * runs `length` along the unit vector `dir`.  The closest point of the
 * segment is written to `closest` when that is not null. */
static float point_segment_dist_sq(const float *point, const float *origin, const float *dir, float length, float *closest)
{
    FX_DECL(fx);
    float local[3];
    float *out = closest != 0 ? closest : local;
    float dx = FX_SUB(fx, 0x800780CCu, point[0], origin[0]);
    float dy = FX_SUB(fx, 0x800780DCu, point[1], origin[1]);
    float dz = FX_SUB(fx, 0x800780ECu, point[2], origin[2]);
    float t = FX_MUL(fx, 0x800780F8u, dy, dir[1]);
    float dir_x = dir[0];
    float ex, ey, ez;

    t = FX_MADD(fx, 0x80078104u, dx, dir_x, t);
    t = FX_MADD(fx, 0x8007810Cu, dz, dir[2], t);
    if (FX_LT(fx, 0x80078110u, t, 0.0f)) {
        out[0] = origin[0];
        out[1] = origin[1];
        out[2] = origin[2];
    } else if (FX_LE(fx, 0x80078138u, length, t)) {
        /* clamped to the end: the products use length directly */
        out[0] = FX_MADD(fx, 0x80078148u, dir_x, length, origin[0]);
        out[1] = FX_MADD(fx, 0x80078158u, dir[1], length, origin[1]);
        out[2] = FX_MADD(fx, 0x8007816Cu, dir[2], length, origin[2]);
    } else {
        out[0] = FX_MADD(fx, 0x80078174u, dir_x, t, origin[0]);
        out[1] = FX_MADD(fx, 0x80078184u, dir[1], t, origin[1]);
        out[2] = FX_MADD(fx, 0x80078194u, dir[2], t, origin[2]);
    }
    ex = FX_SUB(fx, 0x800781A4u, out[0], point[0]);
    ey = FX_SUB(fx, 0x800781B4u, out[1], point[1]);
    ey = FX_MUL(fx, 0x800781C4u, ey, ey);
    ez = FX_SUB(fx, 0x800781C8u, out[2], point[2]);
    ex = FX_MADD(fx, 0x800781CCu, ex, ex, ey);
    FX_RETURN(fx, FX_MADD(fx, 0x800781D4u, ez, ez, ex));
}

float PointSegmentDistSq(const float *point, const float *origin, const float *dir, float length, gaddr closest)
{
    return point_segment_dist_sq(point, origin, dir, length, closest != 0 ? GPTR(float, closest) : 0);
}

/* 0x80078334
 * Squared distance between two segments, each given as a start point, a
 * unit direction and a length.  The point of segment 1 that is closest to
 * segment 2 is written to `out`.
 * When the common perpendicular meets both segments inside their ends, that
 * is the answer.  Otherwise the candidates are the clamped end of each
 * segment against the other segment; parallel segments use the projection
 * of the start of segment 2 on segment 1. */
float SegmentSegmentDistSq(const float *p1, const float *d1, float len1, float *out, const float *p2, const float *d2, float len2)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    FX_DECL(fx);
    const float far_away = gdl_bits_float(0x6258D727u); /* 1e21 */
    float w[3], cross[3], end1[3], end2[3];
    const float *pt1, *pt2;
    float denom, inv, t1, t2, dist1, dist2;

    w[0] = FX_SUB(fx, 0x8007837Cu, p2[0], p1[0]);
    w[1] = FX_SUB(fx, 0x80078394u, p2[1], p1[1]);
    w[2] = FX_SUB(fx, 0x800783A4u, p2[2], p1[2]);
    cross[0] = FX_MSUB(fx, 0x800783C4u, d1[1], d2[2], FX_MUL(fx, 0x800783B8u, d1[2], d2[1]));
    cross[1] = FX_MSUB(fx, 0x800783E4u, d1[2], d2[0], FX_MUL(fx, 0x800783D4u, d1[0], d2[2]));
    denom = FX_MUL(fx, 0x800783ECu, cross[1], cross[1]);
    {
        float t = FX_MUL(fx, 0x800783FCu, d1[1], d2[0]);
        denom = FX_MADD(fx, 0x80078408u, cross[0], cross[0], denom);
        cross[2] = FX_MSUB(fx, 0x8007840Cu, d1[0], d2[1], t);
    }
    denom = FX_MADD(fx, 0x80078414u, cross[2], cross[2], denom);
    if (FX_EQ(fx, 0x80078418u, denom, 0.0f)) {
        /* parallel */
        float d1x, t, ex, ey, ez;

        t = FX_MUL(fx, 0x80078638u, w[1], d1[1]);
        d1x = d1[0];
        t = FX_MADD(fx, 0x80078644u, w[0], d1x, t);
        t = FX_MADD(fx, 0x80078648u, w[2], d1[2], t);
        if (FX_LT(fx, 0x8007864Cu, t, 0.0f)) {
            float dist;
            FX_SYNC(fx);
            dist = point_segment_dist_sq(p1, p2, d2, len2, 0);
            out[0] = p1[0];
            out[1] = p1[1];
            out[2] = p1[2];
            return dist;
        }
        if (FX_LE(fx, 0x8007868Cu, len1, t)) {
            out[0] = FX_MADD(fx, 0x800786A0u, d1x, len1, p1[0]);
            out[1] = FX_MADD(fx, 0x800786B4u, d1[1], len1, p1[1]);
            out[2] = FX_MADD(fx, 0x800786C8u, d1[2], len1, p1[2]);
            FX_SYNC(fx);
            return point_segment_dist_sq(out, p2, d2, len2, 0);
        }
        out[0] = FX_MADD(fx, 0x800786E4u, d1x, t, p1[0]);
        out[1] = FX_MADD(fx, 0x800786F4u, d1[1], t, p1[1]);
        out[2] = FX_MADD(fx, 0x80078704u, d1[2], t, p1[2]);
        ex = FX_SUB(fx, 0x80078714u, out[0], p2[0]);
        ey = FX_SUB(fx, 0x80078724u, out[1], p2[1]);
        ey = FX_MUL(fx, 0x80078734u, ey, ey);
        ez = FX_SUB(fx, 0x80078738u, out[2], p2[2]);
        ex = FX_MADD(fx, 0x8007873Cu, ex, ex, ey);
        FX_RETURN(fx, FX_MADD(fx, 0x80078740u, ez, ez, ex));
    }
    inv = FX_DIV(fx, 0x8007842Cu, 1.0f, denom);
    FX_SYNC(fx);
    t1 = FX_MUL(fx, 0x80078440u, VecTripleProduct(w, d2, cross), inv);
    pt1 = 0;
    pt2 = 0;
    if (FX_LE(fx, 0x80078448u, t1, 0.0f)) {
        pt1 = p1;
    } else if (FX_LE(fx, 0x8007845Cu, len1, t1)) {
        end1[0] = FX_MADD(fx, 0x80078470u, d1[0], len1, p1[0]);
        end1[1] = FX_MADD(fx, 0x80078480u, d1[1], len1, p1[1]);
        end1[2] = FX_MADD(fx, 0x80078494u, d1[2], len1, p1[2]);
        pt1 = end1;
    }
    FX_SYNC(fx);
    t2 = FX_MUL(fx, 0x800784ACu, VecTripleProduct(w, d1, cross), inv);
    if (FX_LE(fx, 0x800784B4u, t2, 0.0f)) {
        pt2 = p2;
    } else if (FX_LE(fx, 0x800784C8u, len2, t2)) {
        end2[0] = FX_MADD(fx, 0x800784DCu, d2[0], len2, p2[0]);
        end2[1] = FX_MADD(fx, 0x800784ECu, d2[1], len2, p2[1]);
        end2[2] = FX_MADD(fx, 0x80078500u, d2[2], len2, p2[2]);
        pt2 = end2;
    }
    if (pt1 != 0) {
        FX_SYNC(fx);
        dist1 = point_segment_dist_sq(pt1, p2, d2, len2, 0);
    } else {
        if (pt2 == 0) {
            /* the closest points are inside both segments */
            float qx, qy, qz;

            out[0] = FX_MADD(fx, 0x800785A8u, d1[0], t1, p1[0]);
            out[1] = FX_MADD(fx, 0x800785B8u, d1[1], t1, p1[1]);
            out[2] = FX_MADD(fx, 0x800785C8u, d1[2], t1, p1[2]);
            qx = FX_MADD(fx, 0x800785D8u, d2[0], t2, p2[0]);
            qy = FX_MADD(fx, 0x800785E8u, d2[1], t2, p2[1]);
            qz = FX_MADD(fx, 0x800785F8u, d2[2], t2, p2[2]);
            qx = FX_SUB(fx, 0x80078604u, qx, out[0]);
            qy = FX_SUB(fx, 0x80078610u, qy, out[1]);
            qy = FX_MUL(fx, 0x8007861Cu, qy, qy);
            qz = FX_SUB(fx, 0x80078620u, qz, out[2]);
            qx = FX_MADD(fx, 0x80078624u, qx, qx, qy);
            FX_RETURN(fx, FX_MADD(fx, 0x80078628u, qz, qz, qx));
        }
        dist1 = far_away;
    }
    if (pt2 != 0) {
        FX_SYNC(fx);
        dist2 = point_segment_dist_sq(pt2, p1, d1, len1, out);
    } else {
        dist2 = far_away;
    }
    if (FX_LT(fx, 0x80078578u, dist1, dist2)) {
        /* With pt1 null this needs a distance above 1e21 on the other
         * candidate (an overflow with the trap masked, or huge coordinates);
         * the original then reads address 0 (LWC1 at 0x80078584): the typed
         * guest address fault. */
        if (pt1 == 0) {
            FX_SYNC(fx);
            (void)gdl_guest_load32_checked(0x80078584u, 0u);
        }
        const float *src = pt1;
        out[0] = src[0];
        out[1] = src[1];
        out[2] = src[2];
        FX_RETURN(fx, dist1);
    }
    FX_RETURN(fx, dist2);
}

#define NEARLY_ONE gdl_bits_float(0x3F7FFFEFu)        /* 0.999999 */
#define MINUS_NEARLY_ONE gdl_bits_float(0xBF7FFFEFu)

/* 0x80078BCC
 * Turn the vector (x, y, z), given in a frame whose up axis is +Y, into the
 * frame whose up axis is the unit vector `normal`.  k is 1 / (1 + normal.y),
 * supplied by the caller.  A normal within 1e-6 of +Y copies the vector; one
 * within 1e-6 of -Y negates y and z. */
void VecAlignToNormal(float x, float y, float z, float *out, const float *normal, float k)
{
    FX_DECL(fx);
    float ny = normal[1];
    float nx, nz, nxk, nzk, neg_z, ox, oy, oz, ynx, ynz, a, b;

    if (FX_LT(fx, 0x80078BE8u, NEARLY_ONE, ny)) {
        out[0] = x;
        out[1] = y;
        out[2] = z;
        FX_SYNC(fx);
        return;
    }
    if (FX_LT(fx, 0x80078C10u, ny, MINUS_NEARLY_ONE)) {
        out[1] = -y;
        out[0] = x;
        out[2] = -z;
        FX_SYNC(fx);
        return;
    }
    /* the products in the order of the original: (nx, nz) * k, y * (nx, nz), 1 - ny^2, ... */
    neg_z = -z;
    nx = normal[0];
    nxk = FX_MUL(fx, 0x80078C38u, nx, k);
    nz = normal[2];
    nzk = FX_MUL(fx, 0x80078C40u, nz, k);
    ynx = FX_MUL(fx, 0x80078C44u, y, nx);
    ynz = FX_MUL(fx, 0x80078C48u, y, nz);
    oy = -FX_MSUB(fx, 0x80078C54u, ny, ny, 1.0f);
    oy = FX_MUL(fx, 0x80078C58u, z, oy);
    a = FX_MUL(fx, 0x80078C5Cu, neg_z, nxk);
    b = FX_MUL(fx, 0x80078C60u, neg_z, ny);
    oz = FX_MADD(fx, 0x80078C64u, x, nxk, ynz);
    oy = FX_MUL(fx, 0x80078C68u, oy, k);
    oz = FX_MADD(fx, 0x80078C6Cu, b, nzk, oz);
    out[2] = oz;
    ox = FX_MADD(fx, 0x80078C78u, -x, nzk, ynx);
    ox = FX_MADD(fx, 0x80078C7Cu, a, ny, ox);
    oy = FX_MADD(fx, 0x80078C80u, y, ny, oy);
    out[0] = ox;
    out[1] = oy;
    FX_SYNC(fx);
}

/* 0x80078C90
 * The inverse turn of VecAlignToNormal: v is in the frame whose up axis is
 * `normal`, out receives it in the +Y-up frame. */
void VecAlignFromNormal(const float *v, float *out, const float *normal, float k)
{
    FX_DECL(fx);
    float ny = normal[1];
    float nx, nz, nxk, nzk, vx, vy, vz, t, ox, oy, oz, vyny, vznxk, a, c;

    if (FX_LT(fx, 0x80078CA4u, NEARLY_ONE, ny)) {
        out[0] = v[0];
        out[1] = v[1];
        out[2] = v[2];
        FX_SYNC(fx);
        return;
    }
    if (FX_LT(fx, 0x80078CD8u, ny, MINUS_NEARLY_ONE)) {
        out[0] = v[0];
        out[1] = -v[1];
        out[2] = -v[2];
        FX_SYNC(fx);
        return;
    }
    /* the products in the order of the original */
    nx = normal[0];
    nxk = FX_MUL(fx, 0x80078D0Cu, nx, k);
    nz = normal[2];
    nzk = FX_MUL(fx, 0x80078D14u, nz, k);
    vy = v[1];
    vyny = FX_MUL(fx, 0x80078D1Cu, vy, ny);
    t = -FX_MSUB(fx, 0x80078D28u, ny, ny, 1.0f);
    t = FX_MUL(fx, 0x80078D2Cu, vy, t);
    vz = v[2];
    vznxk = FX_MUL(fx, 0x80078D34u, vz, nxk);
    vx = v[0];
    a = FX_MUL(fx, 0x80078D40u, -vx, nxk);
    t = FX_MUL(fx, 0x80078D44u, t, k);
    oy = FX_MADD(fx, 0x80078D48u, vx, nx, vyny);
    oy = FX_MADD(fx, 0x80078D4Cu, vz, nz, oy);
    c = FX_MUL(fx, 0x80078D54u, -vz, ny);
    out[1] = oy;
    ox = FX_MADD(fx, 0x80078D5Cu, -vx, nzk, vznxk);
    oz = FX_MADD(fx, 0x80078D60u, a, ny, t);
    oz = FX_MADD(fx, 0x80078D64u, c, nzk, oz);
    out[0] = ox;
    out[2] = oz;
    FX_SYNC(fx);
}

/* 0x80077C50
 * Keep a horizontal move out of a vertical wall.  The wall is the plane
 * through plane_point with unit normal plane_normal (x and z are used);
 * `radius` is the clearance kept from it.  When the end point pos + move is
 * closer than that, the move is pushed back along the normal, one axis at a
 * time: always on the minor axis of the move, on the major axis only when
 * the push goes the same way as the move.  A push as large as the move on
 * that axis plus half the radius stops the axis instead.
 * Returns 0 = clear, 1 = corrected, -1 = an axis was stopped. */
int32_t SlideAgainstWallXZ(const float *pos, float *move, const float *plane_point, const float *plane_normal, float radius)
{
    float move_z = move[2];
    float dz = pos[2] + move_z - plane_point[2];
    float move_x = move[0];
    float sum_x = pos[0] + move_x;
    float dist = dz * plane_normal[2];
    float dx = sum_x - plane_point[0];
    float normal_x = plane_normal[0];
    int z_major = __builtin_fabsf(move_x) < __builtin_fabsf(move_z);
    int32_t result;
    float push;

    dist = dx * normal_x + dist;
    dist = dist - radius;
    if (!(dist < 0.0f))
        return 0;
    result = 1;
    push = normal_x * dist;
    if (z_major || (0.0f < move_x && 0.0f < push) || (move_x < 0.0f && push < 0.0f)) {
        float m = move[0];
        if (__builtin_fabsf(push) < radius * 0.5f + __builtin_fabsf(m)) {
            move[0] = m - push;
        } else {
            move[0] = 0.0f;
            result = -1;
        }
    }
    push = plane_normal[2] * dist;
    if (z_major) {
        float m = move[2];
        if (!((0.0f < m && 0.0f < push) || (m < 0.0f && push < 0.0f)))
            return result;
    }
    {
        float m = move[2];
        if (__builtin_fabsf(push) < radius * 0.5f + __builtin_fabsf(m)) {
            move[2] = m - push;
            return result;
        }
        move[2] = 0.0f;
        return -1;
    }
}

#define G_MAT_IDENTITY 0x80158D60u /* float[12]: identity 3x4 */
#define G_MAT_UPSIDE_DOWN 0x80158DC0u /* float[9]: the rotation used for a surface that faces straight down */

/* 0x8007659C
 * Build the 3x3 rotation that takes the +Y-up frame to the frame of a
 * surface with unit normal `normal` (the matrix form of VecAlignToNormal).
 * k is 1 / (1 + normal.y).  A normal within 0.001 of +Y gives the identity,
 * one within 0.001 of -Y the fixed upside-down matrix. */
void MatFromNormal(float *out, const float *normal, float k)
{
    FX_DECL(fx);
    float ny = normal[1];
    float nx, nz, nxk, nzk, m7, m6, m8;

    if (FX_LT(fx, 0x800765B8u, gdl_bits_float(0x3F7FBE77u), ny)) { /* 0.999 */
        FX_SYNC(fx);
        MatCopy3x3(GPTR(float, G_MAT_IDENTITY), out);
        return;
    }
    if (FX_LT(fx, 0x800765DCu, ny, gdl_bits_float(0xBF7FBE77u))) {
        FX_SYNC(fx);
        MatCopy3x3(GPTR(float, G_MAT_UPSIDE_DOWN), out);
        return;
    }
    nx = normal[0];
    nxk = FX_MUL(fx, 0x80076600u, nx, k);
    nz = normal[2];
    nzk = FX_MUL(fx, 0x80076610u, nz, k);
    out[1] = 0.0f;
    out[4] = ny;
    m7 = -FX_MSUB(fx, 0x8007661Cu, ny, ny, 1.0f); /* NMSUB.S */
    m7 = FX_MUL(fx, 0x80076620u, m7, k);
    out[3] = nx;
    out[5] = nz;
    m6 = FX_MUL(fx, 0x80076630u, FX_NEG(nxk), ny);
    out[0] = FX_NEG(nzk);
    m8 = FX_MUL(fx, 0x80076640u, FX_NEG(ny), nzk);
    out[2] = nxk;
    out[7] = m7;
    out[6] = m6;
    out[8] = m8;
    FX_SYNC(fx);
}

#define FN_SQRTF 0x801170E4u /* library sqrtf: called only when the sqrt instruction returned a NaN */

/* 0x800781E0
 * Distance, in the XZ plane, from the point (px, pz) to the segment that
 * starts at (ox, oz) and spans (dx, dz); the closest point goes to *out_x,
 * *out_z.  The result is the SQUARED distance, except for a segment of zero
 * length, where the original returns the distance itself (kept). */
float PointSegmentDistSqXZ(float px, float pz, float ox, float oz, float dx, float dz, float *out_x, float *out_z)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    FX_DECL(fx);
    float sum = FX_MADD(fx, 0x80078204u, dx, dx, FX_MUL(fx, 0x800781F4u, dz, dz));
    float len = FX_SQRT(fx, 0x80078208u, sum);
    float inv, ux, uz, ez, ex, t;

    if (!FX_EQ(fx, 0x80078230u, len, len)) {
        FX_SYNC(fx);
        len = gdl_call_f1(FN_SQRTF, sum);
    }
    if (FX_EQ(fx, 0x8007824Cu, len, 0.0f)) {
        float fz = FX_SUB(fx, 0x80078258u, oz, pz);
        float fx_ = FX_SUB(fx, 0x8007825Cu, ox, px);
        float dist;

        sum = FX_MADD(fx, 0x80078264u, fx_, fx_, FX_MUL(fx, 0x80078260u, fz, fz));
        dist = FX_SQRT(fx, 0x80078268u, sum);
        *out_x = ox;
        if (!FX_EQ(fx, 0x80078270u, dist, dist)) {
            *out_z = oz;
            FX_SYNC(fx);
            return gdl_call_f1(FN_SQRTF, sum);
        }
        *out_z = oz;
        FX_RETURN(fx, dist);
    }
    ez = FX_SUB(fx, 0x80078254u, pz, oz); /* the delay slot of the branch-likely: only on this path */
    inv = FX_DIV(fx, 0x80078294u, 1.0f, len);
    ux = FX_MUL(fx, 0x80078298u, dx, inv);
    uz = FX_MUL(fx, 0x8007829Cu, dz, inv);
    t = FX_SUB(fx, 0x800782A0u, px, ox);
    t = FX_MADD(fx, 0x800782A8u, t, ux, FX_MUL(fx, 0x800782A4u, ez, uz));
    if (FX_LT(fx, 0x800782ACu, t, 0.0f)) {
        *out_x = ox;
        *out_z = oz;
    } else if (FX_LE(fx, 0x800782C4u, len, t)) {
        float x = FX_ADD(fx, 0x800782D0u, ox, dx);
        float z = FX_ADD(fx, 0x800782D4u, oz, dz);
        *out_x = x;
        *out_z = z;
    } else {
        *out_x = FX_MADD(fx, 0x800782CCu, ux, t, ox);
        *out_z = FX_MADD(fx, 0x800782E8u, uz, t, oz);
    }
    ez = FX_SUB(fx, 0x800782F4u, pz, *out_z);
    ex = FX_SUB(fx, 0x800782FCu, px, *out_x);
    FX_RETURN(fx, FX_MADD(fx, 0x80078304u, ex, ex, FX_MUL(fx, 0x80078300u, ez, ez)));
}

/* 0x80077EB8
 * Distance from `point` to the segment a..b, with the estimated lengths of
 * ApproxLength2D.  The closest point of the segment is written to `closest`
 * when that is not null. */
float PointSegmentDistApprox(const float *point, const float *a, const float *b, gaddr closest)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    float dir[3], e[3], local[3];
    float len, t, ex, ez;

    dir[0] = b[0] - a[0];
    dir[1] = b[1] - a[1];
    dir[2] = b[2] - a[2];
    len = VecNormalizeApprox(dir);
    ex = point[0] - a[0];
    e[1] = point[1] - a[1];
    ez = point[2] - a[2];
    t = e[1] * dir[1];
    t = ex * dir[0] + t;
    t = ez * dir[2] + t;
    if (t <= 0.0f) {
        float dist = ApproxLength2D(ApproxLength2D(ex, ez), e[1]);
        if (closest != 0) {
            float *out = GPTR(float, closest);
            out[0] = a[0];
            out[1] = a[1];
            out[2] = a[2];
        }
        return dist;
    }
    if (len <= t) {
        float dist;
        ex = point[0] - b[0];
        e[1] = point[1] - b[1];
        ez = point[2] - b[2];
        dist = ApproxLength2D(ApproxLength2D(ex, ez), e[1]);
        if (closest != 0) {
            float *out = GPTR(float, closest);
            out[0] = b[0];
            out[1] = b[1];
            out[2] = b[2];
        }
        return dist;
    }
    {
        float *out = closest != 0 ? GPTR(float, closest) : local;
        out[0] = dir[0] * t + a[0];
        out[1] = dir[1] * t + a[1];
        out[2] = dir[2] * t + a[2];
        ex = point[0] - out[0];
        e[1] = point[1] - out[1];
        ez = point[2] - out[2];
        return ApproxLength2D(ApproxLength2D(ex, ez), e[1]);
    }
}

/* 0x800789A0
 * Squared distance between the segment a..b and a wall edge: the segment
 * from (x1, 0, z1) to (x2, 0, z2) in the plane y = 0.  The closest point of
 * the edge goes to `out`.
 * A segment that is vertical (shorter than 0.001 in XZ) is treated as a
 * point in XZ; its height above the plane then counts with the smaller
 * |y| of its two ends, or not at all when ignore_height is set. */
float SegmentFlatEdgeDistSq(const float *a, const float *b, float *out, float x1, float z1, float x2, float z2, int32_t ignore_height)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    FX_DECL(fx);
    float dz = FX_SUB(fx, 0x800789E4u, b[2], a[2]);
    float dx = FX_SUB(fx, 0x800789F0u, b[0], a[0]);
    float sum = FX_MADD(fx, 0x800789F8u, dx, dx, FX_MUL(fx, 0x800789F4u, dz, dz));
    float flat_len = FX_SQRT(fx, 0x800789FCu, sum);
    float ex = FX_SUB(fx, 0x80078A08u, x2, x1);
    float ez = FX_SUB(fx, 0x80078A14u, z2, z1);
    float edge_start[3], edge_dir[3], dir[3];
    float edge_len, inv, dy, len;

    if (!FX_EQ(fx, 0x80078A1Cu, flat_len, flat_len)) {
        FX_SYNC(fx);
        flat_len = gdl_call_f1(FN_SQRTF, sum);
    }
    if (FX_LT(fx, 0x80078A44u, flat_len, gdl_bits_float(0x3A83126Fu))) { /* 0.001 */
        float cx, cz, h;
        float dist;

        FX_SYNC(fx);
        dist = PointSegmentDistSqXZ(a[0], a[2], x1, z1, ex, ez, &cx, &cz);
        if (ignore_height != 0) {
            h = 0.0f;
        } else {
            float ya = a[1];
            h = b[1];
            if (!FX_LT(fx, 0x80078A90u, FX_ABS(h), FX_ABS(ya)))
                h = ya;
        }
        out[0] = cx;
        dist = FX_MADD(fx, 0x80078AACu, h, h, dist);
        out[1] = 0.0f;
        out[2] = cz;
        FX_RETURN(fx, dist);
    }
    sum = FX_MADD(fx, 0x80078AC0u, ex, ex, FX_MUL(fx, 0x80078ABCu, ez, ez));
    edge_len = FX_SQRT(fx, 0x80078AC4u, sum);
    edge_start[0] = x1;
    edge_start[1] = 0.0f;
    edge_start[2] = z1;
    if (!FX_EQ(fx, 0x80078AD0u, edge_len, edge_len)) {
        FX_SYNC(fx);
        edge_len = gdl_call_f1(FN_SQRTF, sum);
    }
    inv = 0.0f;
    if (!FX_EQ(fx, 0x80078AECu, edge_len, 0.0f))
        inv = FX_DIV(fx, 0x80078B00u, 1.0f, edge_len);
    edge_dir[0] = FX_MUL(fx, 0x80078B04u, ex, inv);
    edge_dir[1] = 0.0f;
    edge_dir[2] = FX_MUL(fx, 0x80078B08u, ez, inv);
    dy = FX_SUB(fx, 0x80078B20u, b[1], a[1]);
    sum = FX_MADD(fx, 0x80078B28u, flat_len, flat_len, FX_MUL(fx, 0x80078B24u, dy, dy));
    len = FX_SQRT(fx, 0x80078B2Cu, sum);
    if (!FX_EQ(fx, 0x80078B30u, len, len)) {
        FX_SYNC(fx);
        len = gdl_call_f1(FN_SQRTF, sum);
    }
    inv = FX_DIV(fx, 0x80078B54u, 1.0f, len);
    dir[0] = FX_MUL(fx, 0x80078B58u, dx, inv);
    dir[1] = FX_MUL(fx, 0x80078B60u, dy, inv);
    dir[2] = FX_MUL(fx, 0x80078B70u, dz, inv);
    FX_SYNC(fx);
    return SegmentSegmentDistSq(edge_start, edge_dir, edge_len, out, a, dir, len);
}
