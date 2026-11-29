#include "video_text_renderer.h"

#include "gdl_guest.h"
#include "video_runtime.h"
#include "engine/gdl_engine.h"

#define VIDEO_TEXT_WIDTH       0x800DF5C8u
#define VIDEO_MEM_COPY         0x800CD7F4u
#define VIDEO_FONT_RECORDS     0x8014BEC0u
#define VIDEO_SIGNED_GLYPH_MAP 0x8014BFA8u
#define VIDEO_FONT_COLOR_BASE  0x8014C028u
#define VIDEO_TEXT_CURSOR      0x80212A50u
#define VIDEO_TEXT_STYLE       0x80212A54u
#define VIDEO_HEIGHT            0x8021D31Cu
#define VIDEO_WIDTH             0x8021D324u
#define VIDEO_EVENT_CALLBACK    0x8021D330u
#define VIDEO_PIXEL_CALLBACK    0x8021D340u
#define VIDEO_TEXT_CALLBACK     0x8021D348u

static uint64_t video_text_renderer_sign32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t video_text_renderer_call4(gaddr function, uint32_t a0,
                                          uint32_t a1, uint32_t a2,
                                          uint32_t a3)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static void video_text_renderer_notify(gaddr callback, uint32_t x,
                                       uint32_t y, uint32_t color,
                                       uint32_t attributes)
{
    if (callback != 0u)
        (void)video_text_renderer_call4(callback, x, y, color, attributes);
}

static void video_text_renderer_store(gaddr pixels, uint32_t screen_width,
                                      uint32_t x, uint32_t y,
                                      uint32_t color, uint32_t attributes,
                                      uint32_t callback,
                                      int callback_before_store)
{
    const uint32_t pixel_offset = (y * screen_width + x) * 2u;
    const uint32_t value = color | attributes;
    if (callback_before_store)
        video_text_renderer_notify(callback, x, y, color, attributes);
    GVAR(uint16_t, pixels + pixel_offset) = (uint16_t)value;
    if (!callback_before_store)
        video_text_renderer_notify(callback, x, y, color, attributes);
}

static void video_text_renderer_mark(gaddr stencil, uint32_t x, uint32_t y,
                                     uint32_t count, int second_row)
{
    int32_t remaining = (int32_t)count;
    uint32_t bit = x & 31u;
    gaddr word = stencil + y * 12u + ((x >> 5) * 4u);

    while (remaining > 0) {
        const uint32_t width = (uint32_t)remaining < 32u ?
            (uint32_t)remaining : 32u;
        uint32_t mask = width == 32u ? UINT32_MAX :
            ((UINT32_C(1) << width) - 1u);
        mask <<= bit;
        GVAR(uint32_t, word) |= mask;
        if (second_row)
            GVAR(uint32_t, word - 12u) |= mask;

        remaining = remaining - 32 + (int32_t)bit;
        if (remaining <= 0)
            break;
        word += 4u;
        bit = 0u;
    }
}

