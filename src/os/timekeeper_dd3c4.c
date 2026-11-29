#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define TK_DD3C4_COUNTER       0x8021D2DCu
#define TK_DD3C4_CALLBACK      0x8021D320u
#define TK_DD3C4_INTERRUPT     0x80011F50u
#define TK_DD3C4_STATUS        0x8020FFC4u
#define TK_DD3C4_DEBOUNCE      0x802100D0u
#define TK_DD3C4_DEBOUNCE_OLD  0x802100CCu
#define TK_DD3C4_INPUT_INDEX   0x8020FFC0u
#define TK_DD3C4_INPUT_TABLE   0x8014BB48u
#define TK_DD3C4_PORT8         0xA4800000u
#define TK_DD3C4_PORT16        0xA4A00006u

typedef struct timekeeper_dd3c4_args {
    uint64_t a[4];
} timekeeper_dd3c4_args;

static uint64_t timekeeper_dd3c4_sx32(uint32_t x)
{
    return (uint64_t)(int64_t)(int32_t)x;
}

static uint64_t timekeeper_dd3c4_call(gaddr target, gaddr retpc, gaddr frame,
                                      uint64_t r2, uint64_t *s0, uint64_t *s1,
                                      timekeeper_dd3c4_args *args)
{
    gdl_guest_regs regs = {0};
    for (unsigned i = 0; i < 4u; ++i)
        regs.a64[i] = args->a[i];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = *s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = *s1;
    gdl_guest_call_at(target, &regs, r2, retpc, frame);
    for (unsigned i = 0; i < 4u; ++i)
        args->a[i] = regs.a64[i];
    *s0 = regs.s0_64;
    *s1 = regs.s1_64;
    return regs.v0_64;
}

