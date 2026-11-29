/* World-space polygon lists of the MB renderer (scene node types 6 and 7):
 * polygon instances with up to four vertices each, grouped under headers. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "os/gdl_os.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

/* 0x800A5108
 * Scale a texture coordinate pair for a non-square texture: the coordinate
 * along the long side is multiplied by 1, the other by short / long, so that
 * a design-space square stays square.  A negative texture id leaves the
 * coordinates alone.  u is stored before v is read. */
void MBPolyScaleUV(int32_t texture_id, float *u, float *v)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const MBTexture *tex;
    float ratio, scale_v;

    if (texture_id < 0)
        return;
    tex = GPTR(const MBTexture, MBTextureRecord(texture_id));
    ratio = gfp_cvt_s_w((int32_t)tex->width, 0x800A5138u);
    ratio = gfp_div(ratio, gfp_cvt_s_w((int32_t)tex->height, 0x800A5140u), 0x800A5144u);
    scale_v = 1.0f;
    if (gfp_lt(1.0f, ratio, 0x800A5150u)) {
        scale_v = gfp_div(1.0f, ratio, 0x800A515Cu);
        ratio = 1.0f;
    }
    *u = gfp_mul(*u, ratio, 0x800A5168u);
    *v = gfp_mul(*v, scale_v, 0x800A5174u);
}

/* 0x800A5190
 * Give a polygon instance a texture.  The texture coordinates of its vertices
 * are reset to the default corners for its vertex count (table of four pairs
 * per count, starting at three vertices) and scaled with MBPolyScaleUV.  A
 * negative id removes the texture and zeroes the coordinates. */
void MBPolySetTexture(MBPoly *poly, int32_t texture_id)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t count = poly->vert_count;
    MBPolyVert *vert = GPTR(MBPolyVert, poly->verts);
    int32_t i;

    if (texture_id < 0) {
        poly->texture = 0;
        for (i = 0; i < count; i++, vert++) {
            *(uint32_t *)&vert->u = 0;
            *(uint32_t *)&vert->v = 0;
        }
        return;
    }
    poly->texture = texture_id;
    if (count > 0) {
        const float *corner = (const float *)((const uint8_t *)gdl_host(G_MB_POLY_DEFAULT_UV) + (count - 3) * 32);

        for (i = 0; i < count; i++, vert++, corner += 2) {
            float u = corner[0];
            float v = corner[1];

            vert->u = u;
            vert->v = v;
            MBPolyScaleUV(texture_id, &vert->u, &vert->v);
        }
    }
}

/* 0x800A5268
 * Set the vertex count of a polygon instance and, when positions are given
 * (count x 3 floats), copy them into its vertices and clear the per-vertex
 * word at +0x14.  The count is stored as a byte but used in full. */
void MBPolySetVerts(MBPoly *poly, int32_t count, const float *positions)
{
    MBPolyVert *vert = GPTR(MBPolyVert, poly->verts);
    int32_t i;

    poly->vert_count = (int8_t)count;
    if (positions == 0)
        return;
    for (i = 0; i < count; i++, vert++, positions += 3) {
        float z;

        vert->pos[0] = positions[0];
        vert->pos[1] = positions[1];
        z = positions[2];
        vert->state = 0;
        vert->pos[2] = z;
    }
}

/* 0x800A52B8
 * Release a polygon instance: mark its four vertices unused (0x7FFF, last
 * vertex first), set its vertex count to 0 and unlink it from the list of
 * its header.  The first instance of a list has no "previous"; the list head
 * pointer of the header is then updated instead. */
void MBPolyFree(MBPoly *poly)
{
    MBPolyVert *vert = GPTR(MBPolyVert, poly->verts);
    gaddr prev, next;
    int32_t i;

    for (i = 3; i >= 0; i--)
        vert[i].state = 0x7FFF;
    prev = poly->prev;
    poly->vert_count = 0;
    if (prev != 0) {
        GPTR(MBPoly, prev)->next = poly->next;
        next = poly->next;
        if (next != 0)
            GPTR(MBPoly, next)->prev = poly->prev;
    } else {
        *GPTR(gaddr, poly->list_head) = poly->next;
        next = poly->next;
        if (next != 0)
            GPTR(MBPoly, next)->prev = 0;
    }
    poly->next = 0;
}

/* 0x800A5540
 * Take the next polygon-list header and reserve vert_count vertices for it in
 * the shared vertex pool.  Returns the header, or 0 (after the message
 * "PolyHeaderList Full") when all 16 are in use. */
gaddr MBPolyHeaderAdd(int32_t vert_count)
{
    int32_t index = GVAR(int32_t, G_MB_POLY_HEADER_COUNT);
    gaddr header;
    MBPolyHeader *h;
    int32_t used;

    if (!(index < 16)) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x80133488u /* "PolyHeaderList Full" */, 0, 0, 0);
        return 0;
    }
    header = G_MB_POLY_HEADERS + (uint32_t)index * 16;
    h = GPTR(MBPolyHeader, header);
    used = GVAR(int32_t, G_MB_POLY_VERTS_USED);
    GVAR(int32_t, G_MB_POLY_HEADER_COUNT) = index + 1;
    h->first = 0;
    h->vert_count = vert_count;
    h->verts_used = 0;
    h->verts = G_MB_POLY_VERTS + (uint32_t)used * 0x18;
    GVAR(int32_t, G_MB_POLY_VERTS_USED) = used + vert_count;
    return header;
}

