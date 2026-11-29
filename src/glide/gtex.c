/* Glide texture state routines recovered from the original game binary. */
#include "glide_api.h"

#define FN_GR_MAKE_ROOM 0x80105CF0u

/* 0x801025CC grTexClampMode(tmu, s, t): textureMode S/T clamp bits 6 and 7. */
void grTexClampMode(uint32_t tmu, int32_t s_clamp_mode, int32_t t_clamp_mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t clamp_mode = (s_clamp_mode == 1 ? 0x40u : 0u) |
                          (t_clamp_mode == 1 ? 0x80u : 0u);
    uint32_t texture_mode;
    gaddr p;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x7Cu, 0);

    texture_mode = (GCI(tmu_gc, 0x298u) & 0xFFFFFF3Fu) | clamp_mode;
    p = (gaddr)GCI(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x10601u);
    gdl_hw_write32(p + 4u * (1), texture_mode);
    gr_fifo_commit(gc, 8);
    GCI(tmu_gc, 0x298u) = texture_mode;
}

/* 0x80102A68 grTexFilterMode(tmu, min, mag): textureMode min/mag filtering bits 1 and 2. */
void grTexFilterMode(uint32_t tmu, int32_t min_filter, int32_t mag_filter)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t texture_mode;
    uint32_t filter_bits = (min_filter == 1 ? 2u : 0u) |
                           (mag_filter == 1 ? 4u : 0u);
    gaddr p;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x181u, 0);

    texture_mode = (GCI(tmu_gc, 0x298u) & 0xFFFFFFF9u) | filter_bits;
    p = (gaddr)GCI(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x10601u);
    gdl_hw_write32(p + 4u * (1), texture_mode);
    gr_fifo_commit(gc, 8);
    GCI(tmu_gc, 0x298u) = texture_mode;
}

/* 0x801029C0 _grTexDetailControl(tmu, detail): program the TMU detail register. */
void _grTexDetailControl(uint32_t tmu, uint32_t detail)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    gaddr p;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x16Cu, 0);

    p = (gaddr)GCI(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x10611u);
    gdl_hw_write32(p + 4u * (1), detail);
    gr_fifo_commit(gc, 8);
    GCI(tmu_gc, 0x2A0u) = detail;
}

/* 0x80102E48 grTexNCCTable(tmu, table): choose NCC1 in textureMode bit 5. */
void grTexNCCTable(uint32_t tmu, int32_t table)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t texture_mode = GCI(tmu_gc, 0x298u) & 0xFFFFFFDFu;
    gaddr p;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x249u, 0);

    GCI(tmu_gc, 0x2C4u) = (uint32_t)table;
    if (table == 1)
        texture_mode |= 0x20u;
    p = (gaddr)GCI(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x10601u);
    gdl_hw_write32(p + 4u * (1), texture_mode);
    gr_fifo_commit(gc, 8);
    GCI(tmu_gc, 0x298u) = texture_mode;
}

/* 0x801030EC grTexMultibase(tmu, enable): toggle multibase in the tLOD shadow. */
void grTexMultibase(uint32_t tmu, int32_t enable)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t t_lod;
    gaddr p;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x2E2u, 0);

    t_lod = GCI(tmu_gc, 0x29Cu);
    t_lod = enable == 0 ? t_lod & 0xFEFFFFFFu : t_lod | 0x01000000u;
    p = (gaddr)GCI(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x10609u);
    gdl_hw_write32(p + 4u * (1), t_lod);
    gr_fifo_commit(gc, 8);
    GCI(tmu_gc, 0x29Cu) = t_lod;
}

/* 0x80102B5C grTexLodBiasValue(tmu, value): replace tLOD's fixed-point bias field. */
void grTexLodBiasValue(uint32_t tmu, float value)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t t_lod;
    uint32_t fixed = _grTexFloatLODToFixedLOD(value);
    gaddr p;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x19Bu, 0);

    t_lod = (GCI(tmu_gc, 0x29Cu) & 0xFFFC0FFFu) | ((fixed & 0xFFFFu) << 12);
    p = (gaddr)GCI(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x10609u);
    gdl_hw_write32(p + 4u * (1), t_lod);
    gr_fifo_commit(gc, 8);
    GCI(tmu_gc, 0x29Cu) = t_lod;
}



