#include "audio/dcs_hardware_test_7b9c.h"
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define DCS_HW_TEXT       0x800DF8A8u
#define DCS_HW_DELAY      0x800DD944u
#define DCS_HW_CHECK_A    0x800D39A4u
#define DCS_HW_CHECK_B    0x800D3DF0u
#define DCS_HW_MON_SEND   0x800D4168u
#define DCS_HW_DATA_CHECK 0x800D3EE8u
#define DCS_HW_TIMER_INIT 0x800D3B08u
#define DCS_HW_KEY_SEND   0x800D4B38u
#define DCS_HW_PREP       0x800C96D4u
#define DCS_HW_SWITCHES   0x800E7DD4u
#define DCS_HW_FORMAT     0x80114DB8u
#define DCS_HW_TIMER      0x8020E2ACu
#define DCS_HW_TICK       0x8021D294u
#define DCS_HW_SWITCH_MASK 0x00600000u
#define DCS_HW_STATUS_BIT 0x00000200u
#define DCS_HW_ACK_PORT   0xA4207000u
#define DCS_HW_PASS       0xFFFFFFFF8013F4F8ull
#define DCS_HW_FAIL       0xFFFFFFFF8013F500ull

typedef struct dcs_hw_call_state {
    uint64_t a[4];
    uint64_t s[5];
    uint64_t r2;
} dcs_hw_call_state;

typedef struct dcs_hw_input_result {
    uint32_t status;
    uint16_t value;
} dcs_hw_input_result;

enum dcs_hw_format_mode {
    DCS_HW_FORMAT_HIGH_LOW,
    DCS_HW_FORMAT_FULL_VALUE,
    DCS_HW_FORMAT_EXPECTED_KEY
};

static uint64_t dcs_hw_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t dcs_hw_call(uint32_t target, dcs_hw_call_state *state,
                            uint32_t jal_pc, gaddr sp,
                            uint32_t stack_words, uint32_t stack_arg0)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)state->a[i];
        regs.a64[i] = state->a[i];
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
    regs.use_s4_64 = 1u;
    regs.s4_64 = state->s[4];
    regs.stack_words = stack_words;
    if (stack_words != 0u) regs.stack[0] = stack_arg0;

    gdl_guest_call_at(target, &regs, state->r2, jal_pc + 8u, sp);
    for (unsigned i = 0u; i < 4u; ++i) state->a[i] = regs.a64[i];
    state->s[0] = regs.s0_64;
    state->s[1] = regs.s1_64;
    state->s[2] = regs.s2_64;
    state->s[3] = regs.s3_64;
    state->s[4] = regs.s4_64;
    state->r2 = regs.v0_64;
    return state->r2;
}

static uint64_t dcs_hw_text(dcs_hw_call_state *state, gaddr sp,
                            uint32_t jal_pc, uint64_t a0, uint64_t a1,
                            uint64_t a2, uint64_t a3)
{
    state->a[0] = a0;
    state->a[1] = a1;
    state->a[2] = a2;
    state->a[3] = a3;
    return dcs_hw_call(DCS_HW_TEXT, state, jal_pc, sp, 0u, 0u);
}

static uint64_t dcs_hw_delay(dcs_hw_call_state *state, gaddr sp,
                             uint32_t jal_pc, uint32_t duration)
{
    state->a[0] = dcs_hw_sx32(duration);
    return dcs_hw_call(DCS_HW_DELAY, state, jal_pc, sp, 0u, 0u);
}

static uint64_t dcs_hw_format(dcs_hw_call_state *state, gaddr sp,
                              uint32_t jal_pc, uint64_t format,
                              uint64_t a3, uint32_t stack_words,
                              uint32_t stack_arg0)
{
    state->a[0] = dcs_hw_sx32(sp + 0x20u);
    state->a[1] = 0x50u;
    state->a[2] = format;
    state->a[3] = a3;
    return dcs_hw_call(DCS_HW_FORMAT, state, jal_pc, sp,
                       stack_words, stack_arg0);
}

