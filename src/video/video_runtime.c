#include "video_runtime.h"
#include "video_text_width.h"
#include "engine/gdl_engine.h"

extern void grGlideShutdown(void);

static uint64_t video_runtime_sign32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t video_runtime_call_i3(gaddr function, uint64_t a0,
                                      uint64_t a1, uint64_t a2)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a[2] = (uint32_t)a2;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64_mask = 7u;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

/* Carry the original guest call-site context across a nested raw callee.
 * This helper is for wrappers whose callees observe live A and saved registers. */
static void video_runtime_call_live_at(gaddr function, gaddr call_pc,
                                       gaddr call_sp, uint64_t *r2,
                                       uint64_t args[4], uint64_t saved[3])
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)args[i];
        regs.a64[i] = args[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u;
    regs.s0_64 = saved[0];
    regs.use_s1_64 = 1u;
    regs.s1_64 = saved[1];
    regs.use_s2_64 = 1u;
    regs.s2_64 = saved[2];
    gdl_guest_call_at(function, &regs, *r2, call_pc, call_sp);
    *r2 = regs.v0_64;
    for (uint32_t i = 0u; i < 4u; ++i)
        args[i] = regs.a64[i];
    saved[0] = regs.s0_64;
    saved[1] = regs.s1_64;
    saved[2] = regs.s2_64;
}

/* Carry all four live saved-register values through wrappers which invoke a
 * raw callback. The return PC and frame are the original JAL/JALR context. */
static void video_runtime_call_live_at4(gaddr function, gaddr call_pc,
                                        gaddr call_sp, uint64_t *r2,
                                        uint64_t args[4], uint64_t saved[4])
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)args[i];
        regs.a64[i] = args[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u; regs.s0_64 = saved[0];
    regs.use_s1_64 = 1u; regs.s1_64 = saved[1];
    regs.use_s2_64 = 1u; regs.s2_64 = saved[2];
    regs.use_s3_64 = 1u; regs.s3_64 = saved[3];
    gdl_guest_call_at(function, &regs, *r2, call_pc, call_sp);
    *r2 = regs.v0_64;
    for (uint32_t i = 0u; i < 4u; ++i)
        args[i] = regs.a64[i];
    saved[0] = regs.s0_64;
    saved[1] = regs.s1_64;
    saved[2] = regs.s2_64;
    saved[3] = regs.s3_64;
}


static int32_t video_runtime_sra1(uint32_t value);

/* 0x800DF07C: open the fixed video resource through the original guest
 * helper. The helper sees the original JAL+8 return PC and the live 0x18-byte
 * caller frame, including the saved entry RA at SP+0x10. */
uint64_t video_800df07c(void)
{
    const gaddr frame = gdl_guest_frame(0x18u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_ra;

    uint64_t saved[3] = {
        gdl_guest_gpr_read64(16u),
        gdl_guest_gpr_read64(17u),
        gdl_guest_gpr_read64(18u),
    };
    uint64_t args[4] = {
        video_runtime_sign32(0x8014BE68u),
        video_runtime_sign32(8u),
        0x9000u,
        0u,
    };
    uint64_t r2 = gdl_guest_entry_r2();
    video_runtime_call_live_at(0x800C9A10u, 0x800DF09Cu, frame,
                               &r2, args, saved);

    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(31u,
        video_runtime_sign32((uint32_t)entry_ra));
    return r2;
}

uint64_t video_800df1e8(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_ra;

    uint64_t saved[3] = {
        entry_s0,
        gdl_guest_gpr_read64(17u),
        gdl_guest_gpr_read64(18u),
    };
    uint64_t args[4] = {
        gdl_guest_gpr_read64(4u),
        gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u),
        gdl_guest_gpr_read64(7u),
    };
    uint64_t r2 = gdl_guest_entry_r2();

    video_runtime_call_live_at(0x800F7814u, 0x800DF1F8u, frame,
                               &r2, args, saved);
    saved[0] = r2;
    if ((int32_t)(uint32_t)r2 <= 0) {
        /* BLEZ at 0x800DF1FC has the live move a0,s0 at 0x800DF200. */
        args[0] = saved[0];
        enum { BREAK_GPR_MASK = (1u << 2) | (0xFu << 4) |
                                (7u << 16) | (1u << 29) | (1u << 31) };
        uint64_t live[32] = { 0u };
        live[2] = r2;
        for (uint32_t i = 0u; i < 4u; ++i)
            live[4u + i] = args[i];
        for (uint32_t i = 0u; i < 3u; ++i)
            live[16u + i] = saved[i];
        live[29] = video_runtime_sign32((uint32_t)frame);
        live[31] = video_runtime_sign32(0x800DF1F8u); /* JAL 0x800F7814 return PC */
        gdl_guest_break(0x800DF290u, 0x0000000Du, BREAK_GPR_MASK, live);
    }

#define VIDEO_DF1E8_CALL(FN, PC) \
    video_runtime_call_live_at((FN), (PC), frame, &r2, args, saved)
    args[0] = saved[0];
    args[1] = video_runtime_sign32(4u);
    args[2] = UINT64_MAX;
    VIDEO_DF1E8_CALL(0x800F74F8u, 0x800DF210u);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(4u);
    VIDEO_DF1E8_CALL(0x800F74D8u, 0x800DF21Cu);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(4u);
    args[2] = video_runtime_sign32(0x08000000u);
    VIDEO_DF1E8_CALL(0x800F74F8u, 0x800DF22Cu);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(1u);
    VIDEO_DF1E8_CALL(0x800F74D8u, 0x800DF238u);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(1u);
    args[2] = video_runtime_sign32(2u);
    VIDEO_DF1E8_CALL(0x800F74F8u, 0x800DF248u);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(4u);
    args[2] = video_runtime_sign32(0x08000000u);
    VIDEO_DF1E8_CALL(0x800F74F8u, 0x800DF258u);

    args[0] = video_runtime_sign32(1000u);
    VIDEO_DF1E8_CALL(0x80010F40u, 0x800DF260u);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(1u);
    args[2] = video_runtime_sign32(2u);
    VIDEO_DF1E8_CALL(0x800F74F8u, 0x800DF270u);

    args[0] = video_runtime_sign32(1000u);
    VIDEO_DF1E8_CALL(0x80010F40u, 0x800DF278u);

    args[0] = saved[0];
    args[1] = video_runtime_sign32(4u);
    args[2] = video_runtime_sign32(0x08000000u);
    VIDEO_DF1E8_CALL(0x800F74F8u, 0x800DF288u);
#undef VIDEO_DF1E8_CALL

    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(16u,
        video_runtime_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(31u,
        video_runtime_sign32((uint32_t)entry_ra));
    return r2;
}

/* 0x800DFF70: retain an initialized display descriptor, or install the
 * default callback descriptor and select it. VideoSelectBuffer is invoked at
 * the two raw JAL+8 boundaries so its register, frame and return context is
 * carried through the guest bridge. */
uint64_t video_800dff70(uint32_t value0, uint32_t value1)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_ra;

    uint64_t saved[3] = {
        entry_s0,
        entry_s1,
        gdl_guest_gpr_read64(18u),
    };
    uint64_t args[4] = {
        0u,
        gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u),
        gdl_guest_gpr_read64(7u),
    };
    uint64_t r2 = gdl_guest_entry_r2();
    video_runtime_call_live_at(0x800DF2A4u, 0x800DFF90u, frame,
                               &r2, args, saved);
    args[0] = r2;

    if (r2 != 0u &&
        GVAR(uint32_t, (gaddr)(uint32_t)r2) != 0u)
        goto done;

    const gaddr descriptor = 0x80212938u;
    GVAR(uint32_t, descriptor) = 0x802100E8u;
    GVAR(uint32_t, descriptor + 4u) = 0x80212668u;
    GVAR(uint32_t, descriptor + 8u) = value0;
    GVAR(uint32_t, descriptor + 12u) = value1;

    args[0] = video_runtime_sign32(descriptor);
    r2 = video_runtime_sign32(0x80212668u);
    video_runtime_call_live_at(0x800DF2A4u, 0x800DFFD0u, frame,
                               &r2, args, saved);

