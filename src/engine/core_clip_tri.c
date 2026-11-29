/* Triangle clipper of the MB C drawing path: clips one transformed triangle
 * against the planes named in a flag word, one plane per recursion level,
 * creating the new vertices with MBClipNewVertex, and emits what is left. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_psys.h"

/* Parameter of the intersection of a triangle edge V -> W with the plane:
 * how far V is from the plane divided by how far apart V and W are.  For the
 * near plane (z_plane) the distances are z differences; for a side plane they
 * are z * slope - coordinate.  1 when the edge is parallel to the plane. */
static float clip_param(int z_plane, float limit, float zv, float cv, float zw, float cw)
{
    float num, den;

    if (z_plane) {
        num = limit - zv;
        den = zw - zv;
    } else {
        float dw;

        num = zv * limit - cv;
        dw = zw * limit - cw;
        den = num - dw;
    }
    if (den != 0.0f)
        return num / den;
    return 1.0f;
}

/* 0x800A3EC8
 * Clip a triangle (vertex indices i0, i1, i2 into the transformed vertex
 * array) against the planes in `planes` (MB_CLIP_* bits).  The lowest plane in
 * the order near, right, left, top (bit 8), bottom (bit 0x10) is handled at
 * this level: the triangle's vertices are classified (bit 0 = first vertex is
 * on the visible side, bit 1 = second, bit 2 = third); nothing visible ends
 * the work, a fully visible triangle goes on unchanged, and otherwise one or
 * two triangles are made by moving the outside vertices to new ones on the
 * plane.  The remaining planes are handled by recursion on each resulting
 * triangle; with no plane left the triangles are emitted to the FIFO.
 * next_vert is the first free index in the vertex array for new vertices (a
 * recursion level that makes a second triangle starts from the same value as
 * the first).  Note: with no bit of 1, 2, 4, 8 in `planes` the bottom plane is
 * taken and its bit toggled, even when it was not set. */
