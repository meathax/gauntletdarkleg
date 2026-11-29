#include <stdint.h>

#include "gdl_guest.h"

#define TK_DB140_STACK_WATERMARK 0x8021D2BCu
#define TK_DB140_SAVED_GLOBAL    0x8021D2B4u
#define TK_DB140_GLOBAL_SOURCE   0x8021D2A0u
#define TK_DB140_TICK_COUNT      0x8021D2E4u
#define TK_DB140_GLOBAL_CALLBACK 0x8000001Cu
#define TK_DB140_TIMER_SOURCE   0x80000020u
#define TK_DB140_STACK_SOURCE   0x80000024u

typedef struct timekeeper_db140_live_args {
    uint64_t a0;
    uint64_t a1;
    uint64_t a2;
    uint64_t a3;
} timekeeper_db140_live_args;

static uint64_t timekeeper_db140_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t timekeeper_db140_call(
    gaddr target, gaddr return_pc, gaddr frame, uint64_t entry_r2,
    uint64_t s0, uint64_t s1, timekeeper_db140_live_args *args)
{
    gdl_guest_regs regs = {0};
    regs.a64[0] = args->a0;
    regs.a64[1] = args->a1;
    regs.a64[2] = args->a2;
    regs.a64[3] = args->a3;
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = s1;
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    args->a0 = regs.a64[0];
    args->a1 = regs.a64[1];
    args->a2 = regs.a64[2];
    args->a3 = regs.a64[3];
    return regs.v0_64;
}

/* 0x800DB140, raw extent [0x800DB140,0x800DB2A4). */
uint64_t timekeeper_800db140(uint64_t object)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint64_t s0 = timekeeper_db140_sx32((uint32_t)object);
    const uint64_t s1 = timekeeper_db140_sx32(GVAR(uint32_t, TK_DB140_SAVED_GLOBAL));

    GVAR(uint32_t, frame + 0x10u) = GVAR(uint32_t, TK_DB140_TIMER_SOURCE);
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)entry_ra;
    GVAR(uint32_t, TK_DB140_SAVED_GLOBAL) = GVAR(uint32_t, TK_DB140_GLOBAL_SOURCE);

    const uint64_t stack_value = timekeeper_db140_sx32(GVAR(uint32_t, TK_DB140_STACK_SOURCE));
    const uint64_t stack_probe = timekeeper_db140_sx32(frame + 0x10u);
    const uint64_t low_water = timekeeper_db140_sx32((uint32_t)((uint32_t)stack_value - 0x00100000u));
    if (low_water < stack_probe) {
        const uint64_t previous = timekeeper_db140_sx32(GVAR(uint32_t, TK_DB140_STACK_WATERMARK));
        const uint64_t available = timekeeper_db140_sx32((uint32_t)((uint32_t)stack_value - (uint32_t)previous));
        if (stack_probe < available)
            GVAR(uint32_t, TK_DB140_STACK_WATERMARK) = (uint32_t)((uint32_t)stack_value - (uint32_t)stack_probe);
    }

    timekeeper_db140_live_args args = {
        timekeeper_db140_sx32(0x80000000u),
        timekeeper_db140_sx32(0x80220000u),
        gdl_guest_gpr_read64(6u),
        gdl_guest_gpr_read64(7u)
    };
    const uint32_t mode = GVAR(uint32_t, (gaddr)s0 + 0x100u) & 4u;
    uint64_t r2 = 0u;
    if (mode != 0u) {
        GVAR(uint32_t, (gaddr)s0 + 0x120u) = 0x38u;
        const uint32_t owner = GVAR(uint32_t, TK_DB140_GLOBAL_CALLBACK);
        const gaddr callback = owner == 0u ? 0u : GVAR(uint32_t, owner + 0x18u);
        if (callback != 0u) {
            args.a0 = s0;
            r2 = timekeeper_db140_call(callback, 0x800DB1E4u, frame,
                                       timekeeper_db140_sx32(callback), s0, s1, &args);
        }
        args.a0 = s0;
        r2 = timekeeper_db140_call(0x800DB07Cu, 0x800DB1ECu, frame,
                                   r2, s0, s1, &args);
        r2 = timekeeper_db140_call(0x8001169Cu, 0x800DB1F4u, frame,
                                   r2, s0, s1, &args);
    }

    GVAR(uint32_t, TK_DB140_TICK_COUNT) = GVAR(uint32_t, TK_DB140_TICK_COUNT) + 1u;
    /* LUI v0,0x8022 at 0x800DB1F4 is still live at the timer JAL. */
    r2 = timekeeper_db140_sx32(0x80220000u);
    r2 = timekeeper_db140_call(0x800110C4u, 0x800DB20Cu, frame,
                               r2, s0, s1, &args);
    const uint32_t index = ((uint32_t)r2 >> 2) & 0x1Fu;
    args.a0 = index;

    if (index == 0u) {
        r2 = 0u;
        args.a0 = s0;
        r2 = timekeeper_db140_call(0x800DAD5Cu, 0x800DB284u, frame,
                                   r2, s0, s1, &args);
    } else {
        const gaddr slot = (gaddr)(GVAR(uint32_t, frame + 0x10u) + 0x2Cu + index * 4u);
        gaddr callback = GVAR(uint32_t, slot);
        if (callback != 0u) {
            args.a0 = s0;
            r2 = timekeeper_db140_call(callback, 0x800DB238u, frame,
                                       timekeeper_db140_sx32(callback), s0, s1, &args);
        } else {
            r2 = timekeeper_db140_sx32(index - 6u);
            if ((uint32_t)r2 < 2u) {
                const uint32_t owner = GVAR(uint32_t, TK_DB140_GLOBAL_CALLBACK);
                callback = owner == 0u ? 0u : GVAR(uint32_t, owner + 0x18u);
                r2 = timekeeper_db140_sx32(callback);
                if (callback != 0u) {
                    args.a0 = s0;
                    r2 = timekeeper_db140_call(callback, 0x800DB238u, frame,
                                               r2, s0, s1, &args);
                }
            } else {
                /* The raw BEQZ delay slot executes LUI v0,0x8000 either way. */
                r2 = timekeeper_db140_sx32(0x80000000u);
            }
            if (callback == 0u) {
                args.a0 = s0;
                r2 = timekeeper_db140_call(0x800DB07Cu, 0x800DB26Cu, frame,
                                           r2, s0, s1, &args);
                r2 = timekeeper_db140_call(0x8001169Cu, 0x800DB274u, frame,
                                           r2, s0, s1, &args);
            }
        }
    }

    GVAR(uint32_t, TK_DB140_SAVED_GLOBAL) = (uint32_t)s1;
    gdl_guest_gpr_out_set(16u, timekeeper_db140_sx32(GVAR(uint32_t, frame + 0x18u)));
    gdl_guest_gpr_out_set(17u, timekeeper_db140_sx32(GVAR(uint32_t, frame + 0x1Cu)));
    gdl_guest_gpr_out_set(31u, timekeeper_db140_sx32(GVAR(uint32_t, frame + 0x20u)));
    gdl_guest_frame_release();
    return s0;
}
