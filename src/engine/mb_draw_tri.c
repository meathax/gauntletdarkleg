/* MB renderer, mesh drawing: the packed triangle writers of the C draw path.  Each takes three screen vertices
 * (MBTriVert) and writes one Voodoo "packed triangle" packet to the command FIFO of the current Glide context:
 * a header word, then per vertex x, y, colour, 1/w, s, t.  The four variants differ in how the colour word is
 * made (alpha in the top byte, or the float bits as they are, or one value for all four colour channels) and in
 * whether a sample counter lets only every n-th triangle through. */
#include "gdl_fp.h"
#include "mb_draw.h"
#ifdef GDL_NATIVE_RENDERER
#include "native_renderer.h"
#endif

#define U32(a) GVAR(uint32_t, (a))
#define G_GR_CUR_GC 0x8025821Cu     /* gaddr: current Glide context */
#define STR_TRI_FIFO_FILE 0x80135390u /* the source file name these writers pass to the room routine */
#define G_TRI_SAMPLE_COUNT 0x80157E74u /* s32: triangles seen since the last one written by MBEmitTriPackedSampled */

/* The room routine is called with the file name and line the Glide macro passes. */
static void tri_room(gaddr gc, uint32_t bytes)
{
    if ((int32_t)U32(gc + 0x37C) < (int32_t)bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, bytes, STR_TRI_FIFO_FILE, 0x1E3, 0);
}

/* The colour word of a vertex: the alpha value (0..255 as a float) in the top byte. */
static uint32_t alpha_top(gaddr v) { return (uint32_t)(int32_t)GVAR(float, v + 8) << 24; }

/* One vertex of a packed triangle packet: x, y, colour word, w, s, t (vertex fields 0, 1, [colour], 5, 3, 4). */
static gaddr put_vertex(gaddr p, gaddr v, uint32_t colour)
{
    U32(p) = U32(v);
    U32(p + 4) = U32(v + 4);
    U32(p + 8) = colour;
    U32(p + 12) = U32(v + 20);
    U32(p + 16) = U32(v + 12);
    U32(p + 20) = U32(v + 16);
    return p + 24;
}

/* 0x800B3984
 * Packed triangle, header 0x1180A8CB: the colour word is the vertex alpha converted to an integer in the top
 * byte.  Writes 19 words. */
void MBEmitTriPackedC(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled()) {
        void gr_native_submit_packed_triangle(const void *, const void *, const void *, uint32_t);
        gr_native_submit_packed_triangle(a, b, c, 0);
        return;
    }
#endif
    gaddr gc = U32(G_GR_CUR_GC), p;

    tri_room(gc, 0x4C);
    p = U32(gc + 0x374);
    U32(p) = 0x1180A8CBu;
    p += 4;
    p = put_vertex(p, gdl_guest(a), alpha_top(gdl_guest(a)));
    p = put_vertex(p, gdl_guest(b), alpha_top(gdl_guest(b)));
    p = put_vertex(p, gdl_guest(c), alpha_top(gdl_guest(c)));
    U32(gc + 0x374) = p;
    U32(gc + 0x37C) = U32(gc + 0x37C) - 0x4C;
}

/* 0x800B3B0C
 * The same packet with header 0x1180ACCB: the third vertex word goes out as it is (a float). */
void MBEmitTriPackedRaw(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled()) {
        void gr_native_submit_packed_triangle(const void *, const void *, const void *, uint32_t);
        gr_native_submit_packed_triangle(a, b, c, 2);
        return;
    }
#endif
    gaddr gc;
    uint32_t ca = U32(gdl_guest(a) + 8), cb = U32(gdl_guest(b) + 8), cc = U32(gdl_guest(c) + 8), p;

    gc = U32(G_GR_CUR_GC);
    tri_room(gc, 0x4C);
    p = U32(gc + 0x374);
    U32(p) = 0x1180ACCBu;
    p += 4;
    p = put_vertex(p, gdl_guest(a), ca);
    p = put_vertex(p, gdl_guest(b), cb);
    p = put_vertex(p, gdl_guest(c), cc);
    U32(gc + 0x374) = p;
    U32(gc + 0x37C) = U32(gc + 0x37C) - 0x4C;
}

/* One vertex of the grey packet: x, y, the same value four times (the four colour channels), w, s, t. */
static gaddr put_vertex_grey(gaddr p, gaddr v)
{
    U32(p) = U32(v);
    U32(p + 4) = U32(v + 4);
    U32(p + 8) = U32(v + 8);
    U32(p + 12) = U32(v + 8);
    U32(p + 16) = U32(v + 8);
    U32(p + 20) = U32(v + 8);
    U32(p + 24) = U32(v + 20);
    U32(p + 28) = U32(v + 12);
    U32(p + 32) = U32(v + 16);
    return p + 36;
}

/* 0x800B3C88
 * Packed triangle, header 0x0180ACCB: the third vertex word is sent four times (all four colour channels).
 * Writes 28 words. */
void MBEmitTriPackedGrey(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled()) {
        void gr_native_submit_packed_triangle(const void *, const void *, const void *, uint32_t);
        gr_native_submit_packed_triangle(a, b, c, 1);
        return;
    }
#endif
    gaddr gc = U32(G_GR_CUR_GC), p;

    tri_room(gc, 0x70);
    p = U32(gc + 0x374);
    U32(p) = 0x0180ACCBu;
    p += 4;
    p = put_vertex_grey(p, gdl_guest(a));
    p = put_vertex_grey(p, gdl_guest(b));
    p = put_vertex_grey(p, gdl_guest(c));
    U32(gc + 0x374) = p;
    U32(gc + 0x37C) = U32(gc + 0x37C) - 0x70;
}

/* 0x800B3E58
 * MBEmitTriPackedC for every n-th call only: a counter (G_TRI_SAMPLE_COUNT) is stepped, and the packet is
 * written (and the counter cleared) once it has reached `every`. */
void MBEmitTriPackedSampled(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c, int32_t every)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t n = (int32_t)U32(G_TRI_SAMPLE_COUNT) + 1;

    U32(G_TRI_SAMPLE_COUNT) = (uint32_t)n;
    if (n < every)
        return;
    U32(G_TRI_SAMPLE_COUNT) = 0;
    MBEmitTriPackedC(a, b, c);
}