done:
    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(16u,
        video_runtime_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u,
        video_runtime_sign32((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(31u,
        video_runtime_sign32((uint32_t)entry_ra));
    return UINT64_C(0);
}

/* 0x800DFDEC: draw one cell in the selected software-video descriptor, set
 * its optional coverage bit, then invoke the two registered raw callbacks. */
uint64_t video_800dfdec(uint64_t x, uint64_t y, uint64_t color,
                        uint64_t attributes)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const uint64_t entry_s[4] = {
        gdl_guest_gpr_read64(16u), gdl_guest_gpr_read64(17u),
        gdl_guest_gpr_read64(18u), gdl_guest_gpr_read64(19u),
    };
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s[0];
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s[1];
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s[2];
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_s[3];
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)entry_ra;

    uint64_t live_s[4] = { x, y, attributes, color };
    uint64_t args[4] = { 0u, y, color, attributes };
    uint64_t r2;
    const uint32_t attribute_low = (uint32_t)live_s[2] & 3u;
    if (attribute_low != 0u) {
        r2 = attribute_low;
    } else {
        const uint32_t global_attributes = GVAR(uint32_t, 0x80212A54u);
        live_s[2] |= video_runtime_sign32(global_attributes);
        r2 = video_runtime_sign32(global_attributes);
    }
    video_runtime_call_live_at4(0x800DF2A4u, 0x800DFE30u, frame,
                                &r2, args, live_s);

    args[0] = r2;
    if (r2 != 0u) {
        const gaddr descriptor = (gaddr)(uint32_t)r2;
        const uint32_t buffer = GVAR(uint32_t, descriptor);
        args[1] = video_runtime_sign32(buffer);
        if (buffer != 0u) {
            if ((int64_t)live_s[1] < 0) {
                live_s[1] = video_runtime_sign32(
                    (uint32_t)(int32_t)(int16_t)GVAR(uint16_t, 0x80212A52u));
                live_s[0] = video_runtime_sign32(
                    (uint32_t)(int32_t)(int16_t)GVAR(uint16_t, 0x80212A50u));
            }

            const uint32_t max_height_word = GVAR(uint32_t, 0x8021D31Cu);
            const uint64_t max_height = video_runtime_sign32(max_height_word);
            if ((int64_t)live_s[1] >= (int64_t)max_height)
                live_s[1] = video_runtime_sign32(max_height_word - 1u);

            const uint32_t max_width_word = GVAR(uint32_t, 0x8021D324u);
            const uint64_t max_width = video_runtime_sign32(max_width_word);
            if ((int64_t)live_s[0] < 0) {
                const int32_t half_width = video_runtime_sra1(max_width_word + 1u);
                live_s[0] = video_runtime_sign32((uint32_t)half_width);
                if (!((int64_t)video_runtime_sign32(UINT32_MAX) <
                      (int64_t)live_s[0]))
                    live_s[0] = 0u;
            }
            if ((int64_t)live_s[0] >= (int64_t)max_width)
                live_s[0] = video_runtime_sign32(max_width_word - 1u);

            live_s[2] = (uint64_t)((uint32_t)live_s[2] & 0xFC00u);

            const uint32_t row_cells =
                (uint32_t)live_s[1] * max_width_word;
            const uint32_t cell_offset = (row_cells << 1) +
                ((uint32_t)live_s[0] << 1);
            const gaddr cell = (gaddr)((uint32_t)buffer + cell_offset);
            GVAR(uint16_t, cell) = (uint16_t)((uint32_t)live_s[3] |
                                               (uint32_t)live_s[2]);

            const uint32_t bitmap = GVAR(uint32_t, descriptor + 4u);
            if (bitmap != 0u) {
                const int32_t pixel_x = (int32_t)(uint32_t)live_s[0];
                const uint32_t row_offset =
                    ((uint32_t)live_s[1] * 3u) << 2;
                const uint32_t bit_word =
                    ((uint32_t)(pixel_x >> 5)) << 2;
                const gaddr bit_address =
                    (gaddr)(bitmap + row_offset + bit_word);
                const uint32_t bit = 1u << ((uint32_t)pixel_x & 31u);
                GVAR(uint32_t, bit_address) =
                    GVAR(uint32_t, bit_address) | bit;
                args[1] = (uint32_t)pixel_x & 31u;
            }

            args[0] = live_s[0];
            const uint32_t first_callback = GVAR(uint32_t, 0x8021D338u);
            r2 = video_runtime_sign32(first_callback);
            if (r2 != 0u) {
                args[1] = live_s[1];
                args[2] = live_s[3];
                args[3] = live_s[2];
                video_runtime_call_live_at4((gaddr)(uint32_t)r2,
                    0x800DFF28u, frame, &r2, args, live_s);
            }

            args[0] = live_s[0];
            const uint32_t second_callback = GVAR(uint32_t, 0x8021D340u);
            r2 = video_runtime_sign32(second_callback);
            if (r2 != 0u) {
                args[1] = live_s[1];
                args[2] = live_s[3];
                args[3] = live_s[2];
                video_runtime_call_live_at4((gaddr)(uint32_t)r2,
                    0x800DFF48u, frame, &r2, args, live_s);
            }
        }
    }

    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(16u + i,
            video_runtime_sign32((uint32_t)entry_s[i]));
    gdl_guest_gpr_out_set(31u,
        video_runtime_sign32((uint32_t)entry_ra));
    return r2;
}

