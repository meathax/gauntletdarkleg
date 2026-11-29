/* Particle systems, part 7 (0x800BF428 .. , 0x800C131C): the tree walker's entry for a particle-system node and the packet sink. */
#include "gdl_fp.h"
#include "mb_psys.h"
#ifdef GDL_NATIVE_RENDERER
#include "native_renderer.h"
#include <stdlib.h>
#endif

#define FN_GR_MAKE_ROOM 0x80105CF0u        /* _grCommandTransportMakeRoom(bytes, file, line) */
#define G_GR_CUR_GC 0x8025821Cu            /* gaddr: Glide context; +0x374 FIFO write pointer, +0x37C bytes of room */
#define S_NODE_PSYS_NO_SYSTEM 0x80135BD8u  /* "MBNodePsys: no psys" */
#define S_EMIT_TRIANGLE_FILE 0x80135C4Cu   /* source file name for the FIFO room request */
#define G_PSYS_ONLY_ID 0x80157F24u         /* u32: 0 = draw every system, else only the system with this id (debug) */

/* 0x800BF428 MBNodePsys: the tree walker's handler for a particle-system node.  Marks the node drawn (result bit 0x10) and
 * either defers it to the transparent lists (node flags 0x100400: by distance, 0x800: by sort key) or draws it now.
 * `draw` is non-zero in the drawing pass.  Returns 0, 1 (node without a system) or the result of the draw. */
int32_t MBNodePsys(gaddr node, gaddr matrix, float dist_base, float bias, int32_t draw)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr psys = GVAR(uint32_t, node + 0x14);
    if (psys == 0) {
        gdl_call_i4(FN_DEBUG_PRINTF, S_NODE_PSYS_NO_SYSTEM, 0, 0, 0);
        return 1;
    }
    uint32_t only = GVAR(uint32_t, G_PSYS_ONLY_ID);
    if (only != 0 && only != GVAR(uint32_t, psys)) return 0;

    GVAR(uint8_t, node + 1) |= 0x10;
    uint32_t mask = GVAR(uint32_t, node + 4) & 0x100C00u;
    if (mask != 0 && (draw != 0 || (mask & 0x100400u) != 0)) {
        float d2 = dist_base;
        if (dist_base == 0.0f) {
            float y = GVAR(float, matrix + 0x28);
            float s = y * y;
            s = s + GVAR(float, matrix + 0x24) * GVAR(float, matrix + 0x24);
            d2 = s + GVAR(float, matrix + 0x2C) * GVAR(float, matrix + 0x2C);
        }
        if ((mask & 0x100400u) != 0) {
            float z = (GVAR(float, matrix + 0x2C) - 8.0f) * 16.0f;
            if (z < 255.0f && MBAlphaDistAdd(GPTR(float, matrix), 0, node, d2 + bias) != 0) return 0;
        }
        if (draw != 0 && (GVAR(uint32_t, node + 4) & 0x800u) != 0) {
            d2 = d2 + bias;
            if (MBAlphaSortAdd(GPTR(float, matrix), 0, node, d2) != 0) return 0;
        }
    }
    return MBDrawPsys(node, matrix);
}

/* 0x800C131C MBEmitTriangle: writes a 0x4C-byte type-3 packet (header 0x0180A8CB, then the six words of each of the three
 * 24-byte vertices in the order 0, 1, 2, 5, 3, 4) to the Glide command FIFO, asking for room first when the FIFO is nearly
 * full. */
void MBEmitTriangle(gaddr v0, gaddr v1, gaddr v2)
{
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled()) {
        const float *vertices[3] = { GPTR(const float, v0), GPTR(const float, v1), GPTR(const float, v2) };
        void gr_native_submit_xform_triangle(const float *, const float *, const float *, const uint32_t *);
        gr_native_submit_xform_triangle(vertices[0], vertices[1], vertices[2], 0);
        return;
    }
#endif
    gaddr gc = GVAR(uint32_t, G_GR_CUR_GC);
    gaddr fifo = GVAR(uint32_t, gc + 0x374);
    int32_t room = GVAR(int32_t, gc + 0x37C) - 0x4C;
    if (room < 0) {
        gdl_call_i4(FN_GR_MAKE_ROOM, 0x4C, S_EMIT_TRIANGLE_FILE, v2, 0);
        fifo = GVAR(uint32_t, gc + 0x374);
        room = GVAR(int32_t, gc + 0x37C) - 0x4C;
    }
    GVAR(int32_t, gc + 0x37C) = room;
    static const uint8_t order[6] = { 0, 1, 2, 5, 3, 4 };
    gaddr verts[3] = { v0, v1, v2 };
    GVAR(uint32_t, fifo) = 0x0180A8CBu;
    gaddr out = fifo + 4;
    for (int v = 0; v < 3; v++)
        for (int i = 0; i < 6; i++, out += 4) GVAR(uint32_t, out) = GVAR(uint32_t, verts[v] + order[i] * 4u);
    GVAR(uint32_t, gc + 0x374) = fifo + 0x4C;
}
