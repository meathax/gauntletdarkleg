#include "glide_debug_assert.h"

static void print_field(gaddr format, uint64_t value)
{
    gdl_guest_regs args = {0};
    args.a[0] = format;
    args.a64_mask = 2;
    args.a64[1] = value;
    gdl_guest_call(0x801067B8u, &args);
}

/* 0x80106BA4. Keep the entry register bank while reloading the FIFO read bank
   from the context after logging, as the guest does. */
uint64_t GlideDebugAssertion(uint64_t expression, uint64_t file, uint64_t line)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x50);
    gaddr gc = GVAR(gaddr, 0x8025821cu);
    gaddr registers = GVAR(gaddr, gc + 4);
    uint64_t result = (uint64_t)(int64_t)GVAR(int32_t, 0x80214b54u);
    if (result == 0) {
        GVAR(uint32_t, 0x80214b54u) = 1;
        gdl_call_i4(0x8010cdb8u, GVAR(gaddr, gc), 0, 0, 0);
        print_field(0x801509ccu, 0);
        print_field(0x801509e0u, expression);
        print_field(0x801509f4u, file);
        print_field(0x80150a08u, line);
        print_field(0x80150a1cu, 0);
        gdl_guest_regs values = {0};
        values.a[0] = 0x80150a2cu;
        values.a[1] = GVAR(uint32_t, gc + 0x374);
        values.a[2] = GVAR(uint32_t, gc + 0x360);
        values.a[3] = GVAR(uint32_t, gc + 0x364);
        values.stack[0] = GVAR(uint32_t, gc + 0x36c);
        values.stack[1] = GVAR(uint32_t, gc + 0x37c);
        values.stack[2] = GVAR(uint32_t, gc + 0x380);
        values.stack[3] = GVAR(uint32_t, gc + 0x384);
        gaddr read_bank = GVAR(gaddr, gc + 4);
        values.stack[4] = GVAR(uint32_t, gc + 0x360) +
                          (GVAR(uint32_t, read_bank + 0x1e8) - GVAR(uint32_t, gc + 0x368));
        values.stack[5] = GVAR(uint32_t, gc + 0x378);
        values.stack[6] = GVAR(uint32_t, registers + 0x1f4);
        values.stack[7] = GVAR(uint32_t, registers + 0x1f8);
        values.stack[8] = GVAR(uint32_t, registers + 0x1e0);
        values.stack[9] = GVAR(uint32_t, registers);
        values.stack_words = 10;
        gdl_guest_call(0x801067B8u, &values);
        print_field(0x80150ac0u, 0);
        gdl_guest_regs terminate = {0};
        terminate.a[0] = UINT32_MAX;
        gdl_guest_call(0x800da108u, &terminate);
        result = terminate.v0_64;
    }
    gdl_guest_frame_release();
    return result;
}
