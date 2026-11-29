/* Glide framebuffer and context-state routines. */
#include "glide_api.h"

#define G_GR_PARAM_FLAGS_TABLE 0x8015004Cu

/* 0x80100378 glfb_80100378: derive the parameter flags needed by the active render state. */
void glfb_80100378(void)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t path = GC(gc, GC_FBZCOLORPATH);
    uint32_t fog = GC(gc, GC_FOGMODE);
    uint32_t mode = GC(gc, GC_FBZMODE);
    uint32_t param_mask = GC(gc, 0x250);
    uint32_t flags = 0;

    if ((path & 0x08000000u) != 0) {
        uint32_t index = GC(gc, 0x25C);
        flags = GPTR(uint32_t, G_GR_PARAM_FLAGS_TABLE + index * 4u)[0];
    }
    if (GC(gc, 0x300) != 0 && GC(gc, 0x308) == 0)
        flags |= 1u;
    if (GC(gc, 0x2F8) != 0)
        flags |= 2u;
    if ((path & 0x60u) == 0x40u)
        flags |= 4u;
    if ((mode & 0x10u) != 0)
        flags |= (mode & 8u) != 0 ? 8u : 4u;
    if ((fog & 1u) != 0) {
        if ((fog & 0x10u) != 0)
            flags |= 4u;
        else
            flags |= (fog & 8u) != 0 ? 2u : 8u;
    }
    if ((flags & 0x10u) != 0 && (param_mask & 2u) == 0)
        flags &= ~0x10u;

    uint32_t enabled = flags;
    if ((flags & 0xA0u) == 0xA0u && (param_mask & 0x10u) == 0)
        enabled &= ~0x80u;
    if ((flags & 0x40u) != 0 && (param_mask & 8u) == 0)
        enabled &= ~0x40u;

    GC(gc, 600) = enabled;
    glfb_801004fc();
}

/* 0x801004A0 _grUpdateParamIndex: select the interpolant packet index and mode bits. */
void _grUpdateParamIndex(uint32_t index, int32_t flag)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t mode = flag != 0 ? 2u : 8u;
    uint32_t value = (mode << 22) | index;

    GC(gc, 0x358) = value | 3u;
    GC(gc, 0x35C) = index;
    GC(gc, 0x354) = value | 0xC3u;
    if (flag != 0)
        GC(gc, 0x354) = (value & 0xFF7FFFFFu) | 0xC3u;
}

