/* Glide state and board-status routines. */
#include "glide_api.h"
#include "engine/gdl_engine.h"

/* 0x8010235C: one control packet; `grSstControl` is a low-confidence source label. */
void FUN_8010235c(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gr_fifo_put1(gc, PKT_NOP, 1u, 0x801500F0u, 0x650u);
}

/* 0x801023D0 grSstStatus: dereference the status word pointer at context + 4. */
uint32_t grSstStatus(void)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr status_word = GVAR(gaddr, gc + 4u);
    return gdl_hw_read32(status_word);
}

/* 0x80102440: cache the hardware idle bit after optionally emitting a NOP packet. */
uint32_t FUN_80102440(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    if (GVAR(uint32_t, G_GR_SST_IDLE_FLAG) == 0)
        gr_fifo_put1(gc, PKT_NOP, 0u, 0x801500F0u, 0x6A1u);
    uint32_t status = grSstStatus();
    uint32_t idle = (status >> 9) & 1u;
    GVAR(uint32_t, G_GR_SST_IDLE_FLAG) = idle;
    return idle;
}

/* 0x80102500: update the origin bit and re-clear SLI state when the mode changes. */
void FUN_80102500(int32_t origin)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t old_mode = GC(gc, 0x26Cu);
    uint32_t new_mode = origin == 1 ? (old_mode | 0x00020000u) : (old_mode & 0xFFFDFFFFu);
    glide_saved saved; /* s2/s3 are saved only by _grSliOriginClear, which runs on the mode-change path */
    glide_saved_begin(&saved, 0x000C0000u);

    if (GC(gc, 0x3F4u) != 0 && new_mode != old_mode) {
        GC(gc, 0x394u) = GC(gc, 0x3ECu);
        _grSliOriginClear();
        glide_saved_sext(&saved, 0x000C0000u);
    }
    GC(gc, 0x26Cu) = new_mode;
    gr_fifo_put1(gc, PKT_FBZMODE, new_mode, 0x801500F0u, 0x700u);
    glide_saved_end(&saved);
}

/* 0x80102324: snapshot five board registers through the hardware window. */
void FUN_80102324(gaddr output)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr regs = GVAR(gaddr, gc + 4u);
    GVAR(uint32_t, output + 0x00u) = gdl_hw_read32(regs + 0x14Cu);
    GVAR(uint32_t, output + 0x04u) = gdl_hw_read32(regs + 0x150u);
    GVAR(uint32_t, output + 0x08u) = gdl_hw_read32(regs + 0x154u);
    GVAR(uint32_t, output + 0x0Cu) = gdl_hw_read32(regs + 0x158u);
    GVAR(uint32_t, output + 0x10u) = gdl_hw_read32(regs + 0x15Cu);
}

/* 0x801023F0: return one when status bit 6 is clear. */
uint32_t FUN_801023f0(void)
{
    uint32_t status = grSstStatus();
    return ((status >> 6) ^ 1u) & 1u;
}

/* 0x801022B0: request an SST mode update for mode 1 or 2 when the context is ready. */
uint32_t gsst_801022b0(uint32_t mode)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    (void)gdl_guest_frame(0x18u);

    if (GVAR(uint32_t, G_GR_GC + 8u) != 0 &&
        GVAR(uint32_t, gc + 0x3141Cu) != 0 &&
        (mode == 1u || mode == 2u)) {
        uint32_t action = mode == 2u ? 1u : 0u;
        /* 0x800FC2D0 consumes a0 and a1; a2/a3 are unused by its body. */
        (void)gdl_call_i4(0x800FC2D0u, GVAR(gaddr, gc), action, 0u, 0u);
    }

    gdl_guest_frame_release();
    return 1u;
}

/* 0x80102418: forward the current context's status pointer to the init helper. */
uint32_t FUN_80102418(void)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr status_ptr = GVAR(gaddr, gc + 4u);
    return (uint32_t)gdl_call_i4(0x800FB934u, status_ptr, 0u, 0u, 0u);
}

/* 0x801024D4: forward f12's exact bits with the current context status pointer. */
uint32_t FUN_801024d4(float value)
{
    union { float f; uint32_t u; } value_bits;
    gaddr gc = GVAR(gaddr, G_GR_GC);
    value_bits.f = value;
    return (uint32_t)gdl_call_i4(0x80105E8Cu, GVAR(gaddr, gc + 4u), value_bits.u, 0u, 0u);
}