static dcs_hw_input_result dcs_hw_input(dcs_hw_call_state *state, gaddr sp,
                                        uint16_t key, uint32_t send_target,
                                        uint32_t send_jal_pc,
                                        uint32_t poll_jal_pc)
{
    state->a[0] = dcs_hw_sx32(sp + 0x18u);
    state->a[1] = 1u;
    state->a[2] = dcs_hw_sx32(sp + 0x78u);
    state->r2 = dcs_hw_sx32(key);
    GVAR(uint16_t, sp + 0x18u) = key;
    GVAR(uint32_t, sp + 0x94u) = 0u;
    (void)dcs_hw_call(send_target, state, send_jal_pc, sp, 0u, 0u);

    uint32_t status = GVAR(uint32_t, sp + 0x8Cu);
    state->r2 = dcs_hw_sx32(status);
    if (status == 0u) {
        do {
            (void)dcs_hw_delay(state, sp, poll_jal_pc, 0u);
            status = GVAR(uint32_t, sp + 0x8Cu);
            state->r2 = dcs_hw_sx32(status);
        } while (status == 0u);
    }

    dcs_hw_input_result result;
    result.status = status;
    result.value = GVAR(uint16_t, sp + 0x90u);
    return result;
}

static void dcs_hw_key_row(dcs_hw_call_state *state, gaddr sp,
                           uint16_t key, uint32_t send_target,
                           uint32_t send_jal_pc, uint32_t poll_jal_pc,
                           uint32_t format_jal_pc, uint32_t result_jal_pc,
                           uint32_t row, uint64_t format,
                           enum dcs_hw_format_mode mode,
                           uint16_t expected, uint32_t s1_after_log,
                           int final_ack_row)
{
    const dcs_hw_input_result input =
        dcs_hw_input(state, sp, key, send_target, send_jal_pc, poll_jal_pc);
    uint64_t message = DCS_HW_FAIL;
    uint32_t color = 0x1000u;

    if (input.status == 1u) {
        if (mode == DCS_HW_FORMAT_HIGH_LOW) {
            state->s[0] = dcs_hw_sx32(sp + 0x20u);
            state->r2 = dcs_hw_sx32(input.value & 0x00FFu);
            (void)dcs_hw_format(state, sp, format_jal_pc, format,
                                (uint64_t)(input.value >> 8), 1u,
                                (uint32_t)(input.value & 0x00FFu));
            message = dcs_hw_sx32(sp + 0x20u);
            color = 0x800u;
        } else if (mode == DCS_HW_FORMAT_FULL_VALUE) {
            state->s[0] = dcs_hw_sx32(sp + 0x20u);
            (void)dcs_hw_format(state, sp, format_jal_pc, format,
                                input.value, 0u, 0u);
            message = dcs_hw_sx32(sp + 0x20u);
            color = 0x800u;
        } else {
            state->r2 = dcs_hw_sx32(expected);
            if (input.value == expected) {
                message = DCS_HW_PASS;
                color = 0x800u;
            } else if (format_jal_pc != 0u) {
                state->s[0] = dcs_hw_sx32(sp + 0x20u);
                state->r2 = DCS_HW_FAIL;
                (void)dcs_hw_format(state, sp, format_jal_pc, format,
                                    (uint32_t)(input.value & 0x00FFu),
                                    1u, 0x8013F500u);
                message = dcs_hw_sx32(sp + 0x20u);
            }
        }
    } else {
        /* Raw sets V0=1 before comparing the returned output-status word. */
        state->r2 = dcs_hw_sx32(1u);
    }

    if (s1_after_log != UINT32_MAX)
        state->s[1] = dcs_hw_sx32(s1_after_log);
    if (final_ack_row)
        state->s[0] = dcs_hw_sx32(0x00600000u);
    (void)dcs_hw_text(state, sp, result_jal_pc, 0x16u,
                      dcs_hw_sx32(row), message, color);
}

static uint64_t dcs_hw_restore_word(gaddr address)
{
    return dcs_hw_sx32(GVAR(uint32_t, address));
}

static void dcs_hw_restore_entry(gaddr sp)
{
    gdl_guest_gpr_out_set(16u, dcs_hw_restore_word(sp + 0xC8u));
    gdl_guest_gpr_out_set(17u, dcs_hw_restore_word(sp + 0xCCu));
    gdl_guest_gpr_out_set(18u, dcs_hw_restore_word(sp + 0xD0u));
    gdl_guest_gpr_out_set(19u, dcs_hw_restore_word(sp + 0xD4u));
    gdl_guest_gpr_out_set(20u, dcs_hw_restore_word(sp + 0xD8u));
    gdl_guest_gpr_out_set(31u, dcs_hw_restore_word(sp + 0xDCu));
}

