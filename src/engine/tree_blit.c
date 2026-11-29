/* MB renderer: 2D blit records and the nodes that carry them.
 *
 * Blits live in a fixed pool (G_MB_BLIT_POOL).  A blit-list node (type 9)
 * and a billboard node (type 8) keep their blits in a doubly linked list
 * that starts at the node's payload. */
#include "gdl_fp.h"
#include "math/gdl_fpx.h"
#include "mb_tree.h"
#include "os/gdl_os.h"

#define NODE(a) GPTR(MBNode, a)
#define BLIT(a) GPTR(MBBlit, a)

/* 0x800ACBA4
 * Move the x, y, u and v of a clip vertex (floats 0, 1, 3, 4) the fraction t
 * of the way towards those of b. */
void MBBlitVertexLerp(float *a, const float *b, float t)
{
    static const int k[4] = { 0, 1, 3, 4 };
    static const uint32_t pc[4] = { 0x800ACBACu, 0x800ACBC4u, 0x800ACBD8u, 0x800ACBECu }; /* SUB.S; MADD.S at +8 (+4 after the first) */
    FX_DECL(fx);
    for (int i = 0; i < 4; i++) {
        const float d = FX_SUB(fx, pc[i], b[k[i]], a[k[i]]);
        a[k[i]] = FX_MADD(fx, pc[i] + (i ? 4u : 8u), d, t, a[k[i]]);
    }
    FX_SYNC(fx);
}

/* 0x800AD654
 * Scene walk, node type 8: queue the billboard on the alpha sort list with
 * the squared distance of its view-space position as the key. */
int32_t MBNodeBillboard(gaddr node, gaddr matrix)
{
    FX_DECL(fx);
    const float *m = GPTR(const float, matrix);
    float key = FX_MUL(fx, 0x800AD668u, m[10], m[10]);
    gdl_guest_regs r = { { matrix, 0, node, 0 } };

    key = FX_MADD(fx, 0x800AD670u, m[9], m[9], key);
    key = FX_MADD(fx, 0x800AD678u, m[11], m[11], key);
    r.a[3] = gdl_fbits(key);
    FX_SYNC(fx);
    gdl_guest_frame(0x28); /* the original's frame: MBAlphaSortAdd runs at its stack pointer */
    gdl_guest_call(FN_MB_ALPHA_SORT_ADD, &r);
    gdl_guest_frame_release();
    return 0;
}

/* 0x800AD698
 * Find a blit record: the first free one among those in use, else the next
 * unused one.  The pool holds 0x17F usable records; beyond that FatalError
 * is called and 0 returned.  The record is not marked as taken here. */
gaddr MBBlitAlloc(void)
{
    int32_t count = GVAR(int32_t, G_MB_BLIT_COUNT);
    int32_t index = 0;

    while (index < count && (int8_t)BLIT(G_MB_BLIT_POOL + (uint32_t)index * 0x50u)->hidden != MB_BLIT_FREE)
        index++;
    if (index >= MB_BLIT_POOL_MAX) {
        gdl_call_i4(FN_FATAL_ERROR, 0x80133A00u, (uint32_t)index, 0, 0); /* "Attempt to add > %ld blits" */
        return 0;
    }
    if (index >= GVAR(int32_t, G_MB_BLIT_COUNT))
        GVAR(int32_t, G_MB_BLIT_COUNT) += 1;
    return G_MB_BLIT_POOL + (uint32_t)index * 0x50u;
}

/* 0x800AD738
 * Unlink a blit from its node and mark the record free. */
void MBFreeBlit(gaddr blit)
{
    MBBlit *b = BLIT(blit);
    gaddr prev;

    if (blit == 0 || MB_BLIT_OWNER(b) == 0)
        return;
    prev = MB_BLIT_PREV(b);
    b->hidden = MB_BLIT_FREE;
    if (prev != 0) {
        BLIT(prev)->next = b->next;
        if (b->next != 0)
            MB_BLIT_PREV(BLIT(b->next)) = MB_BLIT_PREV(b);
    } else {
        NODE(MB_BLIT_OWNER(b))->payload = b->next;
        if (b->next != 0)
            MB_BLIT_PREV(BLIT(b->next)) = 0;
    }
    b->next = 0;
}

