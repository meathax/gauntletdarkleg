#include "audio/dcs_audio_fifo_test_78b0.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

#define FIFO_TEST_BOOT_CHECK 0x800D39A4u
#define FIFO_TEST_DELAY     0x80010F40u
#define FIFO_TEST_PREP      0x800C96D4u
#define FIFO_TEST_MON_SEND  0x800D4168u
#define FIFO_TEST_INPUT     0x800E7DD4u
#define FIFO_TEST_IDLE      0x800DD944u
#define FIFO_TEST_INIT      0x800D3B08u
#define FIFO_TEST_LOG       0x800DF8A8u
#define FIFO_TEST_FORMAT    0x80114DB8u
#define FIFO_TEST_PRINT     0x800DF4D4u

#define FIFO_TEST_CONFIG 0xA4A00012u
#define FIFO_TEST_DATA   0xA4A01000u

typedef struct fifo_test_call_state {
    uint64_t a[4];
    uint64_t s[4];
    uint64_t r2;
} fifo_test_call_state;

static uint64_t fifo_test_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t fifo_test_call(uint32_t target, fifo_test_call_state *state,
                               uint32_t return_pc, gaddr sp)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned k = 0u; k < 4u; ++k) {
        regs.a[k] = (uint32_t)state->a[k];
        regs.a64[k] = state->a[k];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u;
    regs.s0_64 = state->s[0];
    regs.use_s1_64 = 1u;
    regs.s1_64 = state->s[1];
    regs.use_s2_64 = 1u;
    regs.s2_64 = state->s[2];
    regs.use_s3_64 = 1u;
    regs.s3_64 = state->s[3];

    gdl_guest_call_at(target, &regs, state->r2, return_pc, sp);
    for (unsigned k = 0u; k < 4u; ++k) state->a[k] = regs.a64[k];
    state->s[0] = regs.s0_64;
    state->s[1] = regs.s1_64;
    state->s[2] = regs.s2_64;
    state->s[3] = regs.s3_64;
    state->r2 = regs.v0_64;
    return state->r2;
}

static void fifo_test_save_entry(gaddr sp, const uint64_t saved[10])
{
    GVAR(uint32_t, sp + 0xBCu) = (uint32_t)saved[9]; /* ra */
    GVAR(uint32_t, sp + 0xB8u) = (uint32_t)saved[8]; /* s8 */
    GVAR(uint32_t, sp + 0xB4u) = (uint32_t)saved[7]; /* s7 */
    GVAR(uint32_t, sp + 0xB0u) = (uint32_t)saved[6]; /* s6 */
    GVAR(uint32_t, sp + 0xACu) = (uint32_t)saved[5]; /* s5 */
    GVAR(uint32_t, sp + 0xA8u) = (uint32_t)saved[4]; /* s4 */
    GVAR(uint32_t, sp + 0xA4u) = (uint32_t)saved[3]; /* s3 */
    GVAR(uint32_t, sp + 0xA0u) = (uint32_t)saved[2]; /* s2 */
    GVAR(uint32_t, sp + 0x9Cu) = (uint32_t)saved[1]; /* s1 */
    GVAR(uint32_t, sp + 0x98u) = (uint32_t)saved[0]; /* s0 */
}

static uint64_t fifo_test_lw_restore(gaddr address)
{
    return fifo_test_sx32(GVAR(uint32_t, address));
}

static void fifo_test_restore_entry(gaddr sp)
{
    gdl_guest_gpr_out_set(16u, fifo_test_lw_restore(sp + 0x98u));
    gdl_guest_gpr_out_set(17u, fifo_test_lw_restore(sp + 0x9Cu));
    gdl_guest_gpr_out_set(18u, fifo_test_lw_restore(sp + 0xA0u));
    gdl_guest_gpr_out_set(19u, fifo_test_lw_restore(sp + 0xA4u));
    gdl_guest_gpr_out_set(20u, fifo_test_lw_restore(sp + 0xA8u));
    gdl_guest_gpr_out_set(21u, fifo_test_lw_restore(sp + 0xACu));
    gdl_guest_gpr_out_set(22u, fifo_test_lw_restore(sp + 0xB0u));
    gdl_guest_gpr_out_set(23u, fifo_test_lw_restore(sp + 0xB4u));
    gdl_guest_gpr_out_set(30u, fifo_test_lw_restore(sp + 0xB8u));
    gdl_guest_gpr_out_set(31u, fifo_test_lw_restore(sp + 0xBCu));
}

