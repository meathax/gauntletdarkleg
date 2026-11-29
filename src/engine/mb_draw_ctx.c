/* MB renderer, mesh drawing: the mesh context.  MBAsmCtxInit lays out the context at G_MESH_CTX (the block the
 * mesh walkers and the assembly walkers share), fills in the routine tables of the assembly walkers and the register
 * packet headers, and points the per-frame vertex caches at their storage behind it.  MBAsmCtxSyncView copies
 * the view terms the mesh path uses into it. */
#include "gdl_fp.h"
#include "mb_draw.h"

#define U32(a) GVAR(uint32_t, (a))

#define G_GR_CUR_GC 0x8025821Cu     /* gaddr: current Glide context */
#define G_MESH_RING_PTR 0x8021D258u /* gaddr: vertex ring of the clipped walkers (storage at ctx +0x3370) */
#define G_MESH_BLOCK_4C 0x8021D24Cu /* gaddr: the last block of the context storage (ctx +0x3870) */

/* 0x800B4004
 * Send a two-word colour register packet to the FIFO (header 0x28289). */
void MBWriteColor01(uint32_t color0, uint32_t color1)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = U32(G_GR_CUR_GC), p;

    if ((int32_t)U32(gc + 0x37C) < 0xC)
        gdl_call_i4(FN_GR_MAKE_ROOM, 0xC, 0x80135390u, 0x1E3, 0);
    p = U32(gc + 0x374);
    U32(p) = 0x28289u;
    U32(p + 4) = color0;
    U32(p + 8) = color1;
    U32(gc + 0x374) = p + 0xC;
    U32(gc + 0x37C) = U32(gc + 0x37C) - 0xC;
}

/* Routine tables of the assembly walkers in the context (+0x198..+0x240): the addresses of routines of module
 * mb_psys's neighbour (0x800C1900..0x800C3E74), by walker kind. */
static const struct { uint16_t off; uint32_t value; } ctx_init_words[] = {
    { 0x198, 0x800C1900u }, { 0x19C, 0x800C1914u }, { 0x1A0, 0x800C1930u }, { 0x1A4, 0x800C194Cu }, { 0x1A8, 0x800C1968u },
    { 0x1AC, 0x800C2254u }, { 0x1B0, 0x800C2264u }, { 0x1B4, 0x800C2280u }, { 0x1B8, 0x800C229Cu }, { 0x1BC, 0x800C22B8u },
    { 0x1C0, 0x800C2AF4u }, { 0x1C4, 0x800C2C04u }, { 0x1C8, 0x800C2CFCu }, { 0x1CC, 0x800C2DF4u }, { 0x1D0, 0x800C3054u },
    { 0x1D4, 0x800C2FCCu }, { 0x1D8, 0x800C2F44u }, { 0x1DC, 0x800C2ED4u }, { 0x1E0, 0 },
    { 0x1E4, 0x800C3148u }, { 0x1E8, 0x800C3148u }, { 0x1EC, 0x800C3168u }, { 0x1F0, 0x800C3168u }, { 0x1F4, 0x800C31D0u },
    { 0x1F8, 0x800C31C8u }, { 0x1FC, 0x800C3388u }, { 0x200, 0x800C35B8u }, { 0x204, 0x800C37F4u }, { 0x208, 0x800C38B4u },
    { 0x20C, 0x800C395Cu }, { 0x210, 0x800C3A04u }, { 0x214, 0x800C3BB4u }, { 0x218, 0x800C3B4Cu }, { 0x21C, 0x800C3AE4u },
    { 0x220, 0x800C3A94u }, { 0x224, 0 }, { 0x228, 0x800C3C4Cu }, { 0x22C, 0x800C3C4Cu }, { 0x230, 0x800C3C4Cu },
    { 0x234, 0x800C3C4Cu }, { 0x238, 0x800C3CBCu }, { 0x23C, 0x800C3CB4u }, { 0x240, 0x800C3E74u },
    { 0x11C, 0x8023FE60u },             /* texture animation table */
    { 0x160, 0x8C241009u }, { 0x164, 0xA4241009u }, { 0x168, 0x8C224009u }, { 0x16C, 0x8C272009u }, { 0x170, 0xA426E009u },
    { 0x174, 0x80000009u }, { 0x178, 0x80041009u }, { 0x17C, 0x8C200009u }, { 0x180, 0x85841009u }, { 0x184, 0x85800009u },
    { 0x10C, 0 }, { 0x110, 0 }, { 0x114, 0x3F800000u }, { 0x118, 0x3F800000u }, /* texture animation: offset 0, scale 1 */
    { 0x188, 0x00059604u }, { 0x18C, 0x0005A604u }, { 0x190, 0x07FF964Cu }, { 0x194, 0x07FFA64Cu },
    { 0x13C, 0x3F800000u }, { 0x140, 0x477FFF00u }, /* 1.0, the largest W */
    { 0x0BC, 0x800B8C88u },             /* shade callback */
};

/* 0x800B4094
 * Initialise the mesh context: make it the context (G_MB_ASM_CTX), fill its constant words and tables, give it
 * the Glide context, and carve the position cache (+0x370), shade cache (+0x2370), uv cache (+0x2B70), vertex ring
 * (+0x3370) and the last block (+0x3870) out of the storage behind it, remembering each in the context too. */
void MBAsmCtxInit(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr ctx = G_MESH_CTX;
    gaddr pos_cache = ctx + 0x370, shade_cache = ctx + 0x2370, uv_cache = ctx + 0x2B70, ring = ctx + 0x3370, last = ctx + 0x3870;
    uint32_t i;

    GVAR(gaddr, G_MB_ASM_CTX) = ctx;
    for (i = 0; i < sizeof ctx_init_words / sizeof ctx_init_words[0]; i++)
        U32(ctx + ctx_init_words[i].off) = ctx_init_words[i].value;
    U32(ctx + 8) = U32(G_GR_CUR_GC);
    GVAR(gaddr, G_MESH_POS_CACHE) = pos_cache;
    GVAR(gaddr, G_MESH_SHADE_CACHE) = shade_cache;
    GVAR(gaddr, G_MESH_UV_CACHE) = uv_cache;
    GVAR(gaddr, G_MESH_RING_PTR) = ring;
    GVAR(gaddr, G_MESH_BLOCK_4C) = last;
    U32(ctx + 0x148) = pos_cache;
    U32(ctx + 0x14C) = shade_cache;
    U32(ctx + 0x150) = uv_cache;
    U32(ctx + 0x154) = ring;
    U32(ctx + 0x158) = last;
    U32(ctx + 0x15C) = (ctx + 0x38B0) ^ last;
}

/* 0x800B4410
 * Copy the terms of the current view that the mesh path uses into the context (initialising it first when there
 * is none): the view's mesh terms pointer, half width and height, W scale, screen centre and near plane. */
void MBAsmCtxSyncView(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr view, ctx;

    if (GVAR(gaddr, G_MB_ASM_CTX) == 0)
        MBAsmCtxInit();
    view = GVAR(gaddr, G_MB_CUR_VIEW);
    ctx = GVAR(gaddr, G_MB_ASM_CTX);
    U32(ctx + 0x120) = view + 0xE4;
    U32(ctx + 0x124) = U32(view + 0x12C);
    U32(ctx + 0x128) = U32(view + 0x130);
    U32(ctx + 0x12C) = U32(view + 0x134);
    U32(ctx + 0x130) = U32(view + 0x120);
    U32(ctx + 0x134) = U32(view + 0x124);
    U32(ctx + 0x138) = U32(view + 0x5C);
}