/* 0x800A55CC
 * Create a polygon-list node (type 6, or type 7 when kind is 1) under a
 * parent with the identity matrix and a new header for vert_count vertices.
 * Returns the node, 0 when no node is free. */
gaddr MBNewPolyListNode(gaddr parent, int32_t vert_count, int32_t kind)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr node = gdl_call_i4(FN_MB_NEW_NODE, parent, G_MB_IDENTITY_MATRIX, kind == 1 ? 7 : MB_NODE_POLY_LIST, 0);
    MBNode *n;
    gaddr header;

    if (node == 0)
        return 0;
    n = GPTR(MBNode, node);
    header = MBPolyHeaderAdd(vert_count);
    n->flags = 0;
    n->payload = header;
    MB_NODE_OBJECT_ID(n) = 0;
    return node;
}

/* 0x800A5638
 * Reset the polygon lists: clear the instance pool (its first byte is set to
 * -1: no slot in use), the counters, and, when create is non-zero, make the default list node
 * with room for 256 vertices and flag 0x4. */
void MBPolyInit(int32_t create)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    OsMemset(gdl_host(G_MB_POLY_INSTANCES), 0, 0x1200);
    GVAR(uint8_t, G_MB_POLY_INSTANCES) = 0xFF;
    GVAR(uint32_t, G_MB_POLY_INSTANCE_COUNT) = 0;
    GVAR(uint32_t, G_MB_POLY_HEADER_COUNT) = 0;
    GVAR(uint32_t, G_MB_POLY_VERTS_USED) = 0;
    if (create != 0) {
        gaddr node = MBNewPolyListNode(0, 0x100, 0);
        MBNode *n = GPTR(MBNode, node);
        uint32_t flags = n->flags;

        GVAR(gaddr, G_MB_POLY_NODE) = node;
        n->flags = flags | 0x4;
    } else {
        GVAR(gaddr, G_MB_POLY_NODE) = 0;
    }
}

/* 0x800A5324
 * Add a polygon of 3 or 4 vertices to a polygon-list node (0: the default
 * node).  Takes the first free slot of the instance pool (128 slots; the
 * slot after the last one in use is kept marked with -1), gives it four
 * vertices from the block of the list header the first time the slot is used,
 * appends it to the list of the header and sets positions and texture.
 * Returns the instance, or 0 for a bad count, a full pool
 * ("PolyInstanceList Full") or a full vertex block
 * ("PolyInstanceList Vertlist Full"). */
gaddr MBPolyInstanceAdd(gaddr node, int32_t count, int32_t texture_id, const float *positions)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    MBPolyHeader *header;
    gaddr header_addr, poly_addr;
    MBPoly *poly;
    int32_t used, slot, i;
    gaddr first;

    if (!((uint32_t)(count - 3) < 2))
        return 0;
    if (node == 0)
        node = GVAR(gaddr, G_MB_POLY_NODE);
    used = GVAR(int32_t, G_MB_POLY_INSTANCE_COUNT);
    header_addr = GPTR(const MBNode, node)->payload;
    header = GPTR(MBPolyHeader, header_addr);
    for (slot = 0; slot < used; slot++)
        if (GPTR(const MBPoly, G_MB_POLY_INSTANCES)[slot].vert_count <= 0)
            break;
    if (!(slot < 0x80)) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x80133450u /* "PolyInstanceList Full" */, (uint32_t)count, 0, 0);
        return 0;
    }
    if (slot == GVAR(int32_t, G_MB_POLY_INSTANCE_COUNT))
        GVAR(int32_t, G_MB_POLY_INSTANCE_COUNT) = slot + 1;
    GPTR(MBPoly, G_MB_POLY_INSTANCES)[GVAR(int32_t, G_MB_POLY_INSTANCE_COUNT)].vert_count = -1;
    poly_addr = G_MB_POLY_INSTANCES + (uint32_t)slot * sizeof(MBPoly);
    poly = GPTR(MBPoly, poly_addr);
    if (poly->verts == 0 && header->vert_count < header->verts_used + 4) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x80133468u /* "PolyInstanceList Vertlist Full" */, (uint32_t)count, 0, 0);
        return 0;
    }
    {
        gaddr verts = poly->verts;

        poly->flag_01 = 0;
        poly->flag_02 = 0;
        poly->texture = 0;
        poly->colour = 0x00FFFFFF;
        poly->word_0c = 0;
        poly->word_0e = 0;
        if (verts == 0) {
            int32_t index = header->verts_used;

            poly->first_vert = index;
            poly->verts = header->verts + (uint32_t)index * sizeof(MBPolyVert);
            header->verts_used = header->verts_used + 4;
        }
    }
    for (i = 0; i < 4; i++) {
        *(uint32_t *)&GPTR(MBPolyVert, poly->verts)[i].pos[0] = 0;
        *(uint32_t *)&GPTR(MBPolyVert, poly->verts)[i].pos[1] = 0;
        *(uint32_t *)&GPTR(MBPolyVert, poly->verts)[i].pos[2] = 0;
        GPTR(MBPolyVert, poly->verts)[i].state = 0x7FFF;
    }
    first = header->first;
    if (first != 0) {
        gaddr last = first;

        while (GPTR(const MBPoly, last)->next != 0)
            last = GPTR(const MBPoly, last)->next;
        GPTR(MBPoly, last)->next = poly_addr;
        poly->prev = last;
    } else {
        header->first = poly_addr;
        poly->prev = 0;
    }
    poly->next = 0;
    poly->list_head = header_addr;
    MBPolySetVerts(poly, count, positions);
    MBPolySetTexture(poly, texture_id);
    return poly_addr;
}