void MBClipTriangle(uint32_t planes, uint32_t i0, uint32_t i1, uint32_t i2, uint32_t next_vert)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t a = i0, b = i1, c = i2;     /* first output triangle */
    uint32_t a2 = i0, b2 = i1, c2 = i2;  /* second output triangle, when there is one */
    int second = 0;
    int z_plane = 0;
    gaddr base = GVAR(gaddr, G_MB_XFORM_VERTS);
    const MBXformVert *va = GPTR(const MBXformVert, base + i0 * (uint32_t)sizeof(MBXformVert));
    const MBXformVert *vb = GPTR(const MBXformVert, base + i1 * (uint32_t)sizeof(MBXformVert));
    const MBXformVert *vc = GPTR(const MBXformVert, base + i2 * (uint32_t)sizeof(MBXformVert));
    float za = va->z, zb = vb->z, zc = vc->z;
    float limit, ca, cb, cc;
    uint32_t inside;
    const MBView *view;

    if (planes & 1) {
        planes ^= 1;
        z_plane = 1;
        cc = 0.0f; cb = cc; ca = cb;
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        limit = view->near_z;
        inside = !(za < limit) ? 1u : 0u;
        if (limit <= zb) inside |= 2;
        if (limit <= zc) inside |= 4;
    } else if (planes & 2) {
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        limit = view->tan_h;
        ca = va->x; cb = vb->x; cc = vc->x;
        planes ^= 2;
        inside = !(za * limit < ca) ? 1u : 0u;
        if (cb <= zb * limit) inside |= 2;
        if (cc <= zc * limit) inside |= 4;
    } else if (planes & 4) {
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        planes ^= 4;
        limit = -view->tan_h;
        ca = va->x; cb = vb->x; cc = vc->x;
        inside = !(ca < za * limit) ? 1u : 0u;
        if (zb * limit <= cb) inside |= 2;
        if (zc * limit <= cc) inside |= 4;
    } else if (planes & 8) {
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        limit = view->tan_v;
        ca = va->y; cb = vb->y; cc = vc->y;
        planes ^= 8;
        inside = !(za * limit < ca) ? 1u : 0u;
        if (cb <= zb * limit) inside |= 2;
        if (cc <= zc * limit) inside |= 4;
    } else {
        view = GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW));
        planes ^= 0x10;
        limit = -view->tan_v;
        ca = va->y; cb = vb->y; cc = vc->y;
        inside = !(ca < za * limit) ? 1u : 0u;
        if (zb * limit <= cb) inside |= 2;
        if (zc * limit <= cc) inside |= 4;
    }

    switch (inside) {
    case 0:
        return;
    case 1: /* only the first vertex is visible */
        b = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, za, ca, zb, cb), (int32_t)a, (int32_t)b, (int32_t)next_vert++);
        c = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, za, ca, zc, cc), (int32_t)a, (int32_t)c, (int32_t)next_vert++);
        break;
    case 2: /* only the second */
        a = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zb, cb, za, ca), (int32_t)b, (int32_t)a, (int32_t)next_vert++);
        c = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zb, cb, zc, cc), (int32_t)b, (int32_t)c, (int32_t)next_vert++);
        break;
    case 3: { /* the first two: a quad, as two triangles */
        uint32_t p, q;

        p = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zb, cb, zc, cc), (int32_t)b, (int32_t)c, (int32_t)next_vert++);
        q = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, za, ca, zc, cc), (int32_t)a2, (int32_t)c2, (int32_t)next_vert++);
        c = p;
        c2 = q;
        b2 = p;
        second = 1;
        break;
    }
    case 4: /* only the third */
        a = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zc, cc, za, ca), (int32_t)c, (int32_t)a, (int32_t)next_vert++);
        b = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zc, cc, zb, cb), (int32_t)c, (int32_t)b, (int32_t)next_vert++);
        break;
    case 5: { /* the first and the third */
        uint32_t p, q;

        p = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, za, ca, zb, cb), (int32_t)a, (int32_t)b, (int32_t)next_vert++);
        b = p;
        q = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zc, cc, zb, cb), (int32_t)c2, (int32_t)b2, (int32_t)next_vert++);
        b2 = q;
        a2 = p;
        second = 1;
        break;
    }
    case 6: { /* the second and the third */
        uint32_t p, q;

        p = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zb, cb, za, ca), (int32_t)b, (int32_t)a, (int32_t)next_vert++);
        a = p;
        q = (uint32_t)MBClipNewVertex(clip_param(z_plane, limit, zc, cc, za, ca), (int32_t)c2, (int32_t)a2, (int32_t)next_vert++);
        a2 = q;
        b2 = p;
        second = 1;
        break;
    }
    default: /* 7: all visible */
        break;
    }

    if (planes != 0) {
        MBClipTriangle(planes, a, b, c, next_vert);
        if (second)
            MBClipTriangle(planes, a2, b2, c2, next_vert);
    } else {
        uint32_t t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        uint32_t t1;
        gaddr verts = GVAR(gaddr, G_MB_XFORM_VERTS);

        MBEmitTriangle(verts + c * (uint32_t)sizeof(MBXformVert), verts + b * (uint32_t)sizeof(MBXformVert),
                    verts + a * (uint32_t)sizeof(MBXformVert));
        if (second) {
            verts = GVAR(gaddr, G_MB_XFORM_VERTS);
            MBEmitTriangle(verts + c2 * (uint32_t)sizeof(MBXformVert), verts + b2 * (uint32_t)sizeof(MBXformVert),
                        verts + a2 * (uint32_t)sizeof(MBXformVert));
        }
        t1 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
        GVAR(uint32_t, MBC_STAT_TRI_EMIT_TICKS) = GVAR(uint32_t, MBC_STAT_TRI_EMIT_TICKS) + (t1 - t0);
        GVAR(uint32_t, MBC_STAT_TRIS_FROM_CLIPPER) = GVAR(uint32_t, MBC_STAT_TRIS_FROM_CLIPPER) + (second ? 2u : 1u);
    }
}