/* 0x80102F24 grTexSource: update base, format, LOD range and even/odd state. */
void grTexSource(uint32_t tmu, uint32_t start_address, uint32_t even_odd, const uint32_t *info)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t small_lod = info[0];
    uint32_t large_lod = info[1];
    uint32_t aspect = info[2];
    uint32_t format = info[3];
    uint32_t base = _grTexCalcBaseAddress(start_address, large_lod, (int32_t)aspect, (int32_t)format, even_odd) >> 3;
    uint32_t texture_mode;
    uint32_t t_lod;
    uint32_t lod_min;
    gaddr p;

    GCI(tmu_gc, 0x2B8u) = small_lod;
    GCI(tmu_gc, 0x2BCu) = large_lod;
    GCI(tmu_gc, 0x2C0u) = even_odd;

    texture_mode = (GC(tmu_gc, 0x298u) & 0xFFFFF0FFu) | 9u | (format << 8);
    lod_min = GCI(tmu_gc, 0x2B4u) != 0 ? small_lod : large_lod;
    t_lod = (GC(tmu_gc, 0x29Cu) & 0xFF83F000u) |
            (large_lod << 2) | (lod_min << 8) |
            GVAR(uint32_t, 0x801507B4u + even_odd * 4u) |
            GVAR(uint32_t, 0x80150798u + aspect * 4u);

    if (GCI(gc, GC_FIFO_ROOM) < 16)
        gdl_call_i4(FN_GR_MAKE_ROOM, 16, 0x80150100u, 700u, 0);
    p = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x58604u);
    gdl_hw_write32(p + 4u * (1), texture_mode);
    gdl_hw_write32(p + 4u * (2), t_lod);
    gdl_hw_write32(p + 4u * (3), base);
    gr_fifo_commit(gc, 16);
    GC(tmu_gc, 0x2A4u) = base;
    GC(tmu_gc, 0x298u) = texture_mode;
    GC(tmu_gc, 0x29Cu) = t_lod;
}

/* 0x801031C4 grTexMultibaseAddress: write one of four alternate base registers. */
void grTexMultibaseAddress(uint32_t tmu, int32_t range, uint32_t start_address,
                           uint32_t even_odd, const uint32_t *info)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    static const uint32_t lod_for_range[4] = { 0u, 1u, 2u, 3u };
    static const uint32_t reg_offset[4] = { 0x10619u, 0x10621u, 0x10629u, 0x10631u };
    static const uint32_t shadow_offset[4] = { 0x2A4u, 0x2A8u, 0x2ACu, 0x2B0u };
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr p;
    uint32_t base;

    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, 0x80150100u, 0x312u, 0);
    if ((uint32_t)range >= 4u)
        return;
    base = _grTexCalcBaseAddress(start_address, lod_for_range[range], (int32_t)info[2], (int32_t)info[3], even_odd) >> 3;
    p = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | reg_offset[range]);
    gdl_hw_write32(p + 4u * (1), base);
    gr_fifo_commit(gc, 8);
    GC(gc + tmu * 0x30u, shadow_offset[range]) = base;
}

/* 0x80102C38 grTexMipMapMode: select the inclusive LOD range and trilinear flags. */
void grTexMipMapMode(uint32_t tmu, int32_t mode, int32_t lod_blend)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t large_lod = GC(tmu_gc, 0x2BCu);
    uint32_t small_lod = GC(tmu_gc, 0x2B8u);
    uint32_t t_lod = GC(tmu_gc, 0x29Cu) & 0xFFFBF000u;
    uint32_t texture_mode = GC(tmu_gc, 0x298u) & 0xBFFFFFEFu;
    gaddr p;


    switch (mode) {
    case 0:
        t_lod |= (large_lod << 2) | (large_lod << 8);
        break;
    case 1:
        t_lod |= (large_lod << 2) | (small_lod << 8);
        break;
    case 2:
        if (GC(gc, 0x30Cu) != 0)
            texture_mode |= 0x10u;
        t_lod |= (large_lod << 2) | (small_lod << 8);
        break;
    default:
        gdl_call_i4(GVAR(gaddr, 0x8021D3E4u), 0x8015019Cu, 0, 0, 0);
        break;
    }

    GCI(tmu_gc, 0x2B4u) = mode;
    texture_mode |= GVAR(uint32_t, 0x80258278u);
    if (lod_blend != 0) {
        texture_mode |= 0x40000000u;
        if ((texture_mode & 0x1000u) != 0 && (texture_mode & 0x56000u) != 0 &&
            (texture_mode & 0x20000u) == 0)
            t_lod |= 0x40000u;
    }
    t_lod |= GVAR(uint32_t, 0x801507B4u + GC(tmu_gc, 0x2C0u) * 4u);

    if (GCI(gc, GC_FIFO_ROOM) < 12)
        gdl_call_i4(FN_GR_MAKE_ROOM, 12, 0x80150100u, 0x216u, 0);
    p = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(p, (0x1000u << (tmu & 0x1Fu)) | 0x18604u);
    gdl_hw_write32(p + 4u * (1), texture_mode);
    gdl_hw_write32(p + 4u * (2), t_lod);
    gr_fifo_commit(gc, 12);
    GC(tmu_gc, 0x298u) = texture_mode;
    GC(tmu_gc, 0x29Cu) = t_lod;
}

