#include <stdint.h>

#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define TIMEKEEPER_DD03C_COUNTER UINT32_C(0x8021D294)
#define TIMEKEEPER_DD03C_TABLE UINT32_C(0x8021D2CC)
#define TIMEKEEPER_DD03C_WIDTH UINT32_C(0x8021D31C)
#define TIMEKEEPER_DD03C_S0_BASE UINT32_C(0x80220000)

extern uint64_t timekeeper_800dd944_state(gdl_guest_regs *regs,
                                          uint64_t entry_r2,
                                          uint64_t saved_s0,
                                          uint64_t saved_s1,
                                          uint64_t saved_s2,
                                          uint64_t entry_ra);

static uint64_t timekeeper_dd03c_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t timekeeper_dd03c_call(gaddr target, gaddr return_pc,
                                      uint64_t entry_r2, gaddr frame,
                                      gdl_guest_regs *regs)
{
    gdl_guest_call_at(target, regs, entry_r2, return_pc, frame);
    return regs->v0_64;
}

static int timekeeper_dd03c_waiting(uint32_t counter, uint32_t baseline)
{
    return (uint32_t)(counter - baseline) < 0xB4u;
}

/* 0x800DD03C: draw the defaults screen, wait for 180 produced frame ticks,
 * then draw the selected timing label. The wait shares DD944's exact callback
 * bridge so callback mutations remain live across every poll. */