/* 0x800DF2A4: O32 descriptor input; return the previous selected descriptor
 * as the original LW/DADDU sequence sign-extends it into r2. */
uint64_t video_800df2a4(gaddr descriptor)
{
    const uint32_t previous = GVAR(uint32_t, 0x8021294Cu);
    if (descriptor != 0u) {
        const uint32_t first_word = GVAR(uint32_t, descriptor);
        if (first_word == 0u)
            GVAR(uint32_t, 0x8021294Cu) = 0u;
        else
            GVAR(uint32_t, 0x8021294Cu) = descriptor;
    }
    return video_runtime_sign32(previous);
}

/* 0x800DE3F0: keep framebuffer addresses in guest space and let the original
 * guest callees perform the writes, preserving RAM aliases and mapped regions. */
uint64_t video_800de3f0(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    gdl_guest_regs active = { { 0u, 0u, 0u, 0u } };
    active.a[0] = 0u;
    active.a64[0] = 0u;
    active.a64_mask = 1u;
    gdl_guest_call(0x800DF2A4u, &active);
    const uint64_t selected = active.v0_64;
    uint64_t result = selected;

    if (selected == 0u) {
        /* 0x800DE410 is LUI v0,0x8022 in the BEQ delay slot. */
        result = video_runtime_sign32(0x80220000u);
    } else if (GVAR(uint32_t, 0x8021D348u) == 0u) {
        const uint32_t height = GVAR(uint32_t, 0x8021D31Cu);
        const uint32_t width = GVAR(uint32_t, 0x8021D324u);
        const uint32_t cells = height * width;
        const uint32_t byte_count = cells * 2u;
        /* selected is a descriptor address; this is only the guest pixel
         * address. Do not dereference it through host RAM here. */
        const gaddr buffer = GVAR(gaddr, (gaddr)selected);
        result = video_runtime_call_i3(0x800CD8D0u,
                                       video_runtime_sign32(buffer), 0u,
                                       video_runtime_sign32(byte_count));
    } else {
        const uint32_t height = GVAR(uint32_t, 0x8021D31Cu);
        /* ADDIU has a 32-bit word result sign-extended to 64 bits. Keep the
         * wrap before the signed branch test (INT32_MIN becomes INT32_MAX). */
        result = video_runtime_sign32(height);
        const uint32_t row_word = height - 1u;
        int64_t row = (int64_t)(int32_t)row_word;
        while (row >= 0) {
            const uint32_t width = GVAR(uint32_t, 0x8021D324u);
            result = video_runtime_call_i3(0x800DF334u, 0u,
                                           (uint64_t)row,
                                           video_runtime_sign32(width));
            if (row == 0)
                break;
            --row;
        }
    }

    gdl_guest_frame_release();
    return result;
}


/* A logical shift/bit-mask helper matching the raw MIPS SRA word operation. */
static int32_t video_runtime_sra1(uint32_t value)
{
    uint32_t shifted = value >> 1;
    if ((value & 0x80000000u) != 0u)
        shifted |= 0x80000000u;
    return (int32_t)shifted;
}

/* 0x800DF2CC: get the cursor as height+row, or set it from a biased linear
 * position. The caller uses zero to query, then passes the returned value
 * back to restore the cursor. */
uint64_t video_800df2cc(uint32_t position)
{
    const uint32_t height = GVAR(uint32_t, 0x8021D31Cu);
    const uint32_t width = GVAR(uint32_t, 0x8021D324u);
    const int32_t old_x = (int32_t)GVAR(int16_t, 0x80212A52u);
    const int32_t old_y = (int32_t)GVAR(int16_t, 0x80212A50u);
    const uint32_t area = (uint32_t)((int32_t)height * (int32_t)width);
    const uint64_t raw_position = video_runtime_sign32(position);

    if (raw_position >= (uint64_t)area) {
        const uint32_t adjusted = position - area;
        const uint32_t row = adjusted / width;
        const uint32_t column = adjusted % width;
        GVAR(uint16_t, 0x80212A50u) = (uint16_t)row;
        GVAR(uint16_t, 0x80212A52u) = (uint16_t)column;
    }

    const uint32_t row_from_bottom = height + (uint32_t)old_y;
    const uint32_t row_offset = (uint32_t)((int32_t)row_from_bottom *
                                           (int32_t)width);
    return video_runtime_sign32(row_offset + (uint32_t)old_x);
}

/* Raw 0x800DF334 and 0x800E03D4 both clear a packed 32-bit stencil row with
 * three words per display row. Keep guest addresses and read/write each word
 * through the project's guest-RAM alias map. */
static int video_runtime_clear_stencil_row(gaddr stencil, int32_t x,
                                           int32_t y, int32_t width,
                                           uint64_t *raw_r2)
{
    if (width <= 0)
        return 0;

    const uint32_t x_word = (uint32_t)x;
    const uint32_t width_word = (uint32_t)width;
    gaddr cursor = stencil + (uint32_t)y * 12u +
                   ((x_word >> 5) << 2);
    uint32_t shift = x_word & 31u;
    int32_t remaining = (int32_t)(width_word - 32u + shift);
    uint32_t mask = width_word < 32u ?
        ((1u << width_word) - 1u) : 0xFFFFFFFFu;

    for (;;) {
        const uint32_t inverse_mask = ~(mask << shift);
        const uint32_t old_word = GVAR(uint32_t, cursor);
        const uint32_t new_word = old_word & inverse_mask;
        GVAR(uint32_t, cursor) = new_word;
        /* The raw AND writes v1, while r2 remains the inverted mask in v0. */
        *raw_r2 = video_runtime_sign32(inverse_mask);
        if (remaining <= 0)
            break;

        cursor += 4u;
        shift = 0u;
        const uint32_t chunk = remaining >= 32 ? 32u :
                               (uint32_t)remaining;
        remaining -= (int32_t)chunk;
        mask = chunk == 32u ? 0xFFFFFFFFu : ((1u << chunk) - 1u);
    }
    return 1;
}

static uint64_t video_runtime_clear_color_row(gaddr color, int32_t screen_width,
                                              int32_t x, int32_t y,
                                              int32_t width)
{
    const uint32_t pixel_index = (uint32_t)y * (uint32_t)screen_width +
                                 (uint32_t)x;
    const gaddr destination = color + (pixel_index << 1);
    const uint32_t byte_count = (uint32_t)width << 1;
    return video_runtime_call_i3(0x800CD8D0u,
                                 video_runtime_sign32(destination), 0u,
                                 video_runtime_sign32(byte_count));
}

/* 0x800DF334: clear a clipped horizontal text span, then invoke the two
 * installed display callbacks with the clipped (x,y,width) O32 triplet. */
