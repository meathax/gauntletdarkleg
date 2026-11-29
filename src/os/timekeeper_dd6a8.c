#include <stdint.h>
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define TK_DD6A8_STATE 0x80210068u
#define TK_DD6A8_CALLBACK 0x8021D2C8u

typedef struct tk_dd6a8_args { uint64_t a[4]; } tk_dd6a8_args;

static uint64_t tk_dd6a8_sx32(uint32_t x) { return (uint64_t)(int64_t)(int32_t)x; }
static uint64_t tk_dd6a8_call(gaddr target, gaddr retpc, gaddr frame, uint64_t r2,
                              uint64_t *s0, uint64_t *s1, tk_dd6a8_args *args)
{
    gdl_guest_regs regs = {0};
    for (unsigned i = 0; i < 4u; ++i) regs.a64[i] = args->a[i];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = *s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = *s1;
    gdl_guest_call_at(target, &regs, r2, retpc, frame);
    for (unsigned i = 0; i < 4u; ++i) args->a[i] = regs.a64[i];
    *s0 = regs.s0_64;
    *s1 = regs.s1_64;
    return regs.v0_64;
}

/* 0x800DD6A8: periodic watchdog/timer state step. */
void timekeeper_800dd6a8(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    uint64_t s0 = entry_s0;
    uint64_t s1 = tk_dd6a8_sx32(TK_DD6A8_STATE);
    tk_dd6a8_args args = {{
        gdl_guest_gpr_read64(4u), gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    }};
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_ra;

    uint32_t count = GVAR(uint32_t, TK_DD6A8_STATE + 8u) + 1u;
    GVAR(uint32_t, TK_DD6A8_STATE + 4u) = GVAR(uint32_t, TK_DD6A8_STATE + 4u) + 1u;
    GVAR(uint32_t, TK_DD6A8_STATE + 8u) = count;
    const int32_t previous_max = (int32_t)GVAR(uint32_t, TK_DD6A8_STATE + 0x48u);
    if (previous_max < (int32_t)count)
        GVAR(uint32_t, TK_DD6A8_STATE + 0x48u) = count;

    int32_t active = (int32_t)GVAR(uint32_t, TK_DD6A8_STATE + 0x30u);
    if (active == 0 && (int32_t)count >= 17) {
        if ((int32_t)count < 48) {
            goto done;
        }
        active = 1;
        GVAR(uint32_t, TK_DD6A8_STATE + 0x30u) = 1u;
        args.a[0] = 0x32u;
        args.a[1] = 0u;
        (void)tk_dd6a8_call(0x800F7AACu, 0x800DD734u, frame, 1u,
                            &s0, &s1, &args);
        uint8_t port = 0u;
        port = gdl_hw_read8(0xA4201000u);
        (void)gdl_hw_write8(0xA4201000u, (uint8_t)(port & 0xDFu));
    }

    uint32_t remaining = GVAR(uint32_t, TK_DD6A8_STATE + 0x28u) - 1u;
    GVAR(uint32_t, TK_DD6A8_STATE + 0x28u) = remaining;
    if ((int32_t)remaining <= 0) {
        (void)tk_dd6a8_call(0x800D11E8u, 0x800DD768u, frame,
                            tk_dd6a8_sx32(remaining), &s0, &s1, &args);
        GVAR(uint32_t, TK_DD6A8_STATE + 0x28u) = GVAR(uint32_t, TK_DD6A8_STATE + 0x2Cu);
        const uint32_t callback = GVAR(uint32_t, TK_DD6A8_CALLBACK);
        if (callback != 0u) {
            (void)tk_dd6a8_call(callback, 0x800DD788u, frame,
                                tk_dd6a8_sx32(callback), &s0, &s1, &args);
        }
    }

    active = (int32_t)GVAR(uint32_t, TK_DD6A8_STATE + 0x30u);
    if (active > 0) {
        args.a[0] = 0u;
        const uint64_t base = tk_dd6a8_call(0x800F7830u, 0x800DD79Cu, frame,
                                           tk_dd6a8_sx32((uint32_t)active),
                                           &s0, &s1, &args);
        const gaddr sample_addr = (gaddr)((uint32_t)base + 0x204u);
        uint32_t before, after;
        do {
            before = GVAR(uint32_t, sample_addr) & 0x7FFu;
            after = GVAR(uint32_t, sample_addr) & 0x7FFu;
        } while (before != after);
        s0 = before;
        count = GVAR(uint32_t, TK_DD6A8_STATE + 8u);
        if ((int32_t)count >= 5) {
            const uint64_t high = tk_dd6a8_sx32(GVAR(uint32_t, TK_DD6A8_STATE + 0x44u));
            const uint64_t low = tk_dd6a8_sx32(GVAR(uint32_t, TK_DD6A8_STATE));
            if (high < s0 || s0 < low) {
                args.a[0] = 0u;
                (void)tk_dd6a8_call(0x800DD3C4u, 0x800DD7F0u, frame, 1u,
                                    &s0, &s1, &args);
            }
        }
        GVAR(uint32_t, TK_DD6A8_STATE) = (uint32_t)s0;
    }

done:
    gdl_guest_gpr_out_set(16u, tk_dd6a8_sx32(GVAR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(17u, tk_dd6a8_sx32(GVAR(uint32_t, frame + 0x14u)));
    gdl_guest_gpr_out_set(31u, tk_dd6a8_sx32(GVAR(uint32_t, frame + 0x18u)));
    gdl_guest_frame_release();
}
