#include "video_text_width.h"
#include "gdl_guest.h"

#define VIDEO_GLYPH_MAP 0x8014BFA8u
#define VIDEO_GLYPH_WIDTHS 0x8014BEC0u
#define VIDEO_TEXT_STYLE 0x80212A54u

static uint64_t video_text_width_sign32(uint32_t word)
{
    return (uint64_t)(int64_t)(int32_t)word;
}

static uint64_t video_text_width_strlen(uint32_t text)
{
    gdl_guest_regs regs = { { text, 0u, 0u, 0u } };
    regs.a64[0] = video_text_width_sign32(text);
    regs.a64_mask = 1u;
    gdl_guest_call(0x8011C110u, &regs);
    return video_text_width_sign32((uint32_t)regs.v0_64);
}

/* 0x800DF5C8: attributes select byte-count or custom glyph-width mode. The
 * custom path reads the original signed-character and width tables in guest
 * space, then returns the raw word-width result sign-extended into r2. */
uint64_t video_800df5c8(uint32_t text, uint32_t attributes)
{
    (void)gdl_guest_frame(0x18u);
    uint32_t mode = attributes & 3u;
    uint64_t result;

    if (mode == 0u)
        mode |= GVAR(uint32_t, VIDEO_TEXT_STYLE);
    mode &= 3u;

    if (mode != 3u) {
        result = video_text_width_strlen(text);
    } else {
        uint32_t width = 0u;
        uint32_t cursor = text;

        for (;;) {
            const int32_t character =
                (int32_t)(int8_t)GVAR(uint8_t, cursor);
            if (character == 0)
                break;
            cursor += 1u;

            /* ADDU uses the sign-extended LB value and wraps as a 32-bit
             * guest address, so high-bit text bytes may index before the
             * nominal map base. */
            const uint32_t map_address =
                VIDEO_GLYPH_MAP + (uint32_t)character;
            const int32_t glyph =
                (int32_t)(int8_t)GVAR(uint8_t, map_address);
            if (glyph < 0) {
                width += 1u;
            } else {
                const uint32_t width_address =
                    VIDEO_GLYPH_WIDTHS + (uint32_t)glyph * 4u + 2u;
                const uint8_t metric = GVAR(uint8_t, width_address);
                if (metric == 0u)
                    width += 1u;
                else
                    width += 2u;
            }
        }
        result = video_text_width_sign32(width);
    }

    gdl_guest_frame_release();
    return result;
}