uint64_t video_800df334(uint32_t x_word, uint32_t y_word,
                        uint32_t width_word)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    uint64_t result = video_runtime_call_i3(0x800DF2A4u, 0u, 0u, 0u);
    const uint64_t selected = result;
    if (selected == 0u)
        goto done;

    const gaddr descriptor = (gaddr)selected;
    const gaddr color = GVAR(gaddr, descriptor);
    if (color == 0u)
        goto done;

    int32_t x = (int32_t)x_word;
    int32_t y = (int32_t)y_word;
    int32_t width = (int32_t)width_word;
    if (y < 0) {
        x = (int32_t)GVAR(int16_t, 0x80212A52u);
        y = (int32_t)GVAR(int16_t, 0x80212A50u);
    }

    const uint32_t height_word = GVAR(uint32_t, 0x8021D31Cu);
    const int32_t screen_height = (int32_t)height_word;
    if (y >= screen_height)
        y = (int32_t)(height_word - 1u);

    const uint32_t screen_width_word = GVAR(uint32_t, 0x8021D324u);
    const int32_t screen_width = (int32_t)screen_width_word;
    if (x < 0) {
        x = video_runtime_sra1(screen_width_word + 1u);
        if (x < 0)
            x = 0;
    }

    const int32_t last_x = (int32_t)(screen_width_word - 1u);
    if (last_x < x)
        x = last_x;
    const int32_t end_x = (int32_t)((uint32_t)x + (uint32_t)width);
    if (end_x >= screen_width)
        width = (int32_t)(screen_width_word - (uint32_t)x);

    const gaddr stencil = GVAR(gaddr, descriptor + 4u);
    if (stencil != 0u) {
        (void)video_runtime_clear_stencil_row(stencil, x, y, width, &result);
    } else {
        result = video_runtime_clear_color_row(color, screen_width, x, y,
                                               width);
    }

    gaddr callback = GVAR(gaddr, 0x8021D334u);
    result = video_runtime_sign32(callback);
    if (callback != 0u)
        result = video_runtime_call_i3(callback, video_runtime_sign32((uint32_t)x),
                                       video_runtime_sign32((uint32_t)y),
                                       video_runtime_sign32((uint32_t)width));
    callback = GVAR(gaddr, 0x8021D344u);
    result = video_runtime_sign32(callback);
    if (callback != 0u)
        result = video_runtime_call_i3(callback, video_runtime_sign32((uint32_t)x),
                                       video_runtime_sign32((uint32_t)y),
                                       video_runtime_sign32((uint32_t)width));
done:
    gdl_guest_frame_release();
    return result;
}

/* 0x800E03D4: installed secondary-buffer callback. It receives the already
 * clipped triplet from VideoClearRect and clears either stencil or color. */
uint64_t video_800e03d4(uint32_t x_word, uint32_t y_word,
                        uint32_t width_word)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)gdl_guest_frame(0x20u);
    uint64_t result = video_runtime_call_i3(0x800DF2A4u, 0u, 0u, 0u);
    const uint64_t selected = result;
    if (selected == 0u)
        goto done;

    const gaddr descriptor = (gaddr)selected;
    const gaddr color = GVAR(gaddr, descriptor);
    if (color == 0u) {
        result = video_runtime_sign32(0x80220000u);
        goto done;
    }

    const int32_t x = (int32_t)x_word;
    const int32_t y = (int32_t)y_word;
    int32_t width = (int32_t)width_word;
    const int32_t screen_height =
        (int32_t)GVAR(uint32_t, 0x8021D31Cu);
    if (y >= screen_height) {
        result = video_runtime_sign32(0x80220000u);
        goto done;
    }

    const uint32_t screen_width_word = GVAR(uint32_t, 0x8021D324u);
    const int32_t screen_width = (int32_t)screen_width_word;
    if (x >= screen_width) {
        result = video_runtime_sign32((uint32_t)x + (uint32_t)width);
        goto done;
    }

    const int32_t end_x = (int32_t)((uint32_t)x + (uint32_t)width);
    const int clipped = screen_width < end_x;
    if (clipped)
        width = (int32_t)(screen_width_word - (uint32_t)x);

    const gaddr stencil = GVAR(gaddr, descriptor + 4u);
    if (stencil != 0u) {
        if (width <= 0) {
            result = video_runtime_sign32(((uint32_t)x >> 5) << 2);
            goto done;
        }
        (void)video_runtime_clear_stencil_row(stencil, x, y, width, &result);
    } else {
        result = video_runtime_clear_color_row(color, screen_width, x, y,
                                               width);
    }

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x800E04FC: select or clear the auxiliary display callbacks, then return
 * the saved video mode. The caller uses 0 to clear, 1/2 to install callbacks,
 * and other values to retain the current callback set. */
uint64_t video_800e04fc(uint32_t requested_mode)
{
    const uint32_t previous_mode =
        GVAR(uint32_t, 0x8021D330u) == 0u
            ? 1u : GVAR(uint32_t, 0x80212A5Cu);
    const int32_t signed_request = (int32_t)requested_mode;
    const int install = signed_request > 0 && signed_request < 3;
    uint32_t stored_mode = previous_mode;

    if (requested_mode == 0u) {
        GVAR(uint32_t, 0x8021D330u) = 0u;
        GVAR(uint32_t, 0x8021D340u) = 0u;
        GVAR(uint32_t, 0x8021D344u) = 0u;
        GVAR(uint32_t, 0x8021D33Cu) = 0u;
        stored_mode = 0u;
    } else if (install) {
        GVAR(uint32_t, 0x8021D330u) = 0u;
        GVAR(uint32_t, 0x8021D340u) = 0u;
        GVAR(uint32_t, 0x8021D344u) = 0x800E03D4u;
        GVAR(uint32_t, 0x8021D33Cu) = 0x800E031Cu;
        stored_mode = requested_mode;
    }

    GVAR(uint32_t, 0x80212A5Cu) = stored_mode;
    return video_runtime_sign32(previous_mode);
}

/* 0x800DF66C: choose byte-count or custom-glyph mode from the attributes,
 * inheriting the active style only when the caller leaves mode bits zero. */
uint64_t video_800df66c(uint32_t attributes)
{
    uint32_t mode = attributes & 3u;
    if (mode == 0u)
        mode |= GVAR(uint32_t, 0x80212A54u);
    mode &= 3u;
    return video_runtime_sign32(mode == 3u ? 2u : 1u);
}

/* 0x800DF7CC: write one four-entry color ramp into the guest display table.
 * The fixed table is ordinary guest RAM at 0x80212950, not a framebuffer or
 * MMIO window. Preserve the raw halfword store order and word arithmetic. */
