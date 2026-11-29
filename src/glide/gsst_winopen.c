#include <stdint.h>
#include "glide/glide_api.h"
#include "input/ioasic_priv.h"

static uint64_t winopen_sign32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t winopen_call(gaddr fn, const uint64_t a[4],
                             const uint32_t *stack, uint32_t stack_words)
{
    gdl_guest_regs r = { { 0u, 0u, 0u, 0u } };
    r.a64_mask = 0x0Fu;
    for (uint32_t i = 0u; i < 4u; ++i) {
        r.a64[i] = a[i];
        r.a[i] = (uint32_t)a[i];
    }
    for (uint32_t i = 0u; i < stack_words; ++i)
        r.stack[i] = stack[i];
    r.stack_words = stack_words;
    gdl_guest_call(fn, &r);
    return r.v0_64;
}

static uint64_t winopen_call32(gaddr fn, uint32_t a0, uint32_t a1,
                               uint32_t a2, uint32_t a3)
{
    const uint64_t a[4] = {
        winopen_sign32(a0), winopen_sign32(a1),
        winopen_sign32(a2), winopen_sign32(a3)
    };
    return winopen_call(fn, a, 0, 0u);
}

/* 0x800DDEB4: window setup caller.  Child routines remain explicit guest-call
 * boundaries so their O32 stack inputs and full r2 results stay observable. */
uint64_t GlideOpenWindow(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    (void)gdl_guest_frame(0x48u);
    (void)winopen_call32(0x800DDE7Cu, 0u, 0u, 0u, 0u);
    (void)winopen_call32(0x80104938u, 0u, 0u, 0u, 0u);

    uint64_t initialized = winopen_call32(0x801053B4u, 0x8020FFD0u, 0u, 0u, 0u);
    if (initialized == 0u)
        (void)winopen_call32(0x800DD9E0u, 0x8014BC98u, 1u, 0u, 0u);

    /* Raw 800DDF20 calls the mode routine before reading the hardware selector. */
    (void)winopen_call32(0x80105510u, 0u, 0u, 0u, 0u);
    const uint16_t selector = (uint16_t)(gdl_hw_read16(0xA4A00008u) & 0xC000u);
    uint32_t width = 0x280u;
    uint32_t height = 0x1E0u;
    uint32_t dimensions_text = 0u;
    if (selector == 0x4000u) {
        width = 0x200u;
        height = 0x180u;
        dimensions_text = 0x8014BC10u;
    } else if (selector == 0xC000u) {
        width = 0x200u;
        height = 0x100u;
        dimensions_text = 0x8014BBCCu;
    }

    GVAR(uint32_t, 0x8021D318u) = width;
    GVAR(uint32_t, 0x8021D30Cu) = height;
    if (dimensions_text != 0u || selector == 0u) {
        const uint64_t args[4] = {
            winopen_sign32(0u), winopen_sign32(dimensions_text), 0u, 0u
        };
        (void)winopen_call(0x80105684u, args, 0, 0u);
    }

    int32_t rounded = (int32_t)GVAR(uint32_t, 0x8021D318u);
    if (rounded < 0)
        rounded += 7;
    GVAR(uint32_t, 0x8021D324u) = (uint32_t)(rounded >> 3);

    rounded = (int32_t)GVAR(uint32_t, 0x8021D30Cu);
    if (rounded < 0)
        rounded += 7;
    GVAR(uint32_t, 0x8021D31Cu) = (uint32_t)(rounded >> 3);

    const uint64_t q1 = winopen_call32(0x800DD18Cu, 0x8014BCBCu, 7u, 0u, 0u);
    const uint64_t q2 = winopen_call32(0x800DD18Cu, 0x8014BCCCu, 0u, 0u, 0u);
    const uint64_t q3 = winopen_call32(0x800DD18Cu, 0x8014BCE0u, 0u, 0u, 0u);
    const uint64_t q4 = winopen_call32(0x800DD18Cu, 0x8014BCF4u, 1u, 0u, 0u);
    const uint64_t q5 = winopen_call32(0x800DD18Cu, 0x8014BD00u, 2u, 0u, 0u);
    const uint64_t q6 = winopen_call32(0x800DD18Cu, 0x8014BD14u, 1u, 0u, 0u);

    const uint64_t open_args[4] = { 0u, q1, q2, q3 };
    const uint32_t open_stack[3] = {
        (uint32_t)q4, (uint32_t)q5, (uint32_t)q6
    };
    const uint64_t opened = winopen_call(0x8010173Cu, open_args, open_stack, 3u);
    if (opened == 0u)
        (void)winopen_call32(0x800DD9E0u, 0x8014BD28u, 1u, 0u, 0u);

    (void)winopen_call32(0x80105510u, 0u, 0u, 0u, 0u);
    (void)winopen_call32(0x80106D94u, 2u, 0u, 0u, 0u);
    const uint64_t result = winopen_call32(0x80104F54u, 0u, 0u, 0u, 0u);
    gdl_guest_frame_release();
    return result;
}