uint64_t video_800df8a8(int32_t input_x, int32_t input_y,
                        uint32_t input_text, uint32_t input_attributes)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0xA8u);

    uint32_t attributes = input_attributes;
    if ((attributes & 3u) == 0u)
        attributes |= GVAR(uint32_t, VIDEO_TEXT_STYLE);

    gdl_guest_regs width_regs = { { 0u, 0u, 0u, 0u } };
    width_regs.a[0] = input_text;
    width_regs.a[1] = attributes;
    gdl_guest_call(VIDEO_TEXT_WIDTH, &width_regs);
    uint32_t text_width = (uint32_t)width_regs.v0_64;

    int32_t x = input_x;
    int32_t y = input_y;
    if (y < 0) {
        x = (int16_t)GVAR(uint16_t, VIDEO_TEXT_CURSOR + 2u);
        y = (int16_t)GVAR(uint16_t, VIDEO_TEXT_CURSOR);
    } else if (x < 0) {
        const uint32_t screen_width = GVAR(uint32_t, VIDEO_WIDTH);
        const int32_t centered = (int32_t)(screen_width - (text_width - 1u));
        x = centered >> 1;
        if (x < 0)
            x = 0;
    }

    const uint32_t screen_width = GVAR(uint32_t, VIDEO_WIDTH);
    const uint32_t screen_height = GVAR(uint32_t, VIDEO_HEIGHT);
    uint32_t text = input_text;
    if ((int32_t)((uint32_t)x + text_width) >= (int32_t)screen_width) {
        if ((int32_t)screen_width < x)
            x = (int32_t)screen_width;
        const uint32_t visible = screen_width - (uint32_t)x;
        if (visible != 0u) {
            const gaddr local = frame + 0x10u;
            (void)video_text_renderer_call4(VIDEO_MEM_COPY, local, text,
                                            visible, 0u);
            GVAR(uint8_t, local + visible) = 0u;
            text = local;
            text_width = visible;
        }
    }

    GVAR(uint16_t, VIDEO_TEXT_CURSOR + 2u) = (uint16_t)x;
    GVAR(uint16_t, VIDEO_TEXT_CURSOR) = (uint16_t)y;
    GVAR(uint16_t, VIDEO_TEXT_CURSOR + 2u) =
        (uint16_t)((uint32_t)x + text_width);

    uint32_t pixel_callback = GVAR(uint32_t, VIDEO_PIXEL_CALLBACK);
    if (GVAR(uint32_t, VIDEO_EVENT_CALLBACK) != 0u)
        pixel_callback = 0u;

    uint64_t result = 0u;
    if (y < 0 || (uint32_t)y >= screen_height)
        goto done;

    video_text_renderer_notify(GVAR(uint32_t, VIDEO_TEXT_CALLBACK),
                               (uint32_t)x, (uint32_t)y, text, attributes);

    gdl_guest_regs selected_regs = { { 0u, 0u, 0u, 0u } };
    selected_regs.a[0] = 0u;
    gdl_guest_call(0x800DF2A4u, &selected_regs);
    const uint32_t descriptor = (uint32_t)selected_regs.v0_64;
    if (descriptor == 0u)
        goto done;

    if (GVAR(uint32_t, VIDEO_EVENT_CALLBACK) == 0u) {
        gdl_guest_regs mode_regs = { { 0u, 0u, 0u, 0u } };
        mode_regs.a[0] = 1u;
        gdl_guest_call(0x800E04FCu, &mode_regs);
    }

    const gaddr pixels = GVAR(gaddr, descriptor);
    const gaddr stencil = GVAR(gaddr, descriptor + 4u);
    uint32_t rendered = text_width;
    const uint32_t mode = attributes & 3u;

    if (pixels != 0u) {
        if (mode == 3u) {
            uint32_t render_y = (uint32_t)y;
            if ((int32_t)render_y <= 0)
                render_y = 1u;
            rendered = 0u;
            const uint32_t color_base =
                GVAR(uint32_t, VIDEO_FONT_COLOR_BASE);
            for (uint32_t index = 0u;; ++index) {
                const int8_t character =
                    GVAR(int8_t, text + index);
                if (character == 0)
                    break;
                const int32_t pixel_x_signed =
                    (int32_t)((uint32_t)x + rendered);
                if (pixel_x_signed >= (int32_t)screen_width)
                    break;
                const uint32_t pixel_x = (uint32_t)pixel_x_signed;
                const int8_t glyph = GVAR(int8_t,
                    VIDEO_SIGNED_GLYPH_MAP + (uint8_t)character);

                if (glyph < 0) {
                    const uint32_t fallback =
                        (uint32_t)(int32_t)character + 6u;
                    const uint32_t top_offset =
                        ((render_y - 1u) * screen_width + pixel_x) * 2u;
                    GVAR(uint16_t, pixels + top_offset) =
                        (uint16_t)(attributes & 0xFC00u);
                    video_text_renderer_store(pixels, screen_width, pixel_x,
                        render_y, fallback, attributes & 0xFC00u,
                        pixel_callback, 0);
                } else {
                    const gaddr record = VIDEO_FONT_RECORDS +
                        (uint32_t)(uint8_t)glyph * 4u;
                    const uint32_t top_left = color_base +
                        GVAR(uint8_t, record);
                    const uint32_t bottom_left = color_base +
                        GVAR(uint8_t, record + 1u);
                    const uint32_t top_right = color_base +
                        GVAR(uint8_t, record + 2u);
                    const uint32_t bottom_right = color_base +
                        GVAR(uint8_t, record + 3u);
                    const uint8_t glyph_width = GVAR(uint8_t, record + 2u);

                    video_text_renderer_store(pixels, screen_width, pixel_x,
                        render_y - 1u, top_left, attributes & 0xFC00u,
                        pixel_callback, 0);
                    video_text_renderer_store(pixels, screen_width, pixel_x,
                        render_y, bottom_left, attributes & 0xFC00u,
                        pixel_callback, 0);
                    if (glyph_width != 0u) {
                        video_text_renderer_store(pixels, screen_width,
                            pixel_x + 1u, render_y - 1u, top_right,
                            attributes & 0xFC00u, pixel_callback, 0);
                        video_text_renderer_store(pixels, screen_width,
                            pixel_x + 1u, render_y, bottom_right,
                            attributes & 0xFC00u, pixel_callback, 0);
                        ++rendered;
                    }
                }
                ++rendered;
            }
            y = (int32_t)render_y;
        } else {
            for (uint32_t index = 0u;; ++index) {
                const int8_t character = GVAR(int8_t, text + index);
                if (character == 0)
                    break;
                const int32_t pixel_x_signed =
                    (int32_t)((uint32_t)x + index);
                if (pixel_x_signed >= (int32_t)screen_width)
                    break;
                const uint32_t pixel_x = (uint32_t)pixel_x_signed;
                const uint32_t color = character == 0x20 ? 0u :
                    (uint32_t)(int32_t)character + 6u;
                video_text_renderer_store(pixels, screen_width, pixel_x,
                    (uint32_t)y, color, attributes & 0xFC00u,
                    pixel_callback, 1);
            }
        }
    }

    if (pixels != 0u && stencil != 0u && rendered != 0u)
        video_text_renderer_mark(stencil, (uint32_t)x, (uint32_t)y,
                                 rendered, mode == 3u);

    result = video_text_renderer_sign32(rendered);
    const uint32_t final_callback =
        GVAR(uint32_t, VIDEO_EVENT_CALLBACK);
    if (final_callback != 0u)
        result = video_text_renderer_call4(final_callback, (uint32_t)x,
                                            (uint32_t)y, text, attributes);