uint64_t video_800df7cc(uint32_t table_offset, uint32_t color_pair)
{
    const uint32_t selected_offset = table_offset & 0x7C00u;
    const gaddr destination =
        (gaddr)(0x80212950u + (selected_offset >> 7));
    const uint16_t high_color = (uint16_t)(color_pair >> 16);
    const uint16_t low_color = (uint16_t)color_pair;
    const uint16_t highlight = 0x1CE7u;
    const uint16_t shadow = (uint16_t)(
        ((color_pair & 0x0000FBDEu) >> 1) + 0x00000C63u);

    GVAR(uint16_t, destination) = high_color;
    GVAR(uint16_t, destination + 6u) = low_color;
    GVAR(uint16_t, destination + 2u) = highlight;
    GVAR(uint16_t, destination + 4u) = shadow;
    return video_runtime_sign32(0x00001CE7u);
}

/* 0x800DE544: install the eight raw 16-bit display ramps. The original has a
 * 0x18-byte frame and each call returns the final helper's raw v0 (0x1CE7). */
uint64_t video_800de544(void)
{
    static const struct {
        uint32_t offset;
        uint32_t color_pair;
    } ramps[] = {
        { 0x0000u, 0x1CE73DEFu },
        { 0x0400u, 0x1CE7001Fu },
        { 0x0800u, 0x1CE703E0u },
        { 0x0C00u, 0x1CE703FFu },
        { 0x1000u, 0x1CE77C00u },
        { 0x1400u, 0x1CE77C1Fu },
        { 0x1800u, 0x1CE77FE0u },
        { 0x1C00u, 0x1CE75EF7u },
    };
    uint64_t result = 0u;
    (void)gdl_guest_frame(0x18u);
    for (uint32_t i = 0u; i < sizeof ramps / sizeof ramps[0]; ++i)
        result = video_800df7cc(ramps[i].offset, ramps[i].color_pair);
    gdl_guest_frame_release();
    return result;
}

/* 0x800DF0E8: compute the fixed Resolution choice-mark mask and publish its
 * raw word result. The original 0x18-byte guest frame is live across the call. */
uint64_t video_Resolution_f0e8(void)
{
    (void)gdl_guest_frame(0x18u);
    gdl_guest_regs callee = { { 0u, 0u, 0u, 0u } };
    const uint32_t spec = 0x8014BB50u;
    callee.a[0] = spec;
    callee.a64[0] = video_runtime_sign32(spec);
    callee.a64_mask = 1u;
    gdl_guest_call(0x800E5D30u, &callee);
    const uint64_t result = callee.v0_64;
    GVAR(uint32_t, 0x802100E0u) = (uint32_t)result;
    gdl_guest_frame_release();
    return result;
}

/* 0x800DDE7C: save s0/ra, call the raw shutdown entry when the latch is
 * nonzero, then store one to the latch and return the constant result. */
uint64_t GlideOpenWindow_helper_de7c(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x18u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_ra;

    if (GVAR(uint32_t, 0x8020FFC8u) != 0u) {
        grGlideShutdown();
    }

    GVAR(uint32_t, 0x8020FFC8u) = 1u;
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(16u, video_runtime_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(31u, video_runtime_sign32((uint32_t)entry_ra));
    return UINT64_C(1);
}

/* 0x800DF4FC: compute the rendered text width, center the negative-X
 * sentinel, and clear the rows selected by the mode helper. */
uint64_t video_800df4fc(uint64_t x_input, uint64_t y_input,
                        uint64_t text, uint64_t attributes)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const uint64_t mode_result =
        video_800df66c((uint32_t)attributes);
    uint64_t text_width =
        video_800df5c8((gaddr)text, (uint32_t)attributes);
    int64_t x = (int64_t)x_input;

    if ((int64_t)x_input < 0) {
        const uint32_t screen_width = GVAR(uint32_t, 0x8021D324u);
        const uint32_t centered_x_word = screen_width -
            ((uint32_t)text_width - 1u);
        x = video_runtime_sign32(
            (uint32_t)video_runtime_sra1(centered_x_word));
        if (x < 0) {
            x = 0;
            text_width = video_runtime_sign32(screen_width);
        }
    }

    const int64_t row_limit = video_runtime_sign32(
        (uint32_t)y_input + 1u - (uint32_t)mode_result);
    int64_t row = (int64_t)y_input;
    int64_t row_bottom = row_limit;
    if (row_limit < 0) {
        row = video_runtime_sign32((uint32_t)mode_result - 1u);
        row_bottom = 0;
    }
    while (row >= row_bottom) {
        (void)video_800df334((uint32_t)x, (uint32_t)row,
                             (uint32_t)text_width);
        row = video_runtime_sign32((uint32_t)row - 1u);
    }

    gdl_guest_frame_release();
    return UINT64_C(1);
}

/* 0x800DE48C: restore the configured color-buffer mode, clear each Glide
 * color buffer, swap through them, then wait until the original status helper
 * reports idle. The string and all device-facing calls remain guest-backed. */
uint64_t video_SstColorBuff_e48c(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const uint64_t entry_s[3] = {
        gdl_guest_gpr_read64(16u),
        gdl_guest_gpr_read64(17u),
        gdl_guest_gpr_read64(18u),
    };
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s[0];
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s[1];
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s[2];
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_ra;

    uint64_t saved[3] = { entry_s[0], entry_s[1], entry_s[2] };
    uint64_t args[4] = {
        gdl_guest_gpr_read64(4u),
        gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u),
        gdl_guest_gpr_read64(7u),
    };
    uint64_t r2 = gdl_guest_entry_r2();

    args[0] = 0u;
    video_runtime_call_live_at(0x800E04FCu, 0x800DE4A0u, frame,
                               &r2, args, saved);
    args[0] = r2;
    video_runtime_call_live_at(0x800E04FCu, 0x800DE4A8u, frame,
                               &r2, args, saved);

    saved[1] = 0u;
    video_runtime_call_live_at(0x800DE3F0u, 0x800DE4B0u, frame,
                               &r2, args, saved);

    args[0] = video_runtime_sign32(0x8014BD00u);
    args[1] = video_runtime_sign32(2u);
    video_runtime_call_live_at(0x800DD18Cu, 0x800DE4C0u, frame,
                               &r2, args, saved);
    saved[2] = r2;

    for (;;) {
        args[0] = saved[1];
        video_runtime_call_live_at(0x80105510u, 0x800DE4CCu, frame,
                                   &r2, args, saved);
        saved[0] = 0u;

        if ((int64_t)saved[2] > 0) {
            for (;;) {
                args[0] = 0u;
                args[1] = args[0];
                args[2] = args[0];
                video_runtime_call_live_at(0x800FEB7Cu, 0x800DE4E4u,
                                           frame, &r2, args, saved);

                /* The increment is in DD224's jal delay slot. */
                saved[0] = video_runtime_sign32((uint32_t)saved[0] + 1u);
                video_runtime_call_live_at(0x800DD224u, 0x800DE4ECu,
                                           frame, &r2, args, saved);
                if ((int64_t)saved[0] >= (int64_t)saved[2])
                    break;
            }
        }

        saved[1] = video_runtime_sign32((uint32_t)saved[1] + 1u);
        if ((int64_t)saved[1] > 0)
            break;
    }

    args[0] = 0u;
    video_runtime_call_live_at(0x80105510u, 0x800DE50Cu, frame,
                               &r2, args, saved);
    do {
        video_runtime_call_live_at(0x80102440u, 0x800DE514u, frame,
                                   &r2, args, saved);
    } while (r2 != 0u);

    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 3u; ++i)
        gdl_guest_gpr_out_set(16u + i,
                              video_runtime_sign32((uint32_t)entry_s[i]));
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(31u,
                          video_runtime_sign32((uint32_t)entry_ra));
    return r2;
}


