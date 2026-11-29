/* Camera set-up and frustum distance of the MB renderer. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "math/gdl_math.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

/* 0x800A5950
 * Set the camera of the current view from a position and a 3x3 rotation
 * (camera to world).  Stores the camera-to-world 3x4 matrix and its inverse:
 * the transposed rotation with the translation -(R^T * pos). */
void MBSetCamera(const float *pos, const float *rot)
{
    MBView *view = GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float *inv = view->view_matrix;
    float *cam = view->cam_matrix;
    float nx, ny, nz, x, y, z;
    int i, j;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            cam[i * 3 + j] = rot[i * 3 + j];
            inv[i * 3 + j] = rot[j * 3 + i];
        }
        cam[9 + i] = pos[i];
        inv[9 + i] = pos[i];
    }

    /* Every FP instruction at its raw PC, in the original's order (guest_fp_ops.h); a + b * c is one MADD.S */
    ny = gfp_neg(inv[10]);
    x = gfp_mul(inv[3], ny, 0x800A5A04u);
    y = gfp_mul(inv[4], ny, 0x800A5A14u);
    nx = gfp_neg(inv[9]);
    nz = gfp_neg(inv[11]);
    x = gfp_madd(inv[0], nx, x, 0x800A5A20u);
    y = gfp_madd(inv[1], nx, y, 0x800A5A24u);
    inv[9] = gfp_madd(inv[6], nz, x, 0x800A5A30u);
    z = gfp_mul(inv[5], ny, 0x800A5A3Cu);
    inv[10] = gfp_madd(inv[7], nz, y, 0x800A5A40u);
    z = gfp_madd(inv[2], nx, z, 0x800A5A50u);
    inv[11] = gfp_madd(inv[8], nz, z, 0x800A5A54u);
}

/* 0x800A0C68  Exported name of MBSetCamera. */
void MBSetCameraThunk(const float *pos, const float *rot) { MBSetCamera(pos, rot); }

/* 0x800A0C84
 * Smallest signed distance from the surface of a view-space sphere to the
 * near plane and the four side planes of the current view (negative: the
 * sphere reaches outside that plane).  The start value is 1e20, so the near
 * plane always counts.  Side effects: G_MB_EDGE_PLANE receives the code of
 * the last plane that lowered the minimum, G_MB_EDGE_FLAGS the planes whose
 * distance was a new minimum and negative. */
float MBSphereFrustumDistance(const float *view_pos, float radius)
{
    /* Every FP instruction is reported at its raw PC, in the original's order (guest_fp_ops.h); dist = d * cos - radius is
     * one MSUB.S. */
    const MBView *view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    float z = view_pos[2];
    float dist = gfp_sub(gfp_sub(z, view->near_z, 0x800A0C94u), radius, 0x800A0C9Cu);
    float min = gdl_bits_float(0x60AD78ECu); /* 1e20 */
    uint32_t flags = 0, plane = 0;
    float edge_h, edge_v, d;
    int nearer;

    if (gfp_lt(dist, min, 0x800A0CB0u)) {
        min = dist;
        plane = MB_EDGE_NEAR;
        flags = MB_EDGE_NEAR;
        if (gfp_le(0.0f, min, 0x800A0CCCu))
            flags = 0;
    }
    edge_h = gfp_mul(z, view->tan_h, 0x800A0CD8u);
    d = gfp_add(view_pos[0], edge_h, 0x800A0CE0u);
    dist = gfp_msub(d, view->cos_h, radius, 0x800A0CE8u);
    nearer = gfp_lt(dist, min, 0x800A0CF0u);
    edge_v = gfp_mul(z, view->tan_v, 0x800A0CF8u);   /* in the delay slot of the branch */
    if (nearer) {
        min = dist;
        plane = MB_EDGE_LEFT;
        if (gfp_lt(min, 0.0f, 0x800A0D04u))
            flags |= MB_EDGE_LEFT;
    }
    d = gfp_sub(edge_h, view_pos[0], 0x800A0D18u);
    dist = gfp_msub(d, view->cos_h, radius, 0x800A0D20u);
    if (gfp_lt(dist, min, 0x800A0D24u)) {
        min = dist;
        plane = MB_EDGE_RIGHT;
        if (gfp_lt(min, 0.0f, 0x800A0D38u))
            flags |= MB_EDGE_RIGHT;
    }
    d = gfp_add(view_pos[1], edge_v, 0x800A0D4Cu);
    dist = gfp_msub(d, view->cos_v, radius, 0x800A0D54u);
    if (gfp_lt(dist, min, 0x800A0D58u)) {
        min = dist;
        plane = MB_EDGE_BOTTOM;
        if (gfp_lt(min, 0.0f, 0x800A0D6Cu))
            flags |= MB_EDGE_BOTTOM;
    }
    d = gfp_sub(edge_v, view_pos[1], 0x800A0D80u);
    dist = gfp_msub(d, view->cos_v, radius, 0x800A0D88u);
    if (gfp_lt(dist, min, 0x800A0D8Cu)) {
        min = dist;
        plane = MB_EDGE_TOP;
        if (gfp_lt(min, 0.0f, 0x800A0DA0u))
            flags |= MB_EDGE_TOP;
    }
    GVAR(uint32_t, G_MB_EDGE_PLANE) = plane;
    GVAR(uint32_t, G_MB_EDGE_FLAGS) = flags;
    return min;
}