done:
    gdl_guest_frame_release();
    return result;
}

static uint32_t video_text_renderer_call6(gaddr function, uint32_t a0,
                                          uint32_t a1, uint32_t a2,
                                          uint32_t a3, uint32_t stack4,
                                          uint32_t stack5)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    regs.stack[0] = stack4;
    regs.stack[1] = stack5;
    regs.stack_words = 2u;
    gdl_guest_call(function, &regs);
    return (uint32_t)regs.v0_64;
}

static uint32_t video_text_renderer_call2(gaddr function, uint32_t a0,
                                          uint32_t a1)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    regs.a[0] = a0;
    regs.a[1] = a1;
    gdl_guest_call(function, &regs);
    return (uint32_t)regs.v0_64;
}

/* DEB1C's lock/unlock calls are raw JALs inside its 120-byte guest frame.
 * Preserve the exact callsite register and stack tuple for those two targets. */
static uint64_t video_deb1c_call_at(gaddr function, gaddr return_pc,
                                    gaddr frame, uint64_t entry_r2,
                                    const uint64_t args[4],
                                    const uint64_t saved[8], uint64_t fp,
                                    uint64_t gp, uint32_t stack0,
                                    uint32_t stack1, gdl_guest_regs *out)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)args[i];
        regs.a64[i] = args[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.stack[0] = stack0;
    regs.stack[1] = stack1;
    regs.stack_words = 2u;
    regs.s0_64 = saved[0]; regs.use_s0_64 = 1u;
    regs.s1_64 = saved[1]; regs.use_s1_64 = 1u;
    regs.s2_64 = saved[2]; regs.use_s2_64 = 1u;
    regs.s3_64 = saved[3]; regs.use_s3_64 = 1u;
    regs.s4_64 = saved[4]; regs.use_s4_64 = 1u;
    regs.s5_64 = saved[5]; regs.use_s5_64 = 1u;
    regs.live_gpr_mask = (UINT32_C(1) << 22) | (UINT32_C(1) << 23) |
                         (UINT32_C(1) << 28) | (UINT32_C(1) << 30);
    regs.live_gpr[22] = saved[6];
    regs.live_gpr[23] = saved[7];
    regs.live_gpr[28] = gp;
    regs.live_gpr[30] = fp;
    gdl_guest_call_at(function, &regs, entry_r2, return_pc, frame);
    if (out != 0)
        *out = regs;
    return regs.v0_64;
}