uint64_t video_800de53c(void)
{
    return gdl_guest_entry_r2();
}

uint64_t video_800dff64(uint64_t value)
{
    GVAR(uint32_t, 0x80212A54u) = (uint32_t)value;
    return video_runtime_sign32(0x80210000u);
}

/* 0x800DF110: wait for the requested FBI status-bit phase, returning one if
 * the frame-progress word changed while waiting.  The raw path polls bit 6 at
 * the A800 aperture and uses a bounded Count-style loop budget. */
uint64_t video_800df110(uint64_t wait_for_set)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s2;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_s3;
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)entry_ra;

    const uint32_t initial_count = GVAR(uint32_t, 0x8021D294u);
    gdl_guest_regs selector = { { 0u, 0u, 0u, 0u } };
    selector.a[0] = 0u;
    selector.a64[0] = 0u;
    selector.a64_mask = 1u;
    selector.use_s0_64 = 1u;
    selector.s0_64 = wait_for_set;
    selector.use_s1_64 = 1u;
    selector.s1_64 = UINT64_C(0x01312D00);
    selector.use_s2_64 = 1u;
    selector.s2_64 = video_runtime_sign32(initial_count);
    selector.use_s3_64 = 1u;
    selector.s3_64 = video_runtime_sign32(0x80220000u);
    gdl_guest_call_at(0x800F7830u, &selector, UINT64_C(0x40),
                      0x800DF144u, frame);
    const gaddr status_address = (gaddr)(uint32_t)selector.v0_64;
    const uint32_t target = wait_for_set != 0u ? 0x40u : 0u;
    uint32_t remaining = 0x01312D00u;
    uint32_t timed_out = 0u;

    const uint32_t after_aperture_count = GVAR(uint32_t, 0x8021D294u);
    if (after_aperture_count != initial_count)
        goto done;

    for (;;) {
        const uint32_t status = gdl_hw_read32(status_address);
        if ((status & 0x40u) != target)
            break;

        remaining -= 0x12Cu;
        if ((int32_t)remaining <= 0) {
            timed_out = 1u;
            goto done;
        }
        if (GVAR(uint32_t, 0x8021D294u) != initial_count)
            goto done;
    }

    if (GVAR(uint32_t, 0x8021D294u) != initial_count)
        goto done;

    for (;;) {
        const uint32_t status = gdl_hw_read32(status_address);
        if ((status & 0x40u) == target)
            break;

        remaining -= 0x12Cu;
        if ((int32_t)remaining <= 0) {
            timed_out = 1u;
            break;
        }
        if (GVAR(uint32_t, 0x8021D294u) != initial_count)
            break;
    }

done:
    {
        uint64_t result = 0u;
        if (timed_out == 0u)
            result = GVAR(uint32_t, 0x8021D294u) != initial_count ? 1u : 0u;
        gdl_guest_frame_release();
        gdl_guest_gpr_out_set(2u, result);
        gdl_guest_gpr_out_set(3u, video_runtime_sign32(0x80220000u));
        gdl_guest_gpr_out_set(4u, target);
        gdl_guest_gpr_out_set(5u, selector.v0_64);
        gdl_guest_gpr_out_set(16u,
            video_runtime_sign32((uint32_t)entry_s0));
        gdl_guest_gpr_out_set(17u,
            video_runtime_sign32((uint32_t)entry_s1));
        gdl_guest_gpr_out_set(18u,
            video_runtime_sign32((uint32_t)entry_s2));
        gdl_guest_gpr_out_set(19u,
            video_runtime_sign32((uint32_t)entry_s3));
        gdl_guest_gpr_out_set(31u,
            video_runtime_sign32((uint32_t)entry_ra));
        return result;
    }
}

/* 0x800DFFE8: expand the selected masked pixel rows into the destination
 * framebuffer. The optional flag 4 path waits for FBI position past 0xA003. */