uint64_t StAudioHardwareTest(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint64_t saved[6];
    saved[0] = gdl_guest_gpr_read64(16u);
    saved[1] = gdl_guest_gpr_read64(17u);
    saved[2] = gdl_guest_gpr_read64(18u);
    saved[3] = gdl_guest_gpr_read64(19u);
    saved[4] = gdl_guest_gpr_read64(20u);
    saved[5] = gdl_guest_gpr_read64(31u);

    const gaddr sp = gdl_guest_frame(0xE0u);
    GVAR(uint32_t, sp + 0xDCu) = (uint32_t)saved[5];
    GVAR(uint32_t, sp + 0xD8u) = (uint32_t)saved[4];
    GVAR(uint32_t, sp + 0xD4u) = (uint32_t)saved[3];
    GVAR(uint32_t, sp + 0xD0u) = (uint32_t)saved[2];
    GVAR(uint32_t, sp + 0xCCu) = (uint32_t)saved[1];
    GVAR(uint32_t, sp + 0xC8u) = (uint32_t)saved[0];

    dcs_hw_call_state state = { 0 };
    for (unsigned i = 0u; i < 4u; ++i)
        state.a[i] = gdl_guest_gpr_read64(4u + i);
    for (unsigned i = 0u; i < 5u; ++i) state.s[i] = saved[i];
    state.r2 = gdl_guest_entry_r2();

    state.a[0] = 5u;
    state.a[1] = 5u;
    state.a[2] = DCS_HW_PASS + 0x10u;
    state.a[3] = 0x800u;
    (void)dcs_hw_call(DCS_HW_TEXT, &state, 0x800D7BC8u, sp, 0u, 0u);
    (void)dcs_hw_delay(&state, sp, 0x800D7BD0u, 1u);

    state.s[1] = 7u;
    (void)dcs_hw_text(&state, sp, 0x800D7BECu, 5u, 7u,
                      DCS_HW_PASS + 0x30u, 0x1C00u);
    (void)dcs_hw_call(DCS_HW_CHECK_A, &state, 0x800D7BF4u, sp, 0u, 0u);
    const uint32_t check_a_ok = state.r2 == 0u;
    state.s[1] = 8u; /* 0x800D7C30 delay slot */
    (void)dcs_hw_text(&state, sp, 0x800D7C2Cu, 0x16u, 7u,
                      check_a_ok ? DCS_HW_PASS : DCS_HW_FAIL,
                      check_a_ok ? 0x800u : 0x1000u);
    (void)dcs_hw_delay(&state, sp, 0x800D7C34u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D7C4Cu, 5u, 8u,
                      DCS_HW_PASS + 0x40u, 0x1C00u);
    (void)dcs_hw_call(DCS_HW_CHECK_B, &state, 0x800D7C54u, sp, 0u, 0u);
    const uint32_t check_b_ok = state.r2 == 0u;
    state.s[1] = 9u; /* 0x800D7C8C delay slot */
    (void)dcs_hw_text(&state, sp, 0x800D7C88u, 0x16u, 8u,
                      check_b_ok ? DCS_HW_PASS : DCS_HW_FAIL,
                      check_b_ok ? 0x800u : 0x1000u);
    (void)dcs_hw_delay(&state, sp, 0x800D7C90u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D7CA8u, 5u, 9u,
                      DCS_HW_PASS + 0x50u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x006Au, DCS_HW_MON_SEND,
                   0x800D7CC4u, 0x800D7CD8u, 0x800D7D34u,
                   0x800D7D4Cu, 9u, DCS_HW_PASS + 0x60u,
                   DCS_HW_FORMAT_HIGH_LOW, 0u, 10u, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D7D54u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D7D6Cu, 5u, 10u,
                      DCS_HW_PASS + 0x68u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x007Au, DCS_HW_MON_SEND,
                   0x800D7D88u, 0x800D7D9Cu, 0x800D7DE8u,
                   0x800D7E00u, 10u, DCS_HW_PASS - 0x18u,
                   DCS_HW_FORMAT_FULL_VALUE, 0u, 11u, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D7E08u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D7E20u, 5u, 11u,
                      DCS_HW_PASS + 0x78u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x009Au, DCS_HW_MON_SEND,
                   0x800D7E3Cu, 0x800D7E50u, 0x800D7E9Cu,
                   0x800D7EB4u, 11u, dcs_hw_sx32(0x8013F580u),
                   DCS_HW_FORMAT_FULL_VALUE, 0u, 12u, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D7EBCu, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D7ED4u, 5u, 12u,
                      DCS_HW_PASS + 0x90u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x003Au, DCS_HW_MON_SEND,
                   0x800D7EF0u, 0x800D7F04u, 0x800D7F70u,
                   0x800D7F98u, 12u, dcs_hw_sx32(0x8013F594u),
                   DCS_HW_FORMAT_EXPECTED_KEY, 0xCC01u, 13u, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D7FA0u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D7FB8u, 5u, 13u,
                      DCS_HW_PASS + 0xA8u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x004Au, DCS_HW_MON_SEND,
                   0x800D7FD4u, 0x800D7FE8u, 0u, 0x800D8040u,
                   13u, 0u, DCS_HW_FORMAT_EXPECTED_KEY, 0xCC02u,
                   14u, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D8048u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D8060u, 5u, 14u,
                      DCS_HW_PASS + 0xB8u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x005Au, DCS_HW_MON_SEND,
                   0x800D807Cu, 0x800D8090u, 0u, 0x800D80E8u,
                   14u, 0u, DCS_HW_FORMAT_EXPECTED_KEY, 0xCC03u,
                   15u, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D80F0u, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D8108u, 5u, 15u,
                      DCS_HW_PASS + 0xC8u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x00AAu, DCS_HW_MON_SEND,
                   0x800D8124u, 0x800D8138u, 0u, 0x800D8190u,
                   15u, 0u, DCS_HW_FORMAT_EXPECTED_KEY, 0xCC04u,
                   UINT32_MAX, 0);
    (void)dcs_hw_delay(&state, sp, 0x800D8198u, 1u);

    for (uint32_t i = 0u; i < 8u; ++i)
        GVAR(uint32_t, sp + 0xA0u + i * 4u) =
            GVAR(uint32_t, 0x8013F67Cu + i * 4u);
    GVAR(uint32_t, sp + 0xC0u) = GVAR(uint32_t, 0x8013F69Cu);
    state.r2 = dcs_hw_sx32(0x8013F69Cu);
    state.s[1] = 16u; /* raw increment at 0x800D81E4 */

    (void)dcs_hw_text(&state, sp, 0x800D81F8u, 5u, 16u,
                      DCS_HW_PASS + 0x1A8u, 0x1C00u);
    (void)dcs_hw_delay(&state, sp, 0x800D8200u, 0u);
    (void)dcs_hw_call(DCS_HW_DATA_CHECK, &state, 0x800D8208u, sp, 0u, 0u);
    state.s[0] = state.r2; /* raw move S0,V0 at 0x800D8210 */

    uint64_t row16_message;
    uint32_t row16_color = 0x1000u;
    state.a[1] = 0x50u; /* branch delay slot at 0x800D8218 */
    if (state.s[0] != 0u) {
        const uint32_t index = (uint32_t)state.s[0];
        const uint32_t pointer =
            GVAR(uint32_t, sp + 0xA0u + index * 4u);
        state.r2 = dcs_hw_sx32(pointer);
        (void)dcs_hw_format(&state, sp, 0x800D823Cu,
                            dcs_hw_sx32(0x8013F6B4u), DCS_HW_FAIL, 1u,
                            pointer);
        state.r2 = 0x800u; /* JAL delay slot at 0x800D8240/8248 */
        row16_message = dcs_hw_sx32(sp + 0x20u);
    } else {
        (void)dcs_hw_format(&state, sp, 0x800D825Cu,
                            dcs_hw_sx32(0x8013F6BCu), DCS_HW_PASS, 0u, 0u);
        state.r2 = 0x800u;
        row16_message = dcs_hw_sx32(sp + 0x20u);
        row16_color = 0x800u;
    }
    state.a[3] = row16_color;
    if (state.s[0] == 0u) state.a[3] = 0x800u; /* MOVZ at 0x800D827C */
    (void)dcs_hw_text(&state, sp, 0x800D8278u, 0x16u,
                      state.s[1], row16_message, state.a[3]);
    (void)dcs_hw_delay(&state, sp, 0x800D8280u, 1u);
    state.s[1] = 17u; /* raw increment at 0x800D8288 */

    (void)dcs_hw_text(&state, sp, 0x800D829Cu, 5u, 17u,
                      DCS_HW_PASS + 0x1C8u, 0x1C00u);
    state.s[2] = dcs_hw_sx32(0x80210000u);
    state.r2 = 0x37Fu;
    GVAR(uint32_t, DCS_HW_TIMER) = 0x37Fu;
    state.a[0] = 0u; /* JAL delay slot at 0x800D82B4 */
    const uint64_t timer_init =
        dcs_hw_call(DCS_HW_TIMER_INIT, &state, 0x800D82B0u, sp, 0u, 0u);
    uint32_t timer_pass = 0u;
    if (timer_init == 0u) {
        state.s[0] = dcs_hw_sx32(GVAR(uint32_t, DCS_HW_TICK));
        const uint32_t tick_start = (uint32_t)state.s[0];
        state.s[4] = state.s[2]; /* raw move S4,S2 at 0x800D82F0 */
        state.s[2] = dcs_hw_sx32(0x80220000u);
        state.s[3] = dcs_hw_sx32(DCS_HW_ACK_PORT);

        uint32_t elapsed = (uint32_t)(GVAR(uint32_t, DCS_HW_TICK) -
                                      tick_start);
        if (elapsed < 0x1A4u) {
            for (;;) {
                const uint32_t flags = GVAR(uint32_t, DCS_HW_TIMER);
                state.r2 = dcs_hw_sx32(flags & DCS_HW_STATUS_BIT);
                if ((flags & DCS_HW_STATUS_BIT) == 0u) break;

                const uint32_t tick = GVAR(uint32_t, DCS_HW_TICK);
                state.r2 = dcs_hw_sx32(tick & 0x0Fu);
                if ((tick & 0x0Fu) == 0u) gdl_hw_write8(DCS_HW_ACK_PORT, 0u);

                (void)dcs_hw_delay(&state, sp, 0x800D8320u, 0u);
                elapsed = (uint32_t)(GVAR(uint32_t, DCS_HW_TICK) -
                                     tick_start);
                if (elapsed >= 0x1A4u) break;
            }
        }

        elapsed = (uint32_t)(GVAR(uint32_t, DCS_HW_TICK) - tick_start);
        const uint32_t flags = GVAR(uint32_t, DCS_HW_TIMER);
        state.r2 = dcs_hw_sx32(elapsed < 0x1A5u ? flags : 0u);
        timer_pass = elapsed < 0x1A5u && flags == 0u;
    } else {
        state.r2 = timer_init;
    }

    state.s[1] = 18u; /* raw delay slot at 0x800D8388 */
    (void)dcs_hw_text(&state, sp, 0x800D8384u, 0x16u, 17u,
                      timer_pass ? DCS_HW_PASS : DCS_HW_FAIL,
                      timer_pass ? 0x800u : 0x1000u);
    (void)dcs_hw_delay(&state, sp, 0x800D838Cu, 1u);

    (void)dcs_hw_text(&state, sp, 0x800D83A4u, 5u, 18u,
                      DCS_HW_PASS + 0x1D8u, 0x1C00u);
    dcs_hw_key_row(&state, sp, 0x55D4u, DCS_HW_KEY_SEND,
                   0x800D83C0u, 0x800D83D4u, 0x800D841Cu,
                   0x800D8448u, 18u, DCS_HW_PASS + 0x60u,
                   DCS_HW_FORMAT_HIGH_LOW, 0u, UINT32_MAX, 1);

    state.a[0] = 0x8800u; /* JAL delay slot at 0x800D8454 */
    (void)dcs_hw_call(DCS_HW_PREP, &state, 0x800D8450u, sp, 0u, 0u);
    uint64_t switches = 0u;
    do {
        state.a[0] = DCS_HW_SWITCH_MASK;
        switches = dcs_hw_call(DCS_HW_SWITCHES, &state,
                               0x800D8458u, sp, 0u, 0u);
        state.r2 = switches & state.s[0];
        if (state.r2 == 0u)
            (void)dcs_hw_delay(&state, sp, 0x800D846Cu, 0u);
    } while (state.r2 == 0u);

    state.a[0] = UINT64_MAX;
    (void)dcs_hw_call(DCS_HW_SWITCHES, &state, 0x800D847Cu, sp, 0u, 0u);

    dcs_hw_restore_entry(sp);
    gdl_guest_frame_release();
    return 0u;
}