/* 0x801004FC glfb_801004fc: build the context's enabled interpolant and register lists. */
void glfb_801004fc(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t flags = GC(gc, 600);
    uint32_t fbi = GC(gc, GC_FBI);
    uint32_t index = 0;
    uint32_t count = 0;
    uint32_t param_index = 0;

    GC(gc, 0x35C) = 0;
    if ((flags & 1u) != 0) {
        index = 3;
        count = 3;
        GC(gc, 0x35C) = 1;
        GC(gc, 400) = 0x0C;
        GC(gc, 0x194) = 0x10;
        GC(gc, 0x198) = 0x14;
        GC(gc, 0x18) = 0x0C;
        GC(gc, 0x20) = 0x10;
        GC(gc, 0x28) = 0x14;
        GC(gc, 0x1C) = fbi + 0xA0u;
        GC(gc, 0x24) = fbi + 0xA4u;
        GC(gc, 0x2C) = fbi + 0xA8u;
    }

    if ((flags & 2u) != 0) {
        GC(gc, 0x35C) |= 2u;
        GC(gc, 400 + index * 4u) = 0x1C;
        GC(gc, 0x18 + index * 8u) = 0x1C;
        GC(gc, 0x1C + index * 8u) = fbi + 0xB0u;
        ++index;
        ++count;
    }
    if ((flags & 4u) != 0) {
        GC(gc, 400 + index * 4u) = 0x18;
        GC(gc, 0x35C) |= 4u;
        GC(gc, 0x18 + index * 8u) = 0x18;
        GC(gc, 0x1C + index * 8u) = fbi + 0xACu;
        ++index;
        ++count;
    }
    if ((flags & 8u) != 0) {
        GC(gc, 400 + index * 4u) = 0x20;
        GC(gc, 0x35C) |= 8u;
        GC(gc, 0x18 + index * 8u) = 0x20;
        GC(gc, 0x1C + index * 8u) = fbi + 0xBCu;
        ++index;
        ++count;
    }
    if ((flags & 0x10u) != 0) {
        GC(gc, 400 + index * 4u) = 0x2C;
        GC(gc, 0x35C) |= 0x10u;
        GC(gc, 0x18 + index * 8u) = 0x2C;
        GC(gc, 0x1C + index * 8u) = fbi + 0x38BCu;
        ++index;
        ++count;
    }
    if ((flags & 0x20u) != 0) {
        GC(gc, 400 + index * 4u) = 0x24;
        GC(gc, 400 + (index + 1u) * 4u) = 0x28;
        GC(gc, 0x35C) |= 0x20u;
        GC(gc, 0x18 + index * 8u) = 0x24;
        GC(gc, 0x1C + index * 8u) = fbi + 0x38B4u;
        GC(gc, 0x18 + (index + 1u) * 8u) = 0x28;
        GC(gc, 0x1C + (index + 1u) * 8u) = fbi + 0x38B8u;
        index += 2;
        count += 2;
    }
    if ((flags & 0x40u) != 0) {
        GC(gc, 400 + index * 4u) = 0x38;
        GC(gc, 0x35C) |= 0x40u;
        GC(gc, 0x18 + index * 8u) = 0x38;
        GC(gc, 0x1C + index * 8u) = fbi + 0x30BCu;
        ++index;
        ++count;
    }
    if ((flags & 0x80u) != 0) {
        GC(gc, 400 + index * 4u) = 0x30;
        GC(gc, 400 + (index + 1u) * 4u) = 0x34;
        GC(gc, 0x35C) |= 0x80u;
        GC(gc, 0x1C + index * 8u) = fbi + 0x30B4u;
        GC(gc, 0x18 + index * 8u) = 0x30;
        GC(gc, 0x18 + (index + 1u) * 8u) = 0x34;
        GC(gc, 0x1C + (index + 1u) * 8u) = fbi + 0x30B8u;
        index += 2;
        count += 2;
    }

    GC(gc, 0x18 + index * 8u) = 0;
    GC(gc, 400 + index * 4u) = 0;
    GVAR(uint32_t, G_GR_PARAM_DWORDS) = (count + 2u) * 4u;
    GVAR(uint32_t, G_GR_PARAM_WORDS) = (count + 2u) * 12u;
    GVAR(uint32_t, G_GR_PARAM_COUNT) = count;

    param_index = GC(gc, 0x35C) << 10;
    GC(gc, 0x35C) = param_index;
    _grUpdateParamIndex(param_index, GCI(gc, GC_CULL_MODE));

    GC(gc, 0x18 + (index + 1u) * 8u) = 1;
    GC(gc, 0x1C + (index + 1u) * 8u) = fbi + 0x100u;
    GVAR(uint32_t, G_GR_PARAM_WORDS) = (index + 1u + count * 2u + 6u) * 4u;
    GVAR(uint32_t, G_GR_PARAM_SIZE) = GVAR(uint32_t, G_GR_PARAM_WORDS) - count * 8u;
}

/* 0x80100848: store the low byte at current GC + 0x318. */
void grSstWinOpen_helper_0848(uint32_t value)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    GVAR(uint8_t, gc + 0x318u) = (uint8_t)value;
}

/* 0x80100858: store the low 16 bits as a 32-bit word at current GC + 0x314. */
void grSstWinOpen_helper_0858(uint32_t value)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    GVAR(uint32_t, gc + 0x314u) = value & 0xFFFFu;
}

