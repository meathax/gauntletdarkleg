/* gxdraw.c: _trisetup (0x8010759C), the triangle set-up of grDrawTriangle.
 * Every word sent to the Voodoo command FIFO goes through the ordered guest bus
 * with the original store PC. */
#include "glide_api.h"

#define TRI_ROOT        0x80258210u /* _GlideRoot */
#define TRI_ROOT_GC     0x8025821Cu /* _GlideRoot.curGC */
#define TRI_FILE        0x80150B1Cu /* source file name passed to the FIFO room helper */
#define TRI_MAKE_ROOM   0x80105CF0u /* _grCommandTransportMakeRoom */

int32_t _trisetup(gaddr va, gaddr vb, gaddr vc);

static void tri_make_room(gaddr frame, gaddr return_pc, uint32_t bytes, uint32_t line)
{
    gdl_guest_regs regs = {{bytes, TRI_FILE, line, 0u}};
    gdl_guest_call_at(TRI_MAKE_ROOM, &regs, 1u, return_pc, frame);
}

static void tri_put(gaddr pc, gaddr fifo, uint32_t value)
{
    gdl_guest_bus_write_at(pc, 0u, fifo, 4u, value);
}

/* A float's bits made comparable as a signed integer: negative values have
 * their magnitude bits inverted. */
static int32_t tri_sort_key(gaddr vertex)
{
    uint32_t bits = GVAR(uint32_t, vertex + 4u);
    if ((int32_t)bits < 0)
        bits ^= 0x7FFFFFFFu;
    return (int32_t)bits;
}

/* 0x8010759C: sort the vertices by y, compute the signed area (stored as
 * _GlideRoot.pool.ftemp1), reject zero-area and back-facing triangles, then
 * send the parameter mask and the three vertices (in the caller's order) as
 * FIFO packets, each followed by its triangle command.  Returns 1 when drawn,
 * 0 for zero area and -1 when culled. */