static void video_deb1c_guest_break(uint32_t pc, uint32_t word,
                                    uint32_t numerator, uint32_t doubled,
                                    uint32_t count, uint32_t words_end,
                                    gaddr frame)
{
    const uint32_t mask = UINT32_C(0xA00001FC);
    uint64_t gpr[32] = { 0u };
    gpr[2] = video_text_renderer_sign32(numerator);
    gpr[3] = video_text_renderer_sign32(doubled);
    gpr[4] = video_text_renderer_sign32(0x80220000u);
    gpr[5] = 0u;
    gpr[6] = video_text_renderer_sign32(count);
    gpr[7] = video_text_renderer_sign32(1u);
    gpr[8] = video_text_renderer_sign32(words_end);
    gpr[29] = video_text_renderer_sign32(frame);
    gpr[31] = gdl_guest_gpr_read64(31u);
    gdl_guest_break(pc, word, mask, gpr);
}

static void video_deb1c_save_entry_registers(gaddr frame,
                                             uint64_t saved[10])
{
    static const uint8_t registers[10] = {
        16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u
    };
    for (uint32_t i = 0u; i < 10u; ++i)
        saved[i] = gdl_guest_gpr_read64(registers[i]);

    for (uint32_t i = 0u; i < 8u; ++i)
        GVAR(uint32_t, frame + 0x50u + i * 4u) = (uint32_t)saved[i];
    GVAR(uint32_t, frame + 0x70u) = (uint32_t)saved[8];
    GVAR(uint32_t, frame + 0x74u) = (uint32_t)saved[9];
}

static void video_deb1c_restore_entry_registers(const uint64_t saved[10])
{
    static const uint8_t registers[10] = {
        16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u
    };
    for (uint32_t i = 0u; i < 10u; ++i)
        gdl_guest_gpr_out_set(registers[i],
                             video_text_renderer_sign32((uint32_t)saved[i]));
}

/* 0x800DEB1C builds LFB mask rows from a zero-terminated list. Its empty-list
 * path is the original typed BREAK 7 at 0x800DEB9C. */