static void gr_lfb_write_constant_mode(gaddr gc, uint32_t value, uint32_t sli, uint32_t line)
{
    uint32_t required = ((0u - sli) & 4u) + (sli << 2) + 8u;
    gaddr fifo = gr_fifo_reserve_bus(gc, (int32_t)required, 0x80150070u, line);
    gdl_hw_write32(fifo, 0x00010229u);
    gdl_hw_write32(fifo + 4u * (1), value);
    gr_fifo_commit(gc, 8u);
    GC(gc, 0x270) = value;
    if (sli != 0u) {
        fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, 0x00010241u);
        gdl_hw_write32(fifo + 4u * (1), 0u);
        gr_fifo_commit(gc, 8u);
    }
}

/* 0x80100D14 grLfbConstantAlpha: replace bits 9-10 of the LFB mode word. */
void grLfbConstantAlpha(uint32_t alpha)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t mode = (GC(gc, 0x270) & 0xFFFFF9FFu) | (alpha << 9);
    uint32_t sli = GC(gc, 0x3F4);
    gr_lfb_write_constant_mode(gc, mode, sli, 0x2A8u);
}

/*
 * 0x80100DEC is address-qualified because its low-confidence source-line
 * candidate conflicts with the one-argument public header.  The original
 * body consumes both a0 and a1, which this entry preserves directly.
 */
void FUN_80100dec(uint32_t a0, uint32_t a1)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t mode = GC(gc, 0x270) & 0xFFFFE7FFu;
    if (a0 != 0u)
        mode |= 0x1000u;
    if (a1 != 0u)
        mode |= 0x800u;
    uint32_t sli = GC(gc, 0x3F4);
    gr_lfb_write_constant_mode(gc, mode, sli, 0x2D5u);
}

#define FN_GR_LFB_WRITE_REGION 0x80100ED0u

/* 0x8010150c forwards eight arguments to grLfbWriteRegion, fixes its
 * destination buffer to zero, and returns the callee's FxBool in v0. */
uint32_t FUN_8010150c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                      uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7)
{
    gdl_guest_regs call = { { 0u, a0, a1, a2 } };
    gaddr frame = gdl_guest_frame(0x30u);
    (void)frame;
    call.stack[0] = a3;
    call.stack[1] = a4;
    call.stack[2] = a5;
    call.stack[3] = a6;
    call.stack[4] = a7;
    call.stack_words = 5u;
    gdl_guest_call(FN_GR_LFB_WRITE_REGION, &call);
    gdl_guest_frame_release();
    return call.v0;
}

#define FN_GR_LFB_LOCK 0x8010086Cu
#define FN_GR_LFB_UNLOCK 0x80100BD0u