/* 0x800AD79C
 * Create a blit at the end of a node's list (node 0: the default blit-list
 * node).  x, y are design-space coordinates (512 x 384); a non-negative y is
 * measured from the bottom.  Width and height -1 mean "texture size".
 * Returns 0 when there is no node or no free record. */
gaddr MBAddBlit(gaddr node, uint32_t texture, int16_t x, int32_t y, int16_t width, int16_t height)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr blit, tail;
    MBBlit *b;
    uint32_t *colours;
    int i;

    if (node == 0)
        node = GVAR(gaddr, G_MB_BLIT_NODE);
    blit = MBBlitAlloc();
    if (node == 0 || blit == 0)
        return 0;
    b = BLIT(blit);

    tail = NODE(node)->payload;
    if (tail == 0) {
        NODE(node)->payload = blit;
        MB_BLIT_PREV(b) = 0;
    } else {
        while (BLIT(tail)->next != 0)
            tail = BLIT(tail)->next;
        BLIT(tail)->next = blit;
        MB_BLIT_PREV(b) = tail;
    }
    b->next = 0;
    MB_BLIT_OWNER(b) = node;
    b->texture = texture;
    b->x = x;
    if (y < 0)
        b->y = (int16_t)y;
    else
        b->y = (int16_t)(0x180 - y);
    b->width = width;
    b->transparency = 0;
    b->tex_rect[0] = 0.0f;
    b->tex_rect[2] = 0.0f;
    b->hidden = MB_BLIT_VISIBLE;
    b->flags = 0;
    b->z = 1.0f;
    b->tex_rect[1] = 1.0f;
    b->tex_rect[3] = 1.0f;
    b->height = height;
    colours = (uint32_t *)((uint8_t *)b + 0x24); /* four corner colours, +24 .. +30 */
    for (i = 3; i >= 0; i--)
        colours[i] = 0xFFFFFF;
    *(float *)((uint8_t *)b + 0x34) = 1.0f;
    *(float *)((uint8_t *)b + 0x38) = 1.0f;
    *(float *)((uint8_t *)b + 0x3C) = 0.5f;
    *(float *)((uint8_t *)b + 0x40) = 0.5f;
    return blit;
}

/* 0x800AD8EC
 * Create a billboard node (type 8) with one blit of the given texture.
 * parent 0: G_MB_LAYER_NODE.  f34 and f38 go to the blit's floats at +34 and
 * +38; flags become the node flags.  Returns the node (0 if none). */
gaddr MBNewBillboardNode(gaddr parent, gaddr matrix, uint32_t texture, float f34, float f38, uint32_t flags)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr node, blit;

    if (parent == 0)
        parent = GVAR(gaddr, G_MB_LAYER_NODE);
    node = MBNewNode(parent, matrix, MB_NODE_BILLBOARD);
    if (node != 0) {
        NODE(node)->flags = flags;
        blit = MBAddBlit(node, texture, 0, 0, 0, 0);
        NODE(node)->payload = blit;
        if (blit != 0) {
            *(float *)((uint8_t *)BLIT(blit) + 0x34) = f34;
            *(float *)((uint8_t *)BLIT(blit) + 0x38) = f38;
        }
        MB_NODE_OBJECT_ID(NODE(node)) = texture;
    }
    return node;
}

/* 0x800AD97C
 * Create an empty blit-list node (type 9) under parent. */
gaddr MBNewBlitListNode(gaddr parent)
{
    gaddr node = MBNewNode(parent, G_MB_IDENTITY_MATRIX, MB_NODE_BLIT_LIST);

    if (node != 0) {
        NODE(node)->flags = 0;
        NODE(node)->payload = 0;
        MB_NODE_OBJECT_ID(NODE(node)) = 0;
    }
    return node;
}