uint64_t video_800deb1c(uint32_t input_words)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x78u);
    uint64_t saved[10];
    video_deb1c_save_entry_registers(frame, saved);
    GVAR(uint32_t, frame + 0x78u) = input_words;
    GVAR(uint32_t, frame + 0x18u) = 20u;

    uint32_t count = 0u;
    uint32_t words_end = input_words;
    while (GVAR(uint32_t, words_end) != 0u) {
        words_end += 4u;
        ++count;
    }

    const uint32_t font_height = GVAR(uint32_t, 0x8014BE64u);
    const uint32_t doubled = font_height << 1;
    const uint32_t numerator = GVAR(uint32_t, 0x8021D30Cu) - doubled;
    if (count == 0u) {
        video_deb1c_guest_break(0x800DEB9Cu, 0x0007000Du,
                                numerator, doubled, count, words_end, frame);
    }
    if (count == UINT32_MAX && numerator == UINT32_C(0x80000000)) {
        video_deb1c_guest_break(0x800DEBB4u, 0x0006000Du,
                                numerator, doubled, count, words_end, frame);
    }
    const int32_t row_count = (int32_t)numerator / (int32_t)count;

    uint32_t shift = 1u;
    while ((int32_t)(1u << shift) < 31)
        ++shift;
    const uint32_t step_shift = shift << 1;
    const uint32_t step = (1u << shift) | (1u << step_shift) | 1u;
    const uint32_t digit_mask = 31u << step_shift;
    GVAR(uint32_t, frame + 0x34u) = step;
    GVAR(uint32_t, frame + 0x38u) = step_shift;
    GVAR(uint32_t, frame + 0x3Cu) = step_shift;

    GVAR(uint32_t, frame + 0x10u) = 0u;
    GVAR(uint32_t, frame + 0x14u) = frame + 0x18u;
    const uint64_t one = video_text_renderer_sign32(1u);
    const uint64_t lock_args[4] = { one, one, one, one };
    const uint64_t lock_saved[8] = {
        video_text_renderer_sign32((uint32_t)row_count),
        saved[1], saved[2], saved[3], saved[4],
        video_text_renderer_sign32(31u),
        video_text_renderer_sign32(31u << shift),
        video_text_renderer_sign32(31u << step_shift),
    };
    gdl_guest_regs lock_state;
    const uint64_t lock_result = video_deb1c_call_at(
        0x8010086Cu, 0x800DEC98u, frame,
        video_text_renderer_sign32(frame + 0x18u), lock_args, lock_saved,
        video_text_renderer_sign32(0u), gdl_guest_gpr_read64(28u),
        0u, frame + 0x18u, &lock_state);
    if (lock_result == 0u) {
        gdl_guest_frame_release();
        video_deb1c_restore_entry_registers(saved);
        return 0u;
    }

    const int32_t surface_height =
        (int32_t)GVAR(uint32_t, 0x8021D318u);
    const int32_t tile_count = surface_height / 35;
    const uint32_t offset_pixels =
        (GVAR(uint32_t, 0x8021D30Cu) - font_height) << 10;
    const uint32_t surface_base = GVAR(uint32_t, frame + 0x1Cu) +
                                  (offset_pixels << 1);
    const uint32_t remainder_bits =
        (uint32_t)surface_height - (uint32_t)tile_count * 32u;
    uint32_t y_bits = (uint32_t)((int32_t)(remainder_bits +
                                           (remainder_bits >> 31)) >> 1);
    const uint32_t first_y_bits = y_bits;
    int32_t result = 0;
    const int32_t horizontal_words = tile_count / 2;
    const int32_t vertical_words = row_count;
    const uint32_t row_stride = 0x800u;
    uint32_t bits = 0u;
    uint64_t live_a2 = lock_state.a64[2];
    uint64_t live_a3 = lock_state.a64[3];

    for (uint32_t row = 0u; row < 32u; ++row) {
        GVAR(uint32_t, frame + 0x48u) = 0u;
        GVAR(uint32_t, frame + 0x30u) = first_y_bits;
        const uint32_t y_half_bits = (uint32_t)((int32_t)(y_bits +
                                            (y_bits >> 31)) >> 1);
        uint32_t destination = surface_base + (y_half_bits << 2);
        uint32_t word_ptr = GVAR(uint32_t, frame + 0x78u);

        for (;;) {
            const uint32_t source_mask = GVAR(uint32_t, word_ptr);
            if (source_mask == 0u)
                break;

            /* Raw DED A8 clears a3 for each nonzero mask. The vertical
             * loop publishes the last a2/a3 counters seen at DEE30. */
            live_a3 = video_text_renderer_sign32(0u);
            if (vertical_words > 0 && horizontal_words > 0) {
                live_a2 = video_text_renderer_sign32(
                    (uint32_t)horizontal_words);
                live_a3 = video_text_renderer_sign32(
                    (uint32_t)vertical_words);
            }

            const uint32_t digit = (bits & digit_mask) >> step_shift;
            const uint32_t value =
                ((digit << 10) | (digit << 5) | (bits & 31u)) &
                source_mask;
            const uint32_t packed = value | (value << 16);
            if (vertical_words > 0) {
                uint32_t line = destination;
                for (int32_t v = 0; v < vertical_words; ++v) {
                    if (horizontal_words > 0) {
                        for (int32_t h = 0; h < horizontal_words; ++h)
                            gdl_hw_write32(line + (uint32_t)h * 4u, packed);
                    }
                    line -= row_stride;
                }
                destination = line;
            }
            word_ptr += 4u;
        }
        bits += step;
        y_bits += (uint32_t)tile_count;
    }

    result = (int32_t)GVAR(uint32_t, frame + 0x30u);
    const uint64_t unlock_args[4] = { one, one, live_a2, live_a3 };
    const int32_t raw_tile_sign = tile_count < 0 ? -1 : 0;
    const uint64_t unlock_saved[8] = {
        video_text_renderer_sign32((uint32_t)raw_tile_sign),
        video_text_renderer_sign32(32u),
        video_text_renderer_sign32((uint32_t)horizontal_words),
        video_text_renderer_sign32(31u),
        video_text_renderer_sign32(surface_base),
        lock_state.s5_64, lock_state.live_gpr[22], lock_state.live_gpr[23],
    };
    (void)video_deb1c_call_at(
        0x80100BD0u, 0x800DEE38u, frame,
        video_text_renderer_sign32(1u), unlock_args, unlock_saved,
        lock_state.live_gpr[30], lock_state.live_gpr[28],
        GVAR(uint32_t, frame + 0x10u),
        GVAR(uint32_t, frame + 0x14u), 0);
    gdl_guest_frame_release();
    video_deb1c_restore_entry_registers(saved);
    return video_text_renderer_sign32((uint32_t)result);
}