/* 0x80101564: lock a read LFB, copy a 16-bit rectangle row by row, then unlock it. */
uint32_t FUN_80101564(uint32_t buffer, uint32_t x, uint32_t y, uint32_t width,
                      uint32_t height, uint32_t dst_stride, gaddr dst)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50u);
    gaddr gc = GVAR(gaddr, G_GR_GC);
    GVAR(uint32_t, gc + 0x31400u) = 1u;

    GVAR(uint32_t, frame + 0x18u) = 0x14u;
    gdl_guest_regs lock = { { 0u, buffer, 0xFFu, 0u } };
    lock.stack[0] = 0u;
    lock.stack[1] = frame + 0x18u;
    lock.stack_words = 2u;
    gdl_guest_call(FN_GR_LFB_LOCK, &lock);
    if (lock.v0 == 0u) {
        gdl_guest_frame_release();
        return 0u;
    }

    uint32_t source = GVAR(uint32_t, frame + 0x1Cu);
    uint32_t source_stride = GVAR(uint32_t, frame + 0x20u);
    uint32_t row_bytes = width * 2u;
    uint32_t source_gap = source_stride - row_bytes;
    uint32_t dst_gap = dst_stride - row_bytes;
    source += y * source_stride + x * 2u;

    /* Keep the original's one-time alignment choice and halfword edges. */
    uint32_t rows = height;
    if ((((source >> 1) ^ 1u) & 1u) == 0u) {
        while (rows != 0u) {
            --rows;
            uint32_t end = source + row_bytes - 2u;
            uint16_t half = GVAR(uint16_t, source);
            GVAR(uint16_t, dst) = half;
            source += 2u;
            dst += 2u;
            while (source < end) {
                uint32_t word = GVAR(uint32_t, source);
                GVAR(uint32_t, dst) = word;
                source += 4u;
                dst += 4u;
            }
            if ((row_bytes & 2u) == 0u) {
                half = GVAR(uint16_t, source);
                GVAR(uint16_t, dst) = half;
                source += 2u;
                dst += 2u;
            }
            dst += dst_gap;
            source += source_gap;
        }
    } else {
        while (rows != 0u) {
            --rows;
            uint32_t end = source + row_bytes - 2u;
            while (source < end) {
                uint32_t word = GVAR(uint32_t, source);
                GVAR(uint32_t, dst) = word;
                source += 4u;
                dst += 4u;
            }
            if ((row_bytes & 2u) != 0u) {
                uint16_t half = GVAR(uint16_t, source);
                GVAR(uint16_t, dst) = half;
                source += 2u;
                dst += 2u;
            }
            dst += dst_gap;
            source += source_gap;
        }
    }

    gdl_guest_regs unlock = { { 0u, buffer, 0u, 0u } };
    gdl_guest_call(FN_GR_LFB_UNLOCK, &unlock);
    gdl_guest_frame_release();
    return 1u;
}

#define FN_GR_SST_IDLE 0x800FD6C8u

/* 0x80100bd0: unlock a matching LFB slot and emit the saved mode registers. */
uint32_t FUN_80100bd0(uint32_t buffer, uint32_t lfb_address)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t idle_arg = GVAR(uint32_t, gc + 4u);
    uint32_t slot = gc + ((buffer & 0xFFFFFFEFu) * 4u);

    if (GVAR(uint32_t, slot + 0x398u) != lfb_address)
        return 0u;

    GVAR(uint32_t, slot + 0x398u) = 0xFFFFFFFFu;

    if (GC(gc, 0x388u) == 0u) {
        uint32_t remaining = GC(gc, 0x38Cu) - 1u;
        GC(gc, 0x38Cu) = remaining;
        if (remaining != 0u)
            return 1u;
        gdl_call_i4(FN_GR_SST_IDLE, idle_arg, 0u, 0u, 0u);
    }

    uint32_t sli_for_reserve = GC(gc, 0x3F4u);
    uint32_t required = ((0u - sli_for_reserve) & 4u) + (sli_for_reserve * 4u) + 16u;
    if (GCI(gc, GC_FIFO_ROOM) < (int32_t)required)
        gdl_call_i4(FN_GR_MAKE_ROOM, required, 0x80150070u, 0x279u, 0u);

    gaddr fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x00010261u);
    gdl_hw_write32(fifo + 4u * (1), GC(gc, 0x280u));
    gr_fifo_commit(gc, 8);

    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x00010221u);
    gdl_hw_write32(fifo + 4u * (1), GC(gc, GC_FBZMODE));
    gr_fifo_commit(gc, 8);

    if (GC(gc, 0x3F4u) != 0u) {
        fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, 0x00010241u);
        gdl_hw_write32(fifo + 4u * (1), 0u);
        gr_fifo_commit(gc, 8);
    }
    return 1u;
}

#define FN_GR_LFB_LOCK_IDLE 0x800FD6C8u