uint64_t video_800dffe8(uint64_t output_base_arg, uint64_t flags_arg)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x50u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t entry_s4 = gdl_guest_gpr_read64(20u);
    const uint64_t entry_s5 = gdl_guest_gpr_read64(21u);
    const uint64_t entry_s6 = gdl_guest_gpr_read64(22u);
    const uint64_t entry_s7 = gdl_guest_gpr_read64(23u);
    const uint64_t entry_fp = gdl_guest_gpr_read64(30u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x28u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x2Cu) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)entry_s2;
    GVAR(uint32_t, frame + 0x34u) = (uint32_t)entry_s3;
    GVAR(uint32_t, frame + 0x38u) = (uint32_t)entry_s4;
    GVAR(uint32_t, frame + 0x3Cu) = (uint32_t)entry_s5;
    GVAR(uint32_t, frame + 0x40u) = (uint32_t)entry_s6;
    GVAR(uint32_t, frame + 0x44u) = (uint32_t)entry_s7;
    GVAR(uint32_t, frame + 0x48u) = (uint32_t)entry_fp;
    GVAR(uint32_t, frame + 0x4Cu) = (uint32_t)entry_ra;
    GVAR(uint32_t, frame + 0x50u) = (uint32_t)output_base_arg;
    GVAR(uint32_t, frame + 0x54u) = (uint32_t)flags_arg;

    gdl_guest_regs selected = { { 0u, 0u, 0u, 0u } };
    selected.a[0] = 0u;
    selected.a64[0] = 0u;
    selected.a64_mask = 1u;
    gdl_guest_call_at(0x800DF2A4u, &selected, gdl_guest_entry_r2(),
                      0x800E0024u, frame);
    const uint32_t descriptor = (uint32_t)selected.v0_64;
    uint64_t result = 0u;

    if (descriptor == 0u || GVAR(uint32_t, descriptor) == 0u) {
        result = video_runtime_sign32(0x80220000u);
        goto video_800dffe8_done;
    }

    const int32_t height = (int32_t)GVAR(uint32_t, 0x8021D31Cu);
    if (height <= 0) {
        result = video_runtime_sign32((uint32_t)height);
        goto video_800dffe8_done;
    }

    const int32_t width = (int32_t)GVAR(uint32_t, 0x8021D324u);
    const uint32_t flags = (uint32_t)flags_arg;
    const uint32_t source_base = GVAR(uint32_t, descriptor);
    const uint32_t mask_base = GVAR(uint32_t, descriptor + 4u);
    const uint32_t framebuffer = (uint32_t)output_base_arg;
    const uint32_t row_origin = GVAR(uint32_t, 0x8021D30Cu);
    const uint32_t output_row_stride = 0x800u;

    for (int32_t outer = 0; outer < height; ++outer) {
        uint32_t row = 0u;
        uint32_t column_mask = 0u;
        uint32_t mask_address = mask_base + (uint32_t)outer * 12u;
        uint32_t next_mask_address = mask_address;
        uint32_t scan_mask = 0u;
        uint32_t source = source_base;
        const uint32_t row_step = 8u * ((uint32_t)outer + 1u);
        const uint32_t output_y = (row_origin - row_step) << 11;

        while (width > 0 && row < (uint32_t)width) {
            if (column_mask == 0u) {
                mask_address = next_mask_address;
                scan_mask = GVAR(uint32_t, mask_address);
                next_mask_address = mask_address + 4u;
                if (scan_mask == 0u) {
                    if ((uint32_t)(width - 1) < row + 31u) {
                        row += 31u;
                        source += (((uint32_t)width & 0x1Fu) << 1) - 2u;
                    } else {
                        row += 0x3Eu;
                    }
                    row += 1u;
                    source += 2u;
                    continue;
                }
                column_mask = 1u;
            }

            if ((scan_mask & column_mask) == 0u) {
                ++row;
                column_mask <<= 1;
                source += 2u;
                continue;
            }

            const uint32_t source_color = GVAR(uint16_t, source);
            if (source_color != 0u) {
                if ((flags & 4u) != 0u) {
                    gdl_guest_regs aperture = { { 0u, 0u, 0u, 0u } };
                    aperture.a[0] = 0u;
                    aperture.a64[0] = 0u;
                    aperture.a64_mask = 1u;
                    gdl_guest_call_at(0x800F7830u, &aperture,
                                      (uint64_t)(flags & 2u),
                                      0x800E0120u, frame);
                    const gaddr status_address =
                        (gaddr)(uint32_t)aperture.v0_64;
                    uint32_t status = gdl_hw_read32(status_address);
                    uint32_t position = (status >> 12) & 0xFFFFu;
                    const uint32_t previous =
                        GVAR(uint32_t, 0x8021D3D0u);
                    if (position < previous)
                        GVAR(uint32_t, 0x8021D3D0u) = position;
                    while (position <= 0xA003u) {
                        status = gdl_hw_read32(status_address);
                        position = (status >> 12) & 0xFFFFu;
                    }
                }

                if ((flags & 2u) != 0u) {
                    const uint32_t current_mask =
                        GVAR(uint32_t, mask_address);
                    GVAR(uint32_t, mask_address) =
                        current_mask & ~column_mask;
                }

                const uint32_t palette = 0x80212950u +
                    ((source_color & 0x7C00u) >> 7);
                const uint32_t glyph = 0x800E05AAu +
                    ((source_color & 0x03FFu) << 4);
                const uint32_t output = framebuffer + row * 16u + output_y;

                if ((source_color & 0x8000u) != 0u) {
                    for (uint32_t glyph_row = 0u; glyph_row < 8u;
                         ++glyph_row) {
                        uint32_t pattern = GVAR(uint16_t,
                            glyph - glyph_row * 2u);
                        const uint32_t row_output =
                            output + glyph_row * output_row_stride;
                        for (uint32_t pair = 0u; pair < 4u; ++pair) {
                            const uint32_t first = pattern & 3u;
                            pattern >>= 2;
                            const uint32_t second = pattern & 3u;
                            pattern >>= 2;
                            const uint32_t low = GVAR(uint16_t,
                                palette + first * 2u);
                            const uint32_t high = GVAR(uint16_t,
                                palette + second * 2u);
                            /* Output may be the locked LFB aperture: a
                             * device-routed store, not a host pointer. */
                            gdl_hw_write32(row_output + pair * 4u,
                                           low | (high << 16));
                        }
                    }
                } else {
                    for (uint32_t glyph_row = 0u; glyph_row < 8u;
                         ++glyph_row) {
                        uint32_t pattern = GVAR(uint16_t,
                            glyph - glyph_row * 2u);
                        const uint32_t row_output =
                            output + glyph_row * output_row_stride;
                        for (uint32_t pixel = 0u; pixel < 8u; ++pixel) {
                            const uint32_t index = pattern & 3u;
                            pattern >>= 2;
                            if (index != 0u)
                                gdl_hw_write16(row_output + pixel * 2u,
                                    GVAR(uint16_t, palette + index * 2u));
                        }
                    }
                }
            }

            ++row;
            column_mask <<= 1;
            source += 2u;
        }
    }

