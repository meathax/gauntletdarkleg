#include "glide_utility_state.h"

static uint64_t copy_guest_data(gaddr callee, gaddr dest, gaddr src, uint32_t size)
{
    gdl_guest_regs call = {0};
    call.a[0] = dest;
    call.a[1] = src;
    call.a[2] = size;
    gdl_guest_call(callee, &call);
    return call.v0_64;
}

/* 0x80104788 */
uint64_t GlideCopyVersion(gaddr output)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x18);
    GVAR(gaddr, frame + 0x18) = output;
    uint64_t result = copy_guest_data(0x8011BE04u, output, 0x801501D7u, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x801047C8 */
uint64_t GlideCopyState(gaddr output)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    GVAR(gaddr, frame + 0x20) = output;
    gaddr context = GVAR(gaddr, 0x8025821Cu);
    GVAR(gaddr, frame + 0x10) = context;
    GVAR(gaddr, frame + 0x14) = GVAR(gaddr, context + 4);
    uint64_t result = copy_guest_data(0x800CD7F4u, GVAR(gaddr, frame + 0x20),
                                      GVAR(gaddr, frame + 0x10) + 0x24c, 0x108);
    gdl_guest_frame_release();
    return result;
}

/* 0x801049A8. The counter at +8 survives this reset. */
void GlideResetStatistics(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gdl_guest_frame(8);
    GVAR(uint32_t, 0x8025828Cu) = 0;
    GVAR(uint32_t, 0x80258290u) = 0;
    for (unsigned i = 0; i < 7; ++i)
        GVAR(uint32_t, 0x80258298u + 4*i) = 0;
    gdl_guest_frame_release();
}

/* 0x80104A10. Outputs may alias the counters or the caller's argument homes. */
uint64_t GlideReadTriangleStatistics(gaddr processed, gaddr drawn)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(8);
    GVAR(gaddr, frame + 8) = processed;
    GVAR(gaddr, frame + 12) = drawn;
    GVAR(uint32_t, processed) = GVAR(uint32_t, 0x8025829Cu);
    drawn = GVAR(gaddr, frame + 12);
    GVAR(uint32_t, drawn) = GVAR(uint32_t, 0x802582A0u);
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)(int32_t)drawn;
}