/* 0x8010086c grLfbLock: preserve the original O32 six-argument entry. */
uint32_t FUN_8010086c(uint32_t lock_type, int32_t buffer, uint32_t write_mode,
                      uint32_t origin, uint32_t pixel_pipeline, gaddr info)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t status_ptr = GVAR(uint32_t, gc + 4u);
    uint32_t lock_index = lock_type & 0xFFFFFFEFu;
    uint32_t accepted = 1u;
    uint32_t fbz_mode;
    uint32_t old_lock_count;
    uint32_t za_mode_shadow = 0u;
    uint32_t saved_color = 0u;

    if (lock_index == 0u) {
        if (GC(gc, 0x398u) != 0xFFFFFFFFu)
            return 0u;

        fbz_mode = GC(gc, 0x270u) & 0xFFFFDF3Fu;
        if (buffer == 1)
            fbz_mode |= 0x40u;
        else if ((int32_t)buffer < 2) {
            if (buffer != 0)
                accepted = 0u;
        } else if (buffer == 2) {
            fbz_mode |= 0x80u;
        } else {
            accepted = 0u;
        }
        if (origin != 0u)
            fbz_mode |= 0x2000u;

        GC(gc, 0x270u) = fbz_mode;
        GVAR(uint32_t, info + 0x10u) = origin;
        GVAR(uint32_t, info + 8u) = GC(gc, 0x3A0u) << 1;
    } else if (lock_index == 1u) {
        if (GC(gc, 0x39Cu) != 0xFFFFFFFFu)
            return 0u;

        za_mode_shadow = GC(gc, 0x26Cu) & 0xFFFEFFFFu;
        uint32_t write_mask = GC(gc, 0x270u) & 0xFFFFDEC0u;
        saved_color = GC(gc, 0x314u) |
                      ((uint32_t)GVAR(uint8_t, gc + 0x318u) << 24);
        int32_t signed_mode = (int32_t)write_mode;

        if (signed_mode == 3 || (signed_mode > 5 && signed_mode < 12))
            accepted = 0u;
        if (write_mode == 0xFFu) {
            write_mode = 15u;
            if (buffer != 2)
                write_mode = 0u;
        }

        if (buffer == 1) {
            if (write_mode == 15u)
                accepted = 0u;
            write_mask |= 0x10u;
        } else if ((int32_t)buffer < 2) {
            if (buffer == 0 && write_mode == 15u)
                accepted = 0u;
        } else if (buffer == 2 && write_mode != 15u) {
            accepted = 0u;
        }
        write_mask |= write_mode;
        if (origin != 0u)
            write_mask |= 0x2000u;
        if (pixel_pipeline != 0u) {
            write_mask |= 0x100u;
            za_mode_shadow = GC(gc, 0x26Cu) & 0xFFFCFFFFu;
            if (origin != 0u)
                za_mode_shadow |= 0x20000u;
        }

        fbz_mode = write_mask;
        GC(gc, 0x270u) = write_mask;
        GVAR(uint32_t, info + 0x10u) = origin;
        GVAR(uint32_t, info + 0x0Cu) = write_mode;

        switch (write_mask & 0xFu) {
        case 0u:
        case 1u:
        case 2u:
        case 15u:
            GVAR(uint32_t, info + 8u) = GC(gc, 0x3A0u) << 1;
            break;
        case 4u:
        case 5u:
        case 12u:
        case 13u:
        case 14u:
            GVAR(uint32_t, info + 8u) = GC(gc, 0x3A0u) << 2;
            break;
        default:
            break;
        }
    } else {
        return 0u;
    }

    GVAR(uint32_t, info + 4u) = GC(gc, 0x0Cu);
    if (accepted == 0u)
        return 0u;

    old_lock_count = GC(gc, 0x38Cu);
    GC(gc, 0x398u + lock_index * 4u) = (uint32_t)buffer;
    if (old_lock_count != 0u) {
        GC(gc, 0x38Cu) = 0u;
        (void)gdl_call_i4(FN_GR_LFB_LOCK_IDLE, status_ptr, 0u, 0u, 0u);
    }

    if (lock_index == 0u) {
        gaddr fifo = gr_fifo_reserve_bus(gc, 8, 0x80150070u, 0x1C5u);
        gdl_hw_write32(fifo, 0x00010229u);
        gdl_hw_write32(fifo + 4u * (1), fbz_mode);
        gr_fifo_commit(gc, 8u);
    } else {
        if (GCI(gc, GC_FIFO_ROOM) < 16)
            (void)gdl_call_i4(FN_GR_MAKE_ROOM, 16u, 0x80150070u, 0x1CBu, 0u);
        gaddr fifo_gc = GVAR(gaddr, G_GR_GC);
        gaddr fifo = GC(fifo_gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, 0x00818224u);
        gdl_hw_write32(fifo + 4u * (1), za_mode_shadow);
        gdl_hw_write32(fifo + 4u * (2), fbz_mode);
        gdl_hw_write32(fifo + 4u * (3), saved_color);
        gr_fifo_commit(fifo_gc, 16u);
    }

    if (GC(gc, 0x388u) == 0u) {
        (void)FUN_80102418();
        (void)gdl_call_i4(0x800FD4ACu, status_ptr, 0u, 0u, 0u);
        GC(gc, 0x38Cu) = old_lock_count + 1u;
    }
    return accepted;
}