video_800dffe8_done:
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(2u, result);
    gdl_guest_gpr_out_set(16u, video_runtime_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, video_runtime_sign32((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(18u, video_runtime_sign32((uint32_t)entry_s2));
    gdl_guest_gpr_out_set(19u, video_runtime_sign32((uint32_t)entry_s3));
    gdl_guest_gpr_out_set(20u, video_runtime_sign32((uint32_t)entry_s4));
    gdl_guest_gpr_out_set(21u, video_runtime_sign32((uint32_t)entry_s5));
    gdl_guest_gpr_out_set(22u, video_runtime_sign32((uint32_t)entry_s6));
    gdl_guest_gpr_out_set(23u, video_runtime_sign32((uint32_t)entry_s7));
    gdl_guest_gpr_out_set(30u, video_runtime_sign32((uint32_t)entry_fp));
    gdl_guest_gpr_out_set(31u, video_runtime_sign32((uint32_t)entry_ra));
    return result;
}



/* FUN_800DD9E0 is a bare BREAK followed by a self-jump. The original JALs into
 * it to report a fatal Glide error; deliver that BREAK as the typed guest
 * exception with the live caller tuple (V0, A0-A3, S0-S3 and the JAL+8 RA). */
static void video_runtime_error_break(gaddr return_pc, gaddr frame,
                                      uint64_t v0, const uint64_t args[4],
                                      const uint64_t saved[4])
{
    uint64_t gpr[32] = { 0u };
    gpr[2] = v0;
    for (uint32_t i = 0u; i < 4u; ++i) {
        gpr[4u + i] = args[i];
        gpr[16u + i] = saved[i];
    }
    gpr[29] = video_runtime_sign32(frame);
    gpr[31] = video_runtime_sign32(return_pc);
    gdl_guest_break(0x800DD9E0u, 0x0000000Du, UINT32_C(0xA00F00F4), gpr);
}

/* 0x800E031C: draw the masked text overlay straight into the locked linear
 * frame buffer.  Counts the overlay pass, saves the Glide state into a local
 * 0x138-byte block, disables effects with alpha test ALWAYS, locks the LFB
 * for writing, expands the overlay with flag 4 (wait for the raster) added to
 * the caller's flags, unlocks, and restores the saved Glide state.  A failed
 * lock skips drawing and the state restore; a failed unlock is fatal. */
uint64_t video_800e031c(uint64_t flags)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x178u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const gaddr state = frame + 0x30u;
    GVAR(uint32_t, frame + 0x168u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x16Cu) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x170u) = (uint32_t)entry_ra;

    uint64_t saved[4] = {
        flags, video_runtime_sign32(state),
        gdl_guest_gpr_read64(18u), gdl_guest_gpr_read64(19u),
    };
    uint64_t args[4] = {
        video_runtime_sign32(state), gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u),
    };

    const uint32_t pass_count = GVAR(uint32_t, 0x80212A58u) + 1u;
    GVAR(uint32_t, 0x80212A58u) = pass_count;
    uint64_t r2 = video_runtime_sign32(pass_count);
    video_runtime_call_live_at4(0x801047C8u, 0x800E034Cu, frame,
                                &r2, args, saved);           /* GlideCopyState */
    video_runtime_call_live_at4(0x800FFAA4u, 0x800E0354u, frame,
                                &r2, args, saved);           /* grDisableAllEffects */
    args[0] = 7u;                                            /* GR_CMP_ALWAYS */
    video_runtime_call_live_at4(0x800FEA4Cu, 0x800E035Cu, frame,
                                &r2, args, saved);           /* grAlphaTestFunction */

    /* LFB write lock of the back buffer; the info block is at SP+0x18. */
    GVAR(uint32_t, frame + 0x18u) = 0x14u;
    GVAR(uint32_t, frame + 0x10u) = 0u;
    GVAR(uint32_t, frame + 0x14u) = video_runtime_sign32(frame + 0x18u);
    args[0] = 1u; args[1] = 1u; args[2] = 1u; args[3] = 1u;
    r2 = video_runtime_sign32(frame + 0x18u);
    video_runtime_call_live_at4(0x8010086Cu, 0x800E0384u, frame,
                                &r2, args, saved);
    if (r2 != 0u) {
        args[0] = video_runtime_sign32(GVAR(uint32_t, frame + 0x1Cu));
        args[1] = saved[0] | 4u;                             /* ORI keeps the full S0 */
        video_runtime_call_live_at4(0x800DFFE8u, 0x800E0398u, frame,
                                    &r2, args, saved);
        args[0] = 1u; args[1] = 1u;
        video_runtime_call_live_at4(0x80100BD0u, 0x800E03A4u, frame,
                                    &r2, args, saved);       /* LFB unlock */
        if (r2 == 0u) {
            args[0] = video_runtime_sign32(0x8014C02Cu);
            args[1] = 0u;
            video_runtime_error_break(0x800E03B8u, frame, r2, args, saved);
        }
        args[0] = saved[1];                                  /* state block */
        video_runtime_call_live_at4(0x801000D0u, 0x800E03C0u, frame,
                                    &r2, args, saved);       /* grGlideSetState */
    }

    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(16u, video_runtime_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, video_runtime_sign32((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(31u, video_runtime_sign32((uint32_t)entry_ra));
    return r2;
}

/* 0x800DE5D8: clear the screen and draw a full-screen box.  Clears colour and
 * depth with grBufferClear(0, 0, 0), frames the whole display (width-1 by
 * height-1) with the given border and fill colour, waits until the Voodoo is
 * idle, optionally draws the text overlay (VideoTextOverlay(0)), swaps through
 * the timekeeper, and waits for idle again. */
uint64_t video_800de5d8(uint64_t color, uint64_t with_overlay)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)entry_ra;

    uint64_t saved[4] = {
        color, with_overlay,
        gdl_guest_gpr_read64(18u), gdl_guest_gpr_read64(19u),
    };
    uint64_t args[4] = { 0u, 0u, 0u, gdl_guest_gpr_read64(7u) };
    uint64_t r2 = gdl_guest_entry_r2();
    video_runtime_call_live_at4(0x800FEB7Cu, 0x800DE600u, frame,
                                &r2, args, saved);           /* grBufferClear */

    const uint32_t width = GVAR(uint32_t, 0x8021D318u);
    const uint32_t height = GVAR(uint32_t, 0x8021D30Cu);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)saved[0];
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)saved[0];
    args[0] = 0u;
    args[1] = 0u;
    args[2] = video_runtime_sign32(width - 1u);
    args[3] = video_runtime_sign32(height - 1u);
    r2 = video_runtime_sign32(0x80220000u);
    {
        /* 0x800DE17C reads its two colour words from the outgoing stack
         * slots; it is a C function with the same frame rules. */
        gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
        for (uint32_t i = 0u; i < 4u; ++i) {
            regs.a[i] = (uint32_t)args[i];
            regs.a64[i] = args[i];
        }
        regs.a64_mask = 0x0Fu;
        regs.capture_a64 = 0x0Fu;
        regs.stack[0] = (uint32_t)saved[0];
        regs.stack[1] = (uint32_t)saved[0];
        regs.stack_words = 2u;
        regs.use_s0_64 = 1u; regs.s0_64 = saved[0];
        regs.use_s1_64 = 1u; regs.s1_64 = saved[1];
        regs.use_s2_64 = 1u; regs.s2_64 = saved[2];
        regs.use_s3_64 = 1u; regs.s3_64 = saved[3];
        gdl_guest_call_at(0x800DE17Cu, &regs, r2, 0x800DE62Cu, frame);
        r2 = regs.v0_64;
        for (uint32_t i = 0u; i < 4u; ++i)
            args[i] = regs.a64[i];
        saved[0] = regs.s0_64;
        saved[1] = regs.s1_64;
        saved[2] = regs.s2_64;
        saved[3] = regs.s3_64;
    }

    do {
        video_runtime_call_live_at4(0x80102440u, 0x800DE634u, frame,
                                    &r2, args, saved);       /* Voodoo busy */
    } while (r2 != 0u);
    if (saved[1] != 0u) {
        args[0] = 0u;
        video_runtime_call_live_at4(0x800E031Cu, 0x800DE64Cu, frame,
                                    &r2, args, saved);
    }
    video_runtime_call_live_at4(0x800DD224u, 0x800DE654u, frame,
                                &r2, args, saved);           /* swap */
    do {
        video_runtime_call_live_at4(0x80102440u, 0x800DE65Cu, frame,
                                    &r2, args, saved);
    } while (r2 != 0u);

    gdl_guest_frame_release();
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(16u, video_runtime_sign32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, video_runtime_sign32((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(31u, video_runtime_sign32((uint32_t)entry_ra));
    return r2;
}
