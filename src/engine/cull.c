/* View-frustum culling and projection helpers of the MB renderer. */
#include "gdl_fp.h"
#include "gdl_engine.h"
#include "math/gdl_math.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

/* 0x800A47F0
 * Test a sphere, given in view space, against the current view frustum.
 * Returns a non-zero MB_CULL_* code when the sphere is completely outside
 * one plane (planes are tested in the order near, left, right, bottom, top;
 * G_MB_CLIP_FLAGS is then left unchanged).  Otherwise returns 0 and stores
 * which planes the sphere crosses in G_MB_CLIP_FLAGS.  There is no far plane.
 *
 * The side planes pass through the eye, so the signed distance of the centre
 * from, say, the left plane is (x + z * tan_h) * cos_h. */
int32_t MBFrustumCullSphere(float x, float y, float z, float radius)
{
    const MBView *view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float near_z = view->near_z;
    uint32_t flags;
    float edge_h, edge_v, dist, sum, z_back;
    int out;

    /* Every FP instruction is reported at its raw PC, in the original's order (guest_fp_ops.h).  A NaN makes each compare false:
     * the near flag is then set (the original sets it unless near <= z - radius) and no plane culls. */
    sum = gfp_add(z, radius, 0x800A4800u);
    if (gfp_le(sum, near_z, 0x800A4808u))
        return MB_CULL_BEHIND;

    edge_h = gfp_mul(z, view->tan_h, 0x800A4820u);
    sum = gfp_add(x, edge_h, 0x800A4824u);
    z_back = gfp_sub(z, radius, 0x800A4828u);
    dist = gfp_mul(sum, view->cos_h, 0x800A4834u);
    flags = gfp_le(near_z, z_back, 0x800A4838u) ? 0 : MB_CLIP_NEAR;

    out = gfp_le(radius, gfp_neg(dist), 0x800A4848u);
    edge_v = gfp_mul(z, view->tan_v, 0x800A4850u);   /* in the delay slot of the branch: also on the way out */
    if (out)
        return MB_CULL_LEFT;
    if (gfp_lt(dist, radius, 0x800A485Cu))
        flags |= MB_CLIP_LEFT;

    sum = gfp_sub(edge_h, x, 0x800A4868u);
    dist = gfp_mul(sum, view->cos_h, 0x800A486Cu);
    if (gfp_le(radius, gfp_neg(dist), 0x800A4874u))
        return MB_CULL_RIGHT;
    if (gfp_lt(dist, radius, 0x800A4880u))
        flags |= MB_CLIP_RIGHT;

    sum = gfp_add(y, edge_v, 0x800A488Cu);
    dist = gfp_mul(sum, view->cos_v, 0x800A4894u);
    if (gfp_le(radius, gfp_neg(dist), 0x800A489Cu))
        return MB_CULL_BOTTOM;
    if (gfp_lt(dist, radius, 0x800A48A8u))
        flags |= MB_CLIP_BOTTOM;

    sum = gfp_sub(edge_v, y, 0x800A48B4u);
    dist = gfp_mul(sum, view->cos_v, 0x800A48B8u);
    if (gfp_le(radius, gfp_neg(dist), 0x800A48C0u))
        return MB_CULL_TOP;
    if (gfp_lt(dist, radius, 0x800A48CCu))
        flags |= MB_CLIP_TOP;

    GVAR(uint32_t, G_MB_CLIP_FLAGS) = flags;
    return MB_CULL_VISIBLE;
}

/* 0x800A48F0
 * True when a world-space sphere is at least partly inside the current view.
 * Side effect: G_MB_CLIP_FLAGS is updated when the answer is true. */
int32_t MBSphereInView(const float *world_pos, float radius)
{
    const MBView *view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float p[3];

    MatTransformPoint(world_pos, p, view->view_matrix);
    return MBFrustumCullSphere(p[0], p[1], p[2], radius) == MB_CULL_VISIBLE;
}

/* 0x800C8658
 * Project the view-space point (pos + offset) to integer screen coordinates.
 * Points nearer than z = 1 are not divided (w is clamped to 1).  The current
 * view pointer is read again for the y coordinate, after out_xy[0] is stored. */
void MBProjectOffset(const float *pos, const float *offset, int16_t *out_xy)
{
    float x = pos[0] + offset[0];
    float y = pos[1] + offset[1];
    float z = pos[2] + offset[2];
    float w = 1.0f;
    const MBView *view;

    if (!(z < 1.0f))
        w = 1.0f / z;

    view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    out_xy[0] = (int16_t)(int32_t)(view->xcenter + x * w * view->xscale);
    view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    out_xy[1] = (int16_t)(int32_t)(view->ycenter + y * w * view->yscale);
}