static void gr_lfb_region_halfword(gaddr gc, uint32_t destination,
                                   gaddr source, uint32_t line)
{
    uint32_t lane = destination & 3u;
    uint32_t header = ((~(0xF3u >> lane) & 0xFu) << 26) | 0x8000000Du;
    gaddr fifo = gr_fifo_reserve_bus(gc, 12, 0x80150070u, line);
    gdl_hw_write32(fifo, header);
    gdl_hw_write32(fifo + 4u * (1), destination & 0x01FFFFFCu);
    uint32_t shift = ((4u - lane) * 8u - 16u) & 31u;
    uint32_t shifted = (uint32_t)GVAR(uint16_t, source) << shift;
    gdl_hw_write32(fifo + 4u * (2), (shifted >> 16) | (shifted << 16));
    gr_fifo_commit(gc, 12);
}

uint32_t FUN_80100ed0(uint32_t pixel_pipeline, uint32_t buffer,
                      uint32_t dst_x, uint32_t dst_y, uint32_t src_format,
                      uint32_t src_width, uint32_t src_height,
                      uint32_t src_stride, gaddr src_data)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr frame = gdl_guest_frame(0x70u);
    gaddr info = frame + 0x18u;
    uint32_t result = 1u;

    GC(gc, 0x388u) = 1u;
    GVAR(uint32_t, info) = 0x14u;

    uint32_t lock_mode = src_format == 0x80u ? 0u : src_format;
    gdl_guest_regs lock = { { 0x11u, buffer, lock_mode, 0u } };
    lock.stack[0] = pixel_pipeline;
    lock.stack[1] = info;
    lock.stack_words = 2u;
    gdl_guest_call(FN_GR_LFB_LOCK, &lock);
    if (lock.v0 == 0u) {
        GC(gc, 0x388u) = 0u;
        gdl_guest_frame_release();
        return 0u;
    }

    uint32_t dst_stride = GVAR(uint32_t, frame + 0x20u);
    if ((src_format >= 4u && src_format <= 5u) ||
        (src_format >= 12u && src_format <= 14u)) {
        uint32_t row_bytes = src_width << 2;
        uint32_t destination = dst_y * dst_stride + (dst_x << 2);
        uint32_t rows = src_height;

        while (rows != 0u) {
            --rows;
            uint32_t end = src_data + row_bytes;
            int32_t reserve_bytes = (int32_t)(row_bytes + 8u);
            gaddr fifo = gr_fifo_reserve_bus(gc, reserve_bytes, 0x80150070u, 0x373u);
            gdl_hw_write32(fifo, (src_width << 3) | 0x80000005u);
            gdl_hw_write32(fifo + 4u * (1), destination & 0x01FFFFFFu);
            uint32_t words = 0u;
            while (src_data < end) {
                gdl_hw_write32(fifo + 4u * (2u + words), GVAR(uint32_t, src_data));
                src_data += 4u;
                destination += 4u;
                ++words;
            }
            gr_fifo_commit(gc, (int32_t)(8u + words * 4u));
            destination += dst_stride - row_bytes;
            src_data += src_stride - row_bytes;
        }
    } else if (src_format <= 2u || src_format == 15u) {
        uint32_t row_bytes = src_width << 1;
        uint32_t destination = dst_y * dst_stride + (dst_x << 1);
        uint32_t src_gap = src_stride - row_bytes;
        uint32_t dst_gap = dst_stride - row_bytes;
        uint32_t rows = src_height;

        if ((((destination >> 1) ^ 1u) & 1u) == 0u) {
            while (rows != 0u) {
                --rows;
                uint32_t end = src_data + row_bytes;
                gr_lfb_region_halfword(gc, destination, src_data, 0x345u);
                src_data += 2u;
                destination += 2u;

                if (src_data < end) {
                    uint32_t words = (end - src_data) >> 2;
                    int32_t reserve_bytes = (int32_t)(words * 4u + 8u);
                    gaddr fifo = gr_fifo_reserve_bus(gc, reserve_bytes,
                                                     0x80150070u, 0x34Du);
                    gdl_hw_write32(fifo, (words << 3) | 0x80000005u);
                    gdl_hw_write32(fifo + 4u * (1), destination & 0x01FFFFFFu);
                    uint32_t copied = 0u;
                    while (copied < words) {
                        gdl_hw_write32(fifo + 4u * (2u + copied), GVAR(uint32_t, src_data));
                        src_data += 4u;
                        destination += 4u;
                        ++copied;
                    }
                    gr_fifo_commit(gc, (int32_t)(8u + copied * 4u));
                }

                if ((row_bytes & 3u) == 0u) {
                    gr_lfb_region_halfword(gc, destination, src_data, 0x358u);
                    src_data += 2u;
                    destination += 2u;
                }
                destination += dst_gap;
                src_data += src_gap;
            }
        } else {
            uint32_t command_count = (row_bytes & 0x7FFFFFFFu) >> 2;
            while (rows != 0u) {
                --rows;
                uint32_t end = src_data + row_bytes - 2u;
                if (src_data < end) {
                    int32_t reserve_bytes = (int32_t)((command_count + 1u) * 4u + 4u);
                    gaddr fifo = gr_fifo_reserve_bus(gc, reserve_bytes,
                                                     0x80150070u, 0x32Du);
                    gdl_hw_write32(fifo, (command_count << 3) | 0x80000005u);
                    gdl_hw_write32(fifo + 4u * (1), destination & 0x01FFFFFFu);
                    uint32_t copied = 0u;
                    while (src_data < end) {
                        gdl_hw_write32(fifo + 4u * (2u + copied), GVAR(uint32_t, src_data));
                        src_data += 4u;
                        destination += 4u;
                        ++copied;
                    }
                    gr_fifo_commit(gc, (int32_t)(8u + copied * 4u));
                }
                if ((row_bytes & 3u) != 0u) {
                    gr_lfb_region_halfword(gc, destination, src_data, 0x337u);
                    src_data += 2u;
                    destination += 2u;
                }
                destination += dst_gap;
                src_data += src_gap;
            }
        }
    } else if (src_format == 0x80u) {
        result = 0u;
    }

    gdl_guest_regs unlock = { { 1u, buffer, 0u, 0u } };
    gdl_guest_call(FN_GR_LFB_UNLOCK, &unlock);
    GC(gc, 0x388u) = 0u;
    gdl_guest_frame_release();
    return result;
}