uint64_t timekeeper_800dd03c(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)entry_s1;
    GVAR(uint32_t, frame + 0x18u) = (uint32_t)entry_ra;

    gdl_guest_regs regs = {0};
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    for (unsigned i = 0u; i < 4u; ++i)
        regs.a64[i] = gdl_guest_gpr_read64(4u + i);
    regs.use_s0_64 = 1u;
    regs.s0_64 = entry_s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = entry_s1;
    regs.use_s2_64 = 1u;
    regs.s2_64 = entry_s2;

    uint32_t width = GVAR(uint32_t, TIMEKEEPER_DD03C_WIDTH);
    uint32_t rounded = (uint32_t)(width + (width >> 31));
    const uint64_t width_half = timekeeper_dd03c_sx32(
        (uint32_t)((int32_t)rounded >> 1));
    const uint64_t width_r2 = (uint64_t)(width >> 31);
    regs.a64[0] = UINT64_MAX;
    regs.a64[1] = timekeeper_dd03c_sx32((uint32_t)width_half - 1u);
    regs.a64[2] = timekeeper_dd03c_sx32(0x8014BB2Cu);
    regs.a64[3] = 0x9000u;
    (void)timekeeper_dd03c_call(0x800DF8A8u, 0x800DD078u,
                                width_r2, frame, &regs);

    regs.s0_64 = timekeeper_dd03c_sx32(TIMEKEEPER_DD03C_S0_BASE);
    const uint32_t row = GVAR(gaddr, TIMEKEEPER_DD03C_TABLE);
    const uint32_t first_record = GVAR(uint32_t, (gaddr)row + 4u);
    regs.a64[0] = timekeeper_dd03c_sx32(first_record);
    if (first_record != 0u) {
        const uint64_t row_r2 = timekeeper_dd03c_sx32(row);
        const uint64_t marked = timekeeper_dd03c_call(
            0x800E5D30u, 0x800DD094u, row_r2, frame, &regs);
        regs.a64[0] = 0x1Eu;
        regs.a64[1] = marked;
        (void)timekeeper_dd03c_call(0x800CB050u, 0x800DD0A0u,
                                    marked, frame, &regs);
    }

    const uint32_t second_record = GVAR(uint32_t, (gaddr)row + 8u);
    regs.a64[0] = second_record != 0u
        ? timekeeper_dd03c_sx32(0x8013EA70u) : 0u;
    const uint64_t second_r2 = timekeeper_dd03c_sx32(0x80140000u);
    const uint64_t second_marked = timekeeper_dd03c_call(
        0x800E5D30u, 0x800DD0BCu, second_r2, frame, &regs);
    regs.a64[0] = 0x1Cu;
    regs.a64[1] = second_marked;
    (void)timekeeper_dd03c_call(0x800CB050u, 0x800DD0C8u,
                                second_marked, frame, &regs);

    regs.a64[0] = timekeeper_dd03c_sx32(0x8013ED58u);
    uint64_t r2 = regs.v0_64;
    const uint64_t marked_one = timekeeper_dd03c_call(
        0x800E5D30u, 0x800DD0D4u, r2, frame, &regs);
    regs.a64[0] = 0x1Du;
    regs.a64[1] = marked_one;
    (void)timekeeper_dd03c_call(0x800CB050u, 0x800DD0E0u,
                                marked_one, frame, &regs);

    regs.a64[0] = timekeeper_dd03c_sx32(0x8014B734u);
    r2 = regs.v0_64;
    const uint64_t marked_two = timekeeper_dd03c_call(
        0x800E5D30u, 0x800DD0ECu, r2, frame, &regs);
    regs.a64[0] = 0x26u;
    regs.a64[1] = marked_two;
    (void)timekeeper_dd03c_call(0x800CB050u, 0x800DD0F8u,
                                marked_two, frame, &regs);

    regs.a64[0] = 0x4Au;
    regs.a64[1] = 0x7F7Fu;
    (void)timekeeper_dd03c_call(0x800CB050u, 0x800DD104u,
                                regs.v0_64, frame, &regs);

    regs.a64[1] = timekeeper_dd03c_sx32(
        GVAR(uint32_t, (gaddr)0x80140000u - 0x1594u));
    regs.a64[0] = 6u;
    (void)timekeeper_dd03c_call(0x800CB050u, 0x800DD114u,
                                timekeeper_dd03c_sx32(0x80140000u),
                                frame, &regs);

    const uint32_t baseline = GVAR(uint32_t, TIMEKEEPER_DD03C_COUNTER);
    regs.s0_64 = timekeeper_dd03c_sx32(baseline);
    regs.s1_64 = timekeeper_dd03c_sx32(TIMEKEEPER_DD03C_S0_BASE);
    uint32_t counter = GVAR(uint32_t, TIMEKEEPER_DD03C_COUNTER);
    int polled = 0;
    while (timekeeper_dd03c_waiting(counter, baseline)) {
        regs.a64[0] = 0u;
        const uint64_t saved_s0 = regs.s0_64;
        const uint64_t saved_s1 = regs.s1_64;
        const uint64_t saved_s2 = regs.s2_64;
        const uint64_t wait_result = timekeeper_800dd944_state(
            &regs, 1u, saved_s0, saved_s1, saved_s2,
            timekeeper_dd03c_sx32(0x800DD138u));
        regs.v0_64 = wait_result;
        regs.v0 = (uint32_t)wait_result;
        regs.s0_64 = timekeeper_dd03c_sx32((uint32_t)saved_s0);
        regs.s1_64 = timekeeper_dd03c_sx32((uint32_t)saved_s1);
        regs.s2_64 = timekeeper_dd03c_sx32((uint32_t)saved_s2);
        polled = 1;
        counter = GVAR(uint32_t, TIMEKEEPER_DD03C_COUNTER);
    }

    width = GVAR(uint32_t, TIMEKEEPER_DD03C_WIDTH);
    const uint32_t final_rounded = (uint32_t)(width + (width >> 31));
    const uint64_t final_half = timekeeper_dd03c_sx32(
        (uint32_t)((int32_t)final_rounded >> 1));
    const uint64_t final_r2 = (uint64_t)(width >> 31);
    regs.a64[0] = UINT64_MAX;
    regs.a64[1] = timekeeper_dd03c_sx32((uint32_t)final_half - 1u);
    regs.a64[2] = timekeeper_dd03c_sx32(0x8014BB2Cu);
    regs.a64[3] = 0x9000u;
    const uint64_t result = timekeeper_dd03c_call(
        0x800DF4FCu, 0x800DD178u, final_r2, frame, &regs);

    for (unsigned i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, regs.a64[i]);
    gdl_guest_gpr_out_set(16u, timekeeper_dd03c_sx32((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, timekeeper_dd03c_sx32((uint32_t)entry_s1));
    if (polled)
        gdl_guest_gpr_out_set(18u, timekeeper_dd03c_sx32((uint32_t)entry_s2));
    gdl_guest_gpr_out_set(31u, timekeeper_dd03c_sx32((uint32_t)entry_ra));
    gdl_guest_frame_release();
    return result;
}