/* 0x800DD3C4: frame tick, input debounce, and periodic status update. */
void timekeeper_800dd3c4(uint64_t enable)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    uint64_t s0 = enable;
    uint64_t s1 = entry_s1;
    uint64_t r2 = gdl_guest_gpr_read64(2u);
    timekeeper_dd3c4_args args = {{
        gdl_guest_gpr_read64(4u), gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    }};
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x1Cu) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x20u) = (uint32_t)entry_ra;

    s1 = timekeeper_dd3c4_call(0x800DD200u, 0x800DD3DCu, frame, r2,
                                &s0, &s1, &args);
    r2 = s1;
    GVAR(uint32_t, (gaddr)(uint32_t)s1 + 8u) = 0u;
    if (s0 != 0u) {
        args.a[0] = 0u;
        r2 = timekeeper_dd3c4_call(0x800DA274u, 0x800DD3F4u, frame, s1,
                                    &s0, &s1, &args);
        args.a[0] = r2;
        r2 = timekeeper_dd3c4_call(0x800DA274u, 0x800DD3FCu, frame, r2,
                                    &s0, &s1, &args);
        args.a[0] = 0u;
        r2 = timekeeper_dd3c4_call(0x800DA59Cu, 0x800DD404u, frame, r2,
                                    &s0, &s1, &args);
        GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x28u) =
            GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x2Cu);
        r2 = timekeeper_dd3c4_sx32(GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x2Cu));
    }

    r2 = timekeeper_dd3c4_call(0x800CAB08u, 0x800DD414u, frame, r2,
                                &s0, &s1, &args);
    r2 = timekeeper_dd3c4_call(0x800E75A8u, 0x800DD41Cu, frame, r2,
                                &s0, &s1, &args);

    const uint32_t callback_before_status = GVAR(uint32_t, TK_DD3C4_CALLBACK);
    if (callback_before_status != 0x800DD9D0u &&
        GVAR(uint32_t, TK_DD3C4_INTERRUPT) == 0u) {
        args.a[0] = 0u;
        r2 = timekeeper_dd3c4_sx32(0x80220000u);
        s0 = timekeeper_dd3c4_call(0x800E7DD4u, 0x800DD448u, frame, r2,
                                   &s0, &s1, &args);
        args.a[0] = 0u;
        const uint64_t poll = timekeeper_dd3c4_call(
            0x800E7DF4u, 0x800DD454u, frame, s0, &s0, &s1, &args);
        args.a[0] = timekeeper_dd3c4_sx32(0x80210000u);
        r2 = poll & 0x00800000u;
        if (r2 != 0u)
            r2 = 0u;
        else
            r2 = (~s0) & 0x00100000u;
        if ((poll & 0x00800000u) == 0u && r2 != 0u) {
            uint32_t debounce = GVAR(uint32_t, TK_DD3C4_DEBOUNCE);
            if ((int32_t)debounce < 0x1000)
                GVAR(uint32_t, TK_DD3C4_DEBOUNCE) = debounce + 1u;
            GVAR(uint32_t, TK_DD3C4_DEBOUNCE_OLD) = 0u;
        } else {
            uint32_t debounce = GVAR(uint32_t, TK_DD3C4_DEBOUNCE);
            if ((int32_t)debounce < 0x1F) {
                GVAR(uint32_t, TK_DD3C4_DEBOUNCE) = 0u;
            } else {
                uint32_t old = GVAR(uint32_t, TK_DD3C4_DEBOUNCE_OLD) + 1u;
                GVAR(uint32_t, TK_DD3C4_DEBOUNCE_OLD) = old;
                if ((int32_t)old < 0x1F) {
                    /* Raw BNEZ returns with this loop counter in r2. */
                } else {
                    GVAR(uint32_t, TK_DD3C4_INTERRUPT) = 1u;
                    GVAR(uint32_t, TK_DD3C4_COUNTER) = 0x80010000u;
                    r2 = timekeeper_dd3c4_call(0x800DA494u, 0x800DD4F8u,
                                               frame, timekeeper_dd3c4_sx32(0x80010000u),
                                               &s0, &s1, &args);
                }
            }
        }
    }

    const uint32_t callback = GVAR(uint32_t, TK_DD3C4_CALLBACK);
    if (callback != 0u)
        r2 = timekeeper_dd3c4_call((gaddr)callback, 0x800DD518u, frame,
                                   timekeeper_dd3c4_sx32(callback),
                                   &s0, &s1, &args);

    uint32_t tick = GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x10u) + 1u;
    GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x10u) = tick;
    args.a[2] = timekeeper_dd3c4_sx32(TK_DD3C4_PORT8);
    if ((tick & 7u) == 0u) {
        args.a[1] = timekeeper_dd3c4_sx32(0x80210000u);
        const uint8_t sample = gdl_hw_read8(TK_DD3C4_PORT8);
        const uint64_t last = timekeeper_dd3c4_sx32(GVAR(uint32_t, TK_DD3C4_STATUS));
        if ((uint64_t)sample == last || (last == 0u && sample == 0xFFu)) {
            uint32_t index = GVAR(uint32_t, TK_DD3C4_INPUT_INDEX);
            const uint8_t next = GVAR(uint8_t, TK_DD3C4_INPUT_TABLE + index);
            index++;
            if (index >= 8u)
                index = 0u;
            GVAR(uint32_t, TK_DD3C4_INPUT_INDEX) = index;
            GVAR(uint32_t, TK_DD3C4_STATUS) = next;
            (void)gdl_hw_write8(TK_DD3C4_PORT8, next);
        }
    }

    if ((tick & 0xFu) == 0u) {
        args.a[0] = 0x7F00u;
        r2 = 0u;
        const uint64_t old_status = timekeeper_dd3c4_call(
            0x800111C8u, 0x800DD5A8u, frame, r2, &s0, &s1, &args);
        args.a[0] = old_status;
        uint16_t control = gdl_hw_read16(TK_DD3C4_PORT16);
        control = (tick & 0x10u) != 0u ?
            (uint16_t)(control | 0x4000u) : (uint16_t)(control & 0xBFFFu);
        (void)gdl_hw_write16(TK_DD3C4_PORT16, control);
        r2 = timekeeper_dd3c4_call(0x800111C8u, 0x800DD5E8u, frame,
                                    control, &s0, &s1, &args);
    }

    const uint32_t elapsed = GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x10u) -
                             GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x14u);
    const int32_t interval = (int32_t)GVAR(uint32_t, (gaddr)(uint32_t)s1 + 0x18u);
    if (interval <= 0) {
        r2 = timekeeper_dd3c4_sx32((uint32_t)interval);
        (void)timekeeper_dd3c4_call(0x800DD2B8u, 0x800DD618u, frame, r2,
                                    &s0, &s1, &args);
    } else if (elapsed >= (uint32_t)interval) {
        args.a[0] = timekeeper_dd3c4_sx32((uint32_t)interval);
        r2 = 0u;
        (void)timekeeper_dd3c4_call(0x800DD2B8u, 0x800DD618u, frame, r2,
                                    &s0, &s1, &args);
    } else {
        r2 = 1u;
    }

    gdl_guest_gpr_out_set(16u, timekeeper_dd3c4_sx32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, timekeeper_dd3c4_sx32((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(31u, timekeeper_dd3c4_sx32((uint32_t)entry_ra));
    gdl_guest_frame_release();
}