/* DE17C draws an inclusive, clipped LFB rectangle. Its raw lock and unlock
 * calls share the function's 0x50-byte frame and exact JAL return PCs. */
static uint64_t video_de17c_call_at(gaddr function, gaddr return_pc,
                                    gaddr frame, uint64_t entry_r2,
                                    const uint64_t args[4],
                                    const uint64_t saved[8], uint64_t fp,
                                    uint64_t gp, uint32_t stack0,
                                    uint32_t stack1, gdl_guest_regs *out)
{
    gdl_guest_regs regs = { { 0u, 0u, 0u, 0u } };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)args[i];
        regs.a64[i] = args[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.stack[0] = stack0;
    regs.stack[1] = stack1;
    regs.stack_words = 2u;
    regs.s0_64 = saved[0]; regs.use_s0_64 = 1u;
    regs.s1_64 = saved[1]; regs.use_s1_64 = 1u;
    regs.s2_64 = saved[2]; regs.use_s2_64 = 1u;
    regs.s3_64 = saved[3]; regs.use_s3_64 = 1u;
    regs.s4_64 = saved[4]; regs.use_s4_64 = 1u;
    regs.s5_64 = saved[5]; regs.use_s5_64 = 1u;
    regs.live_gpr_mask = (UINT32_C(1) << 22) | (UINT32_C(1) << 23) |
                         (UINT32_C(1) << 28) | (UINT32_C(1) << 30);
    regs.live_gpr[22] = saved[6];
    regs.live_gpr[23] = saved[7];
    regs.live_gpr[28] = gp;
    regs.live_gpr[30] = fp;
    gdl_guest_call_at(function, &regs, entry_r2, return_pc, frame);
    if (out != 0)
        *out = regs;
    return regs.v0_64;
}

static void video_de17c_save_entry(gaddr frame, uint64_t saved[9])
{
    static const uint8_t registers[8] = {
        16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u
    };
    for (uint32_t i = 0u; i < 8u; ++i) {
        saved[i] = gdl_guest_gpr_read64(registers[i]);
        if (i < 7u)
            GVAR(uint32_t, frame + 0x30u + i * 4u) = (uint32_t)saved[i];
    }
    saved[8] = gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x4Cu) = (uint32_t)saved[8];
}

static void video_de17c_restore_entry(const uint64_t saved[9])
{
    static const uint8_t registers[8] = {
        16u, 17u, 18u, 19u, 20u, 21u, 22u, 31u
    };
    for (uint32_t i = 0u; i < 8u; ++i)
        gdl_guest_gpr_out_set(registers[i],
            video_text_renderer_sign32(saved[i < 7u ? i : 8u]));
}

/* FUN_800DD9E0 is a bare BREAK followed by a self-jump: the original JALs
 * into it as a fatal-error report. Deliver that BREAK as the typed guest
 * exception with the live caller tuple (V0, A0-A3, S0-S7, GP, SP, FP and the
 * JAL+8 return address). */
