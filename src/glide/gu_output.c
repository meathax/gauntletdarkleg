#include "glide_api.h"
#include "gdl_guest.h"

/* 0x80105364 stores the child word through its saved output pointer, then returns 1. */
uint64_t FUN_80105364(uint64_t output_pointer, uint64_t a1, uint64_t a2, uint64_t a3)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)output_pointer;

    /* Preserve the raw incoming registers; this bridge executes the original helper body. */
    glide_saved saved; /* s1-s7: saved only by children on some of their paths (s0 and fp: word-restored) */
    glide_saved_begin(&saved, 0x00FE0000u);
    gdl_guest_regs first = {0};
    first.a[0] = (uint32_t)output_pointer;
    first.a[1] = (uint32_t)a1;
    first.a[2] = (uint32_t)a2;
    first.a[3] = (uint32_t)a3;
    first.a64[0] = output_pointer;
    first.a64[1] = a1;
    first.a64[2] = a2;
    first.a64[3] = a3;
    first.a64_mask = 0x0Fu;
    glide_saved_call(&saved, 0x8010665Cu, &first);

    /* 0x8010da28 builds its own nested-call arguments and consumes no incoming a0-a3. */
    gdl_guest_regs second = {0};
    glide_saved_call(&saved, 0x8010DA28u, &second);

    /* Raw LW reloads the pointer after the helper call, and SW stores only v0's low word. */
    gaddr output_word = GVAR(uint32_t, frame + 0x18u);
    GVAR(uint32_t, output_word) = second.v0;
    gdl_guest_frame_release();
    glide_saved_end(&saved);
    return UINT64_C(1);
}