static uint64_t fifo_test_write_config_pulse(fifo_test_call_state *state,
                                             uint32_t delay_return_pc,
                                             gaddr sp)
{
    uint16_t value = gdl_hw_read16(FIFO_TEST_CONFIG);
    state->r2 = value;
    value = (uint16_t)(value | 0x000Au);
    state->r2 = value;
    gdl_hw_write16(FIFO_TEST_CONFIG, value);

    value = gdl_hw_read16(FIFO_TEST_CONFIG);
    state->r2 = value;
    value = (uint16_t)(value & 0xFFFBu);
    state->r2 = value;
    gdl_hw_write16(FIFO_TEST_CONFIG, value);

    state->a[0] = 1000u;
    (void)fifo_test_call(FIFO_TEST_DELAY, state, delay_return_pc, sp);

    value = gdl_hw_read16(FIFO_TEST_CONFIG);
    state->r2 = value;
    value = (uint16_t)(value | 0x0004u);
    state->r2 = value;
    gdl_hw_write16(FIFO_TEST_CONFIG, value);
    return state->r2;
}

/* 0x800D78B0: test the DCS audio FIFO, retry failures, and exit on either input bit. */
uint64_t StAudioFifoTest(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint64_t saved[10];
    saved[0] = gdl_guest_gpr_read64(16u);
    saved[1] = gdl_guest_gpr_read64(17u);
    saved[2] = gdl_guest_gpr_read64(18u);
    saved[3] = gdl_guest_gpr_read64(19u);
    saved[4] = gdl_guest_gpr_read64(20u);
    saved[5] = gdl_guest_gpr_read64(21u);
    saved[6] = gdl_guest_gpr_read64(22u);
    saved[7] = gdl_guest_gpr_read64(23u);
    saved[8] = gdl_guest_gpr_read64(30u);
    saved[9] = gdl_guest_gpr_read64(31u);

    const gaddr sp = gdl_guest_frame(0xC0u);
    fifo_test_save_entry(sp, saved);

    fifo_test_call_state state = { 0 };
    state.s[0] = saved[0];
    state.s[1] = saved[1];
    state.s[2] = saved[2];
    state.s[3] = saved[3];
    state.r2 = gdl_guest_entry_r2();

    state.a[0] = 5u;
    state.a[1] = 5u;
    state.a[2] = UINT64_C(0xFFFFFFFF8013F4A4);
    state.a[3] = 0x800u;
    (void)fifo_test_call(FIFO_TEST_LOG, &state, 0x800D78FCu, sp);

    state.a[0] = UINT64_MAX;
    (void)fifo_test_call(FIFO_TEST_INPUT, &state, 0x800D7904u, sp);
    uint64_t boot_status = fifo_test_call(FIFO_TEST_BOOT_CHECK, &state,
                                           0x800D790Cu, sp);
    uint64_t result = UINT64_MAX;

    if (boot_status == 0u) {
        uint32_t passed = 0u;
        uint32_t failed = 0u;
        uint32_t sequence = 1u;
        uint32_t expected_sequence = 1u;

        state.s[0] = fifo_test_sx32(FIFO_TEST_CONFIG);
        state.s[1] = fifo_test_sx32(FIFO_TEST_DATA);
        state.s[3] = fifo_test_sx32(FIFO_TEST_CONFIG);
        (void)fifo_test_write_config_pulse(&state, 0x800D795Cu, sp);

        state.a[0] = 0x8800u;
        (void)fifo_test_call(FIFO_TEST_PREP, &state, 0x800D7974u, sp);
        state.s[0] = 0u; /* raw JAL delay slot at 0x800D7970 */

        uint32_t exit_checks = 0u;
        for (;;) {
            for (uint32_t group = 0u; group < 32u; ++group) {
                state.s[0] = fifo_test_sx32(group);
                for (uint32_t slot = 0u; slot < 16u; ++slot)
                    gdl_hw_write16(FIFO_TEST_DATA, (uint16_t)sequence++);
                state.s[0] = fifo_test_sx32(group + 1u);
            }

            uint32_t failures = 0u;
            const gaddr command = sp + 0x90u;
            const gaddr output = sp + 0x10u;
            state.s[2] = 0u;
            state.s[0] = 0u;
            GVAR(uint16_t, command) = 0x00EAu;
            GVAR(uint32_t, sp + 0x2Cu) = 0u;
            for (uint32_t n = 0u; n < 0x200u; ++n) {
                state.a[0] = fifo_test_sx32(command);
                state.a[1] = 1u;
                state.a[2] = fifo_test_sx32(output);
                state.r2 = n == 0u ? 0x00EAu : 1u;
                (void)fifo_test_call(FIFO_TEST_MON_SEND, &state,
                                     0x800D7A2Cu, sp);

                uint32_t status;
                do {
                    gdl_guest_idle();
                    status = GVAR(uint32_t, sp + 0x24u);
                    state.r2 = status;
                } while (status == 0u);
                if (status != 1u) failures++;
                state.r2 = fifo_test_sx32(expected_sequence);
                const uint16_t expected = (uint16_t)expected_sequence++;
                if (GVAR(uint16_t, sp + 0x28u) != expected) failures++;
                state.s[2] = fifo_test_sx32(failures);
                state.s[0] = fifo_test_sx32(n + 1u);
                state.r2 = n + 1u < 0x200u ? 1u : 0u;
            }
            if (failures == 0u) passed++;
            else failed++;

            state.r2 = 0u; /* final SLTI at 0x800D7A64 */
            state.a[0] = 5u;
            state.a[1] = 8u;
            state.a[2] = UINT64_C(0xFFFFFFFF8013F4CC);
            state.a[3] = 0x1C00u;
            (void)fifo_test_call(FIFO_TEST_LOG, &state, 0x800D7A94u, sp);
            state.a[0] = fifo_test_sx32(sp + 0x38u);
            state.a[1] = 0x50u;
            state.a[2] = UINT64_C(0xFFFFFFFF8013F4E0);
            state.a[3] = passed;
            (void)fifo_test_call(FIFO_TEST_FORMAT, &state, 0x800D7AACu, sp);
            state.a[0] = fifo_test_sx32(sp + 0x38u);
            state.a[1] = 0x800u;
            (void)fifo_test_call(FIFO_TEST_PRINT, &state, 0x800D7AB8u, sp);

            state.a[0] = 5u;
            state.a[1] = 9u;
            state.a[2] = UINT64_C(0xFFFFFFFF8013F4E4);
            state.a[3] = 0x1C00u;
            (void)fifo_test_call(FIFO_TEST_LOG, &state, 0x800D7AD0u, sp);
            state.a[0] = fifo_test_sx32(sp + 0x38u);
            state.a[1] = 0x50u;
            state.a[2] = UINT64_C(0xFFFFFFFF8013F4E0);
            state.a[3] = failed;
            (void)fifo_test_call(FIFO_TEST_FORMAT, &state, 0x800D7AE8u, sp);
            state.a[0] = fifo_test_sx32(sp + 0x38u);
            state.a[1] = 0x1000u;
            (void)fifo_test_call(FIFO_TEST_PRINT, &state, 0x800D7AF4u, sp);

            if (failures != 0u) {
                (void)fifo_test_write_config_pulse(&state, 0x800D7B20u, sp);
            }

            state.a[0] = 0x00600000u;
            (void)fifo_test_call(FIFO_TEST_INPUT, &state, 0x800D7B34u, sp);
            state.r2 &= UINT64_C(0x00600000);
            exit_checks++;
            if (state.r2 != 0u) break;

            state.a[0] = 1u;
            (void)fifo_test_call(FIFO_TEST_IDLE, &state, 0x800D7B4Cu, sp);
            state.s[0] = 0u; /* raw J delay slot at 0x800D7B50 */
        }

        (void)exit_checks;
        state.a[0] = UINT64_MAX;
        (void)fifo_test_call(FIFO_TEST_INPUT, &state, 0x800D7B5Cu, sp);
        boot_status = fifo_test_call(FIFO_TEST_BOOT_CHECK, &state,
                                     0x800D7B64u, sp);
        state.a[0] = 0u; /* raw JAL delay slot at 0x800D7B68 */
        result = fifo_test_call(FIFO_TEST_INIT, &state, 0x800D7B6Cu, sp);
        (void)boot_status;
    } else {
        state.r2 = UINT64_MAX; /* branch delay LI at 0x800D7910 */
    }

    for (unsigned k = 0u; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, state.a[k]);
    fifo_test_restore_entry(sp);
    gdl_guest_frame_release();
    return result;
}