int32_t _trisetup(gaddr va, gaddr vb, gaddr vc)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint8_t saved_reg[10] = {16, 17, 18, 19, 20, 21, 22, 23, 30, 31};
    gaddr frame = gdl_guest_frame(0x58u);
    for (uint32_t i = 0u; i < 10u; ++i)
        GVAR(uint32_t, frame + 0x30u + i * 4u) = (uint32_t)gdl_guest_gpr_read64(saved_reg[i]);

    gaddr gc = GVAR(gaddr, TRI_ROOT_GC);
    uint32_t culltest = GVAR(uint32_t, gc + 0x24Cu);
    int32_t ay = tri_sort_key(va), by = tri_sort_key(vb), cy = tri_sort_key(vc);
    gaddr fa = va, fb = vb, fc = vc; /* fa lowest y ... fc highest y */

    if (ay < by) {
        if (cy < by) {
            if (ay < cy) {
                fa = va; fb = vc; fc = vb;
                culltest ^= 1u;
            } else {
                fa = vc; fb = va; fc = vb;
            }
        }
    } else if (by < cy) {
        if (ay < cy) {
            fa = vb; fb = va; fc = vc;
            culltest ^= 1u;
        } else {
            fa = vb; fb = vc; fc = va;
        }
    } else {
        fa = vc; fb = vb; fc = va;
        culltest ^= 1u;
    }

    /* MSUB.S rounds the product before the subtraction (not fused). */
    float dx_ab = GVAR(float, fa) - GVAR(float, fb);
    float dx_bc = GVAR(float, fb) - GVAR(float, fc);
    float dy_ab = GVAR(float, fa + 4u) - GVAR(float, fb + 4u);
    float dy_bc = GVAR(float, fb + 4u) - GVAR(float, fc + 4u);
    float cross_bc = dx_bc * dy_ab;
    float cross_ab = dx_ab * dy_bc;
    float area = cross_ab - cross_bc;
    GVAR(float, TRI_ROOT + 0x3Cu) = area;
    uint32_t area_bits = GVAR(uint32_t, TRI_ROOT + 0x3Cu);

    int32_t result = 0;
    if ((area_bits & 0x7FFFFFFFu) == 0u)
        goto out;
    if (GVAR(uint32_t, gc + 0x24Cu) != 0u && (int32_t)(area_bits ^ (culltest << 31)) >= 0) {
        result = -1;
        goto out;
    }

    GVAR(gaddr, frame + 0x10u) = va;
    GVAR(gaddr, frame + 0x14u) = vb;
    GVAR(gaddr, frame + 0x18u) = vc;
    GVAR(uint32_t, TRI_ROOT + 0x8Cu) += 1u;

    /* Parameter hint: the low byte selects the vertex parameters sent. */
    uint32_t hint = GVAR(uint32_t, gc + 0x35Cu) >> 10;
    uint32_t params = (hint & 0xFFu) | ((hint & 0xF000u) << 4);
    uint32_t rgb = params & 1u, alpha = (params >> 1) & 1u, z = (params >> 2) & 1u;
    uint32_t oow = (params >> 3) & 1u, w0 = (params >> 4) & 1u, st0 = (params >> 5) & 1u;
    uint32_t w1 = (params >> 6) & 1u, st1 = (params >> 7) & 1u;
    GVAR(uint32_t, frame + 0x20u) = rgb;
    GVAR(uint32_t, frame + 0x24u) = alpha;
    GVAR(uint32_t, frame + 0x28u) = z;
    uint32_t words = 2u, mask = 3u;
    if (rgb)   { words = 5u;  mask = 0x3Bu; }
    if (alpha) { words += 1u; mask |= 0x40u; }
    if (z)     { words += 1u; mask |= 0x80u; }
    if (oow)   { words += 1u; mask |= 0x100u; }
    if (w0)    { words += 1u; mask |= 0x200u; }
    if (st0)   { words += 2u; mask |= 0xC00u; }
    if (w1)    { words += 1u; mask |= 0x1000u; }
    if (st1)   { words += 2u; mask |= 0x6000u; }

    if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 8)
        tri_make_room(frame, 0x80107830u, 8u, 0x1E3u);
    {
        gaddr fifo = GVAR(gaddr, gc + 0x374u);
        tri_put(0x8010783Cu, fifo, 0x000104C1u);
        tri_put(0x80107840u, fifo + 4u, params);
        GVAR(gaddr, gc + 0x374u) += 8u;
        GVAR(uint32_t, gc + 0x37Cu) -= 8u;
    }

    uint32_t bytes = words * 4u + 4u;
    GVAR(uint32_t, frame + 0x2Cu) = (mask << 15) | 0x4CCu;
    for (uint32_t k = 0u; k < 3u; ++k) {
        gaddr v = GVAR(gaddr, frame + 0x10u + k * 4u);
        if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < (int32_t)bytes)
            tri_make_room(frame, 0x801078A0u, bytes, 0x1EAu);

        gaddr cur = GVAR(gaddr, TRI_ROOT_GC);
        gaddr fifo = GVAR(gaddr, cur + 0x374u);
        tri_put(0x801078B4u, fifo, GVAR(uint32_t, frame + 0x2Cu)); fifo += 4u;
        tri_put(0x801078C0u, fifo, GVAR(uint32_t, v + 0x00u)); fifo += 4u;   /* x */
        tri_put(0x801078CCu, fifo, GVAR(uint32_t, v + 0x04u)); fifo += 4u;   /* y */
        if (GVAR(uint32_t, frame + 0x20u)) {
            tri_put(0x801078E0u, fifo, GVAR(uint32_t, v + 0x0Cu)); fifo += 4u;   /* r */
            tri_put(0x801078ECu, fifo, GVAR(uint32_t, v + 0x10u)); fifo += 4u;   /* g */
            tri_put(0x801078F8u, fifo, GVAR(uint32_t, v + 0x14u)); fifo += 4u;   /* b */
        }
        if (GVAR(uint32_t, frame + 0x24u)) {
            tri_put(0x80107910u, fifo, GVAR(uint32_t, v + 0x1Cu)); fifo += 4u;   /* a */
        }
        if (GVAR(uint32_t, frame + 0x28u)) {
            tri_put(0x80107928u, fifo, GVAR(uint32_t, v + 0x18u)); fifo += 4u;   /* z */
        }
        if (oow) {
            tri_put(0x8010793Cu, fifo, GVAR(uint32_t, v + 0x20u)); fifo += 4u;   /* oow */
        }
        if (w0) {
            tri_put(0x80107950u, fifo, GVAR(uint32_t, v + 0x2Cu)); fifo += 4u;   /* tmu0 oow */
        }
        if (st0) {
            tri_put(0x80107964u, fifo, GVAR(uint32_t, v + 0x24u)); fifo += 4u;   /* tmu0 sow */
            tri_put(0x80107970u, fifo, GVAR(uint32_t, v + 0x28u)); fifo += 4u;   /* tmu0 tow */
        }
        if (w1) {
            tri_put(0x80107984u, fifo, GVAR(uint32_t, v + 0x38u)); fifo += 4u;   /* tmu1 oow */
        }
        if (st1) {
            tri_put(0x80107998u, fifo, GVAR(uint32_t, v + 0x30u)); fifo += 4u;   /* tmu1 sow */
            tri_put(0x801079A4u, fifo, GVAR(uint32_t, v + 0x34u)); fifo += 4u;   /* tmu1 tow */
        }
        uint32_t used = fifo - GVAR(gaddr, cur + 0x374u);
        GVAR(gaddr, cur + 0x374u) = fifo;
        GVAR(uint32_t, cur + 0x37Cu) -= used;

        /* Triangle command: the first vertex carries the start-of-triangle bit. */
        if ((int32_t)GVAR(uint32_t, gc + 0x37Cu) < 8)
            tri_make_room(frame, 0x801079E4u, 8u, 0x216u);
        fifo = GVAR(gaddr, gc + 0x374u);
        tri_put(0x80107A00u, fifo, k == 0u ? 0x00010549u : 0x00010541u);
        tri_put(0x80107A04u, fifo + 4u, 0u);
        GVAR(gaddr, gc + 0x374u) += 8u;
        GVAR(uint32_t, gc + 0x37Cu) -= 8u;
    }
    GVAR(uint32_t, TRI_ROOT + 0x90u) += 1u;
    result = 1;

out:
    gdl_guest_frame_release();
    return result;
}
