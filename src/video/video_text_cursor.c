#include "video_text_cursor.h"
#include "gdl_guest.h"

static uint64_t video_text_cursor_sign32(uint32_t word)
{
    return (uint64_t)(int64_t)(int32_t)word;
}

static uint64_t video_text_cursor_call_state(gaddr function,
                                             gdl_guest_regs *regs)
{
    for (uint32_t i = 0u; i < 4u; ++i) {
        const uint32_t word = (uint32_t)regs->a[i];
        regs->a[i] = word;
        regs->a64[i] = video_text_cursor_sign32(word);
    }
    regs->a64_mask = 0x0Fu;
    gdl_guest_call(function, regs);
    return regs->v0_64;
}

/* 0x800DF4D4: draw the caller's text and attributes at the active cursor.
 * The raw wrapper has a 0x18-byte frame, passes a0/a1 as child a2/a3, supplies
 * a0=0 and the sign-extended ADDIU -1 in child a1, then returns raw child r2. */
uint64_t video_800df4d4(uint32_t text, uint32_t attributes)
{
    (void)gdl_guest_frame(0x18u);
    gdl_guest_regs regs = { { 0u, 0xFFFFFFFFu, text, attributes } };
    const uint64_t result = video_text_cursor_call_state(0x800DF8A8u, &regs);
    gdl_guest_frame_release();
    return result;
}
