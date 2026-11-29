/* Triangle clipping of the C drawing path of the MB renderer. */
#include "gdl_fp.h"
#include "mb_core.h"

/* 0x800A4624
 * Make the vertex where the edge a -> b crosses a clip plane, at parameter t
 * (0 = a, 1 = b), in slot "out" of the transformed-vertex array, and return
 * that slot.  View-space position and the shade term are interpolated
 * linearly; the texture terms, which are stored divided by z, are
 * interpolated as s * z and divided again.  The new vertex is projected with
 * the current view (1 / z, or 65535 when z is exactly 0) and its screen
 * position is snapped by adding and subtracting 2^20.
 *
 * The slots may coincide: every value is read at the point where the
 * original reads it, after the earlier stores. */
int32_t MBClipNewVertex(float t, int32_t a_index, int32_t b_index, int32_t out_index)
{
    MBXformVert *base = GPTR(MBXformVert, GVAR(gaddr, G_MB_XFORM_VERTS));
    const MBXformVert *a = base + a_index;
    const MBXformVert *b = base + b_index;
    MBXformVert *out = base + out_index;
    const MBView *view;
    const float snap = 1048576.0f; /* 2^20 */
    float av, z, w, sx, sy, p;

    av = a->x;
    out->x = (b->x - av) * t + av;
    av = a->y;
    out->y = (b->y - av) * t + av;
    av = a->z;
    out->z = (b->z - av) * t + av;
    av = a->shade;
    p = (b->shade - av) * t + av;
    z = out->z;
    out->shade = p;
    view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
    if (z == 0.0f)
        w = 65535.0f;
    else
        w = 1.0f / z;

    out->sx = out->x * w * view->xscale + view->xcenter;
    sy = out->y;
    sx = out->sx;
    sy = sy * w;
    sx = sx + snap;
    sy = sy * view->yscale + view->ycenter;
    out->sy = sy;
    sy = sy + snap;
    sx = sx - snap;
    sy = sy - snap;
    out->sx = sx;
    out->sy = sy;

    p = a->z * a->s_over_z;
    out->s_over_z = ((b->z * b->s_over_z - p) * t + p) * w;
    p = a->z * a->t_over_z;
    out->t_over_z = ((b->z * b->t_over_z - p) * t + p) * w;
    out->w = w * view->wscale;
    return out_index;
}