/* 0x800A0DC8
 * The same for a sphere given in the space of a 3x4 matrix (the camera
 * matrix, for a world-space sphere): the centre is taken through the inverse
 * of the matrix.  The view-space centre is left in G_MB_SPHERE_VIEW_POS. */
float MBWorldSphereFrustumDistance(const float *world_pos, float radius, const float *cam_matrix)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float *view_pos = GPTR(float, G_MB_SPHERE_VIEW_POS);

    MatInverseTransformPoint(world_pos, view_pos, cam_matrix);
    return MBSphereFrustumDistance(view_pos, radius);
}

/* 0x800A15C8
 * Rotate rows 0 and 2 of a 3x3 matrix by the heading stored by
 * MBViewHeadingSinCos: row0 = row0 * cos - row2 * sin,
 * row2 = row2 * cos + row0 * sin. */
void MBRotateByHeading(float *m)
{
    float c = GVAR(float, G_MB_HEADING_COS);
    float s = GVAR(float, G_MB_HEADING_SIN);
    int i;

    for (i = 0; i < 3; i++) {
        float a = m[i];
        float b = m[i + 6];
        float as = a * s;
        float bs = b * s;

        m[i + 6] = b * c + as;
        m[i] = a * c - bs;
    }
}

/* 0x800A0E0C
 * Keep a player inside the view: limit the movement "move" (world space,
 * modified in place) of a player whose bounding sphere, 1.5 times the player
 * radius, would leave the frustum of the game camera.  Returns 1 when the
 * movement was limited, 0 when it is allowed as it is.
 *
 * When the frustum limiter is switched off the older screen-edge limiter is
 * used instead.  Otherwise the frustum distance of the sphere before and
 * after the move is compared; a move that ends inside, or that does not make
 * things worse, is allowed.  Unless sliding is allowed ("slide" set and word
 * +0xA4 <= word +0x8C of the camera block), or when the sphere is behind the
 * near plane, or outside both a side plane and a top/bottom plane, the move
 * is cancelled.
 * Otherwise the view-space movement is cut along the axes that lead further
 * out and transformed back. */
int32_t PlayerMoveViewLimit(gaddr player, gaddr move_addr, int32_t slide)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    const float *pos = (const float *)(GPTR(const uint8_t, player) + PLAYER_POS);
    float *move = GPTR(float, move_addr);
    const float *cam = GPTR(const float, G_GAME_CAMERA_MATRIX);
    float *view_pos = GPTR(float, G_MB_SPHERE_VIEW_POS);
    float target[3], delta[3], local[3];
    float before, after;
    uint32_t flags, side;

    if (GVAR(uint32_t, G_BOSS_CAM_ACTIVE) == 0)
        return (int32_t)gdl_call_i4(FN_PLAYER_SCREEN_EDGE_LIMIT, GVAR(uint32_t, player), move_addr, 0, 0);

    if (!(cam[0xA4 / 4] <= cam[0x8C / 4]))
        slide = 0;
    before = MBWorldSphereFrustumDistance(pos, *(const float *)(GPTR(const uint8_t, player) + PLAYER_RADIUS) * 1.5f, cam);
    target[0] = pos[0] + move[0];
    target[1] = pos[1] + move[1];
    target[2] = pos[2] + move[2];
    after = MBWorldSphereFrustumDistance(target, *(const float *)(GPTR(const uint8_t, player) + PLAYER_RADIUS) * 1.5f, cam);
    if (!(after < 0.0f))
        return 0;
    if (!(after < before))
        return 0;

    flags = GVAR(uint32_t, G_MB_EDGE_FLAGS);
    side = flags & (MB_EDGE_LEFT | MB_EDGE_RIGHT);
    if (slide == 0 || (side != 0 && (flags & (MB_EDGE_TOP | MB_EDGE_BOTTOM)) != 0) || (flags & MB_EDGE_NEAR) != 0) {
        *(uint32_t *)&move[0] = 0;
        *(uint32_t *)&move[1] = 0;
        *(uint32_t *)&move[2] = 0;
        return 1;
    }
    if (flags == 0)
        return 1;

    MatInverseTransformPoint(pos, local, cam);
    delta[0] = view_pos[0] - local[0];
    delta[1] = view_pos[1] - local[1];
    delta[2] = view_pos[2] - local[2];
    if (side != 0)
        delta[0] = 0.0f;
    else if (flags & (MB_EDGE_TOP | MB_EDGE_BOTTOM))
        delta[1] = 0.0f;
    if (delta[2] < 0.0f) {
        if (flags & (MB_EDGE_BOTTOM | MB_EDGE_LEFT | MB_EDGE_RIGHT))
            delta[2] = 0.0f;
    } else if (0.0f < delta[2]) {
        if (flags & (MB_EDGE_TOP | MB_EDGE_LEFT | MB_EDGE_RIGHT))
            delta[2] = 0.0f;
    }
    {
        float x = local[0] + delta[0];
        float y = local[1] + delta[1];
        float z = local[2] + delta[2];

        view_pos[0] = x;
        view_pos[1] = y;
        view_pos[2] = z;
    }
    MatTransformPoint(view_pos, target, cam);
    move[0] = target[0] - pos[0];
    move[1] = target[1] - pos[1];
    move[2] = target[2] - pos[2];
    return 1;
}