/* 0x8010269C grTexCombine: merge RGB/alpha combine modes into textureMode and tLOD. */
void grTexCombine(uint32_t tmu, uint32_t rgb_function, uint32_t rgb_factor,
                  uint32_t alpha_function, uint32_t alpha_factor,
                  int32_t rgb_invert, int32_t alpha_invert)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr tmu_gc = gc + tmu * 0x30u;
    uint32_t texture_mode = GC(tmu_gc, 0x298u) & 0xC0000FFFu;
    uint32_t t_lod = GC(tmu_gc, 0x29Cu) & 0xFFFBFFFFu;
    uint32_t tmu_bit = 1u << (tmu & 31u);
    uint32_t param_index = GC(gc, 0x25Cu) & ~tmu_bit;
    uint32_t rgb_code = rgb_factor & 7u;
    uint32_t alpha_code = alpha_factor & 7u;
    uint32_t rgb_function_bits = 0;
    uint32_t alpha_function_bits = 0;
    int rgb_uses_params = 0;
    int alpha_uses_params = 0;

    GC(gc, 0x25Cu) = param_index;
    texture_mode |= rgb_code << 14;
    if ((rgb_factor & 8u) == 0)
        texture_mode |= 0x00020000u;
    if (rgb_code == 1u || rgb_code == 3u)
        param_index |= tmu_bit;

    texture_mode |= alpha_code << 23;
    if ((alpha_factor & 8u) == 0)
        texture_mode |= 0x04000000u;
    if (alpha_code == 1u || alpha_code == 3u)
        param_index |= tmu_bit;
    if (rgb_invert != 0)
        texture_mode |= 0x00100000u;
    if (alpha_invert != 0)
        texture_mode |= 0x20000000u;

    switch (rgb_function) {
    case 0: rgb_function_bits = 0x00001000u; break;
    case 1: rgb_function_bits = 0x00041000u; rgb_uses_params = 1; break;
    case 2: rgb_function_bits = 0x00081000u; rgb_uses_params = 1; break;
    case 4: rgb_function_bits = 0x00040000u; rgb_uses_params = 1; break;
    case 5: rgb_function_bits = 0x00080000u; rgb_uses_params = 1; break;
    case 6: rgb_function_bits = 0x00002000u; rgb_uses_params = 1; break;
    case 7: rgb_function_bits = 0x00042000u; rgb_uses_params = 1; break;
    case 8: rgb_function_bits = 0x00082000u; rgb_uses_params = 1; break;
    case 9: rgb_function_bits = 0x00043000u; rgb_uses_params = 1; break;
    case 16: rgb_function_bits = 0x00083000u; rgb_uses_params = 1; break;
    default: break;
    }
    texture_mode |= rgb_function_bits;
    if (rgb_uses_params)
        param_index |= tmu_bit;
    GC(gc, 0x25Cu) = param_index;

    switch (alpha_function) {
    case 0: alpha_function_bits = 0x00200000u; break;
    case 1: alpha_function_bits = 0x08200000u; alpha_uses_params = 1; break;
    case 2: alpha_function_bits = 0x10200000u; alpha_uses_params = 1; break;
    case 4: alpha_function_bits = 0x08000000u; alpha_uses_params = 1; break;
    case 5: alpha_function_bits = 0x10000000u; alpha_uses_params = 1; break;
    case 6: alpha_function_bits = 0x00400000u; alpha_uses_params = 1; break;
    case 7: alpha_function_bits = 0x08400000u; alpha_uses_params = 1; break;
    case 8: alpha_function_bits = 0x10400000u; alpha_uses_params = 1; break;
    case 9: alpha_function_bits = 0x08600000u; alpha_uses_params = 1; break;
    case 16: alpha_function_bits = 0x10600000u; alpha_uses_params = 1; break;
    default: break;
    }
    texture_mode |= alpha_function_bits;
    if (alpha_uses_params)
        param_index |= tmu_bit;
    GC(gc, 0x25Cu) = param_index;

    if ((texture_mode & 0x40000000u) != 0 && (texture_mode & 0x00001000u) != 0 &&
        (texture_mode & 0x00056000u) != 0 && (texture_mode & 0x00020000u) == 0)
        t_lod |= 0x00040000u;
    t_lod |= GVAR(uint32_t, 0x801507B4u + GC(tmu_gc, 0x2C0u) * 4u);

    gaddr p = gr_fifo_reserve_bus(gc, 12, 0x80150100u, 0x156u);
    gdl_hw_write32(p, (0x1000u << (tmu & 31u)) | 0x18604u);
    gdl_hw_write32(p + 4u * (1), texture_mode);
    gdl_hw_write32(p + 4u * (2), t_lod);
    gr_fifo_commit(gc, 12);
    GC(tmu_gc, 0x298u) = texture_mode;
    GC(tmu_gc, 0x29Cu) = t_lod;
    glfb_80100378();
}