/* 0x800AD9B4
 * Clear the blit pool.  With create_node a top-level blit-list node is made
 * and becomes the default one (flag bit 2 set); otherwise there is none.
 * (A failed node allocation is not checked: the flag store then goes
 * through a null pointer, as in the original.) */
void MBInitBlits(int32_t create_node)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    OsMemset(GPTR(void, G_MB_BLIT_POOL), 0, 0x7800);
    GVAR(uint32_t, G_MB_BLIT_POOL) = 0xFFFFFFFFu;
    GVAR(int32_t, G_MB_BLIT_COUNT) = 0;
    if (create_node) {
        gaddr node = MBNewBlitListNode(0);
        uint32_t flags = NODE(node)->flags;
        GVAR(gaddr, G_MB_BLIT_NODE) = node;
        NODE(node)->flags = flags | 4;
    } else {
        GVAR(gaddr, G_MB_BLIT_NODE) = 0;
    }
}

/* 0x800ADA2C
 * Add a blit of the named texture, at its own size, to the default
 * blit-list node. */
gaddr MBAddBlitByName(gaddr name, int16_t x, int32_t y)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t texture = gdl_call_i4(FN_MB_TEXTURE_FIND, name, 0, 1, 0);

    return MBAddBlit(0, texture, x, y, -1, -1);
}

/* 0x800ADA84
 * Give a blit the named texture. */
void MBBlitSetTextureByName(gaddr blit, gaddr name)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t texture = gdl_call_i4(FN_MB_TEXTURE_FIND, name, 0, 1, 0);

    BLIT(blit)->texture = texture;
}

/* 0x800AD3E8 (no callers in the executable)
 * Set a blit's texture rectangle from texel bounds of its texture: top and
 * bottom rows (as 1 - row / (height - 1)), left and right columns (as
 * column / (width - 1)).  A negative bound means the texture edge.  A
 * doubled texture (flag 0x01) counts twice the stored size. */
void mb_tree_800ad3e8(gaddr blit, int32_t top, int32_t bottom, int32_t left, int32_t right)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    MBBlit *b = BLIT(blit);
    FX_DECL(fx);
    const MBTexture *tex = GPTR(const MBTexture, gdl_call_i4(FN_MB_TEXTURE_RECORD, b->texture, 0, 0, 0));
    int32_t w = tex->width, h = tex->height;

    if (tex->flags & 0x01) {
        w <<= 1;
        h <<= 1;
    }
    w -= 1;
    h -= 1;
    /* each bound: CVT.S.W of the bound, CVT.S.W of the size, DIV.S (and SUB.S from 1) */
    if (top >= 0) {
        float n = FX_CVT_S_W(fx, 0x800AD450u, top), d = FX_CVT_S_W(fx, 0x800AD458u, h);
        b->tex_rect[0] = FX_SUB(fx, 0x800AD468u, 1.0f, FX_DIV(fx, 0x800AD45Cu, n, d));
    } else {
        b->tex_rect[0] = 0.0f;
    }
    if (bottom >= 0) {
        float n = FX_CVT_S_W(fx, 0x800AD484u, bottom), d = FX_CVT_S_W(fx, 0x800AD48Cu, h);
        b->tex_rect[1] = FX_SUB(fx, 0x800AD49Cu, 1.0f, FX_DIV(fx, 0x800AD490u, n, d));
    } else {
        b->tex_rect[1] = 1.0f;
    }
    if (left >= 0) {
        float n = FX_CVT_S_W(fx, 0x800AD4C0u, left), d = FX_CVT_S_W(fx, 0x800AD4C8u, w);
        b->tex_rect[2] = FX_DIV(fx, 0x800AD4CCu, n, d);
    } else {
        b->tex_rect[2] = 0.0f;
    }
    if (right >= 0) {
        float n = FX_CVT_S_W(fx, 0x800AD4E0u, right), d = FX_CVT_S_W(fx, 0x800AD4E8u, w);
        b->tex_rect[3] = FX_DIV(fx, 0x800AD4F0u, n, d);
    } else {
        b->tex_rect[3] = 1.0f;
    }
    FX_SYNC(fx);
}