static void video_de17c_error_break(gaddr return_pc, gaddr frame,
                                    uint64_t v0, const uint64_t args[4],
                                    const uint64_t saved[8], uint64_t fp,
                                    uint64_t gp)
{
    uint64_t gpr[32] = { 0u };
    gpr[2] = v0;
    for (uint32_t i = 0u; i < 4u; ++i)
        gpr[4u + i] = args[i];
    for (uint32_t i = 0u; i < 8u; ++i)
        gpr[16u + i] = saved[i];
    gpr[28] = gp;
    gpr[29] = video_text_renderer_sign32(frame);
    gpr[30] = fp;
    gpr[31] = video_text_renderer_sign32(return_pc);
    gdl_guest_break(0x800DD9E0u, 0x0000000Du, UINT32_C(0xF0FF00F4), gpr);
}

uint64_t video_800de17c(uint32_t input_x0, uint32_t input_y0,
                        uint32_t input_x1, uint32_t input_y1,
                        uint32_t input_border_color,
                        uint32_t input_fill_color)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x50u);
    uint64_t entry_saved[9];
    video_de17c_save_entry(frame, entry_saved);

    int32_t x_min = (int32_t)input_x0;
    int32_t x_max = (int32_t)input_x1;
    int32_t y_max = (int32_t)input_y0;
    int32_t y_min = (int32_t)input_y1;
    if (x_min < 0) x_min = 0;
    if (x_max < 0) x_max = 0;
    /* The original lower-clamps first, then restores the unmodified endpoint
     * when the pair is reversed. This can reintroduce a negative endpoint. */
    if (x_max < x_min) {
        x_min = (int32_t)input_x1;
        x_max = (int32_t)input_x0;
    }
    if (y_max < 0) y_max = 0;
    if (y_min < 0) y_min = 0;
    if (y_max < y_min) {
        y_max = (int32_t)input_y1;
        y_min = (int32_t)input_y0;
    }

    const uint32_t screen_width = GVAR(uint32_t, 0x8021D318u);
    if (x_max >= (int32_t)screen_width) x_max = (int32_t)(screen_width - 1u);
    if (x_min >= (int32_t)screen_width) x_min = (int32_t)(screen_width - 1u);
    if (y_max >= 0x400) y_max = 0x3FF;
    if (y_min >= 0x400) y_min = 0x3FF;

    uint32_t border_color = input_border_color & 0x7FFFu;
    border_color |= border_color << 16;
    uint32_t fill_color = input_fill_color & 0x7FFFu;
    fill_color |= fill_color << 16;

    uint64_t live_saved[8] = {
        video_text_renderer_sign32((uint32_t)x_max),
        video_text_renderer_sign32((uint32_t)y_min),
        video_text_renderer_sign32((uint32_t)x_min),
        video_text_renderer_sign32((uint32_t)y_max),
        video_text_renderer_sign32(fill_color),
        video_text_renderer_sign32(border_color),
        video_text_renderer_sign32(0x400u), entry_saved[7]
    };
    uint64_t live_fp = gdl_guest_gpr_read64(30u);
    uint64_t live_gp = gdl_guest_gpr_read64(28u);
    GVAR(uint32_t, frame + 0x10u) = 0u;
    GVAR(uint32_t, frame + 0x14u) = video_text_renderer_sign32(frame + 0x18u);
    GVAR(uint32_t, frame + 0x18u) = 0x14u;

    const uint64_t lock_args[4] = { 1u, 1u, 1u, 1u };
    gdl_guest_regs lock_state;
    const uint64_t lock_result = video_de17c_call_at(
        0x8010086Cu, 0x800DE274u, frame,
        video_text_renderer_sign32(frame + 0x18u), lock_args, live_saved,
        live_fp, live_gp, 0u, frame + 0x18u, &lock_state);
    live_saved[0] = lock_state.s0_64; live_saved[1] = lock_state.s1_64;
    live_saved[2] = lock_state.s2_64; live_saved[3] = lock_state.s3_64;
    live_saved[4] = lock_state.s4_64; live_saved[5] = lock_state.s5_64;
    live_saved[6] = lock_state.live_gpr[22]; live_saved[7] = lock_state.live_gpr[23];
    live_fp = lock_state.live_gpr[30];
    live_gp = lock_state.live_gpr[28];
    if (lock_result == 0u) {
        const uint64_t error_args[4] = {
            video_text_renderer_sign32(0x8014BD44u), 0u,
            lock_state.a64[2], lock_state.a64[3]
        };
        video_de17c_error_break(0x800DE288u, frame, lock_result,
                                error_args, live_saved, live_fp, live_gp);
    }

    x_max = (int32_t)live_saved[0];
    y_min = (int32_t)live_saved[1];
    x_min = (int32_t)live_saved[2];
    y_max = (int32_t)live_saved[3];
    fill_color = (uint32_t)live_saved[4];
    border_color = (uint32_t)live_saved[5];
    const gaddr framebuffer = GVAR(uint32_t, frame + 0x1Cu);
    const uint32_t lfb_stride = 0x800u;
    const uint16_t fill_pixel = (uint16_t)fill_color;
    const uint16_t border_pixel = (uint16_t)border_color;

    for (int32_t y = y_min + 1; y < y_max; ++y) {
        for (int32_t x = x_min + 1; x < x_max; ++x) {
            const uint32_t address = framebuffer + (uint32_t)y * lfb_stride +
                                     (uint32_t)x * 2u;
            gdl_hw_write16(address, fill_pixel);
        }
    }
    for (int32_t x = x_min; x <= x_max; ++x) {
        const uint32_t offset = (uint32_t)x * 2u;
        gdl_hw_write16(framebuffer + (uint32_t)y_min * lfb_stride + offset,
                       border_pixel);
        gdl_hw_write16(framebuffer + (uint32_t)y_max * lfb_stride + offset,
                       border_pixel);
    }
    for (int32_t y = y_min + 1; y < y_max; ++y) {
        const uint32_t row = framebuffer + (uint32_t)y * lfb_stride;
        gdl_hw_write16(row + (uint32_t)x_min * 2u, border_pixel);
        gdl_hw_write16(row + (uint32_t)x_max * 2u, border_pixel);
    }

    const int32_t unlock_a2 = y_max == y_min ? y_min - 1 : y_min;
    const uint32_t unlock_a3 = (y_max - y_min) >= 2 ?
        (uint32_t)x_max << 1 : (uint32_t)framebuffer;
    const uint64_t unlock_args[4] = {
        1u, 1u, video_text_renderer_sign32((uint32_t)unlock_a2),
        video_text_renderer_sign32(unlock_a3)
    };
    gdl_guest_regs unlock_state;
    const uint64_t unlock_result = video_de17c_call_at(
        0x80100BD0u, 0x800DE3B0u, frame, 0u, unlock_args, live_saved,
        live_fp, live_gp, GVAR(uint32_t, frame + 0x10u),
        GVAR(uint32_t, frame + 0x14u), &unlock_state);
    if (unlock_result == 0u) {
        const uint64_t error_args[4] = {
            video_text_renderer_sign32(0x8014BD5Cu), 0u,
            unlock_state.a64[2], unlock_state.a64[3]
        };
        live_saved[0] = unlock_state.s0_64; live_saved[1] = unlock_state.s1_64;
        live_saved[2] = unlock_state.s2_64; live_saved[3] = unlock_state.s3_64;
        live_saved[4] = unlock_state.s4_64; live_saved[5] = unlock_state.s5_64;
        live_saved[6] = unlock_state.live_gpr[22];
        live_saved[7] = unlock_state.live_gpr[23];
        video_de17c_error_break(0x800DE3C4u, frame, unlock_result,
                                error_args, live_saved,
                                unlock_state.live_gpr[30],
                                unlock_state.live_gpr[28]);
    }
    live_saved[7] = unlock_state.live_gpr[23];

    gdl_guest_frame_release();
    video_de17c_restore_entry(entry_saved);
    gdl_guest_gpr_out_set(23u, live_saved[7]);
    return video_text_renderer_sign32(0u);
}
