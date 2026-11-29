#include "audio/dcs_loading_filesystem_complete_8a7c.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

#define LFC_FS_OPEN       0x800E8288u
#define LFC_FS_READ       0x800EE224u
#define LFC_VIDEO_TEXT    0x800DF8A8u
#define LFC_VIDEO_STEP    0x800DF69Cu
#define LFC_VIDEO_CLEAR   0x800DF334u
#define LFC_PRESS_P2      0x800C96D4u
#define LFC_QIO_ERROR     0x800F1DDCu
#define LFC_SWITCHES      0x800E7DD4u
#define LFC_DELAY         0x800DD944u
#define LFC_GLOBAL_X      0x8021D324u
#define LFC_GLOBAL_Y      0x8021D31Cu
#define LFC_LOAD_LABEL    UINT64_C(0xFFFFFFFF8013F768)
#define LFC_FILE_PATTERN  UINT64_C(0xFFFFFFFF8013F78C)
#define LFC_FILE_MODE     UINT64_C(0xFFFFFFFF8013F794)

typedef struct dcs_lfc_call_state {
    uint64_t a[4];
    uint64_t s[6];
    uint64_t s6;
    uint64_t r2;
} dcs_lfc_call_state;

static uint64_t dcs_lfc_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t dcs_lfc_x_half(void)
{
    uint32_t x = GVAR(uint32_t, LFC_GLOBAL_X) - 0x22u;
    return (uint32_t)(x >> 1);
}

static uint64_t dcs_lfc_y_half(void)
{
    const int32_t y = (int32_t)GVAR(uint32_t, LFC_GLOBAL_Y);
    return dcs_lfc_sx32((uint32_t)(y / 2));
}

static uint64_t dcs_lfc_call(uint32_t target, dcs_lfc_call_state *state,
                             const uint32_t *stack, uint32_t stack_words,
                             uint32_t return_pc, gaddr sp)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)state->a[i];
        regs.a64[i] = state->a[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.stack_words = stack_words;
    for (uint32_t i = 0u; i < stack_words && i < 12u; ++i)
        regs.stack[i] = stack[i];

    regs.use_s0_64 = 1u; regs.s0_64 = state->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = state->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = state->s[2];
    regs.use_s3_64 = 1u; regs.s3_64 = state->s[3];
    regs.use_s4_64 = 1u; regs.s4_64 = state->s[4];
    regs.use_s5_64 = 1u; regs.s5_64 = state->s[5];

    gdl_guest_call_at(target, &regs, state->r2, return_pc, sp);
    for (uint32_t i = 0u; i < 4u; ++i) state->a[i] = regs.a64[i];
    state->s[0] = regs.s0_64;
    state->s[1] = regs.s1_64;
    state->s[2] = regs.s2_64;
    state->s[3] = regs.s3_64;
    state->s[4] = regs.s4_64;
    state->s[5] = regs.s5_64;
    state->r2 = regs.v0_64;
    return state->r2;
}

static void dcs_lfc_save_frame(gaddr sp, const uint64_t saved[8])
{
    GVAR(uint32_t, sp + 0x170u) = (uint32_t)saved[0]; /* s0 */
    GVAR(uint32_t, sp + 0x174u) = (uint32_t)saved[1]; /* s1 */
    GVAR(uint32_t, sp + 0x178u) = (uint32_t)saved[2]; /* s2 */
    GVAR(uint32_t, sp + 0x17Cu) = (uint32_t)saved[3]; /* s3 */
    GVAR(uint32_t, sp + 0x180u) = (uint32_t)saved[4]; /* s4 */
    GVAR(uint32_t, sp + 0x184u) = (uint32_t)saved[5]; /* s5 */
    GVAR(uint32_t, sp + 0x188u) = (uint32_t)saved[6]; /* s6 */
    GVAR(uint32_t, sp + 0x18Cu) = (uint32_t)saved[7]; /* ra */
}

static void dcs_lfc_restore_gprs(const uint64_t saved[8])
{
    for (uint32_t i = 0u; i < 7u; ++i)
        gdl_guest_gpr_out_set(16u + i, dcs_lfc_sx32((uint32_t)saved[i]));
    gdl_guest_gpr_out_set(31u, dcs_lfc_sx32((uint32_t)saved[7]));
}

static void dcs_lfc_load_position_args(dcs_lfc_call_state *state)
{
    state->a[0] = dcs_lfc_x_half();
    state->a[1] = dcs_lfc_y_half();
}

uint64_t DcsLoadingFilesystemComplete(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint64_t saved[8];
    for (uint32_t i = 0u; i < 7u; ++i)
        saved[i] = gdl_guest_gpr_read64(16u + i);
    saved[7] = gdl_guest_gpr_read64(31u);

    const gaddr sp = gdl_guest_frame(0x190u);
    dcs_lfc_save_frame(sp, saved);

    dcs_lfc_call_state state = { 0 };
    for (uint32_t i = 0u; i < 4u; ++i)
        state.a[i] = gdl_guest_gpr_read64(4u + i);
    for (uint32_t i = 0u; i < 6u; ++i)
        state.s[i] = saved[i];
    state.s[2] = 0u;
    state.s6 = saved[6];
    state.r2 = gdl_guest_entry_r2();

    uint64_t status;
    const uint64_t handle = dcs_lfc_call(LFC_FS_OPEN, &state, 0, 0u,
                                         0x800D8AA8u, sp);
    state.s[1] = handle;
    if (handle == 0u) {
        status = 0x3005u;
        state.s[0] = status;
    } else {
        state.s[4] = dcs_lfc_sx32(0x80220000u);
        state.s[3] = dcs_lfc_sx32(0x80220000u);
        const int32_t text_y = (int32_t)GVAR(uint32_t, LFC_GLOBAL_Y);
        dcs_lfc_load_position_args(&state);
        state.a[2] = LFC_LOAD_LABEL;
        state.a[3] = 0x1C00u;
        state.r2 = text_y < 0 ? 1u : 0u;
        (void)dcs_lfc_call(LFC_VIDEO_TEXT, &state, 0, 0u,
                           0x800D8AECu, sp);

        state.a[0] = handle;
        state.a[1] = LFC_FILE_PATTERN;
        state.a[2] = LFC_FILE_MODE;
        state.a[3] = dcs_lfc_sx32(sp + 0x70u);
        GVAR(uint32_t, sp + 0x10u) = 0x100u;
        const uint32_t read_stack[1] = { 0x100u };
        state.r2 = 0x100u;
        status = dcs_lfc_call(LFC_FS_READ, &state, read_stack, 1u,
                              0x800D8B10u, sp);
        state.s[0] = status;

        if (status == 0u) {
            state.s6 = dcs_lfc_sx32(0x80220000u);
            state.s[5] = dcs_lfc_sx32(0x80220000u);
            state.s[4] = 1u;
            state.s[3] = 0x800u;
            for (;;) {
                gdl_guest_idle();
                status = dcs_lfc_sx32(GVAR(uint32_t, handle + 0x14u));
                const uint64_t progress =
                    dcs_lfc_sx32(GVAR(uint32_t, handle + 0x18u));
                state.s[0] = status;
                state.r2 = progress;
                /* 8B38 is the delay slot of the progress comparison, so A3=2
                 * remains visible even when unchanged progress takes the branch. */
                state.a[3] = 2u;

                if (progress != state.s[2]) {
                    const int32_t y = (int32_t)GVAR(uint32_t, LFC_GLOBAL_Y);
                    state.a[0] = dcs_lfc_sx32((uint32_t)dcs_lfc_x_half() + 0x14u);
                    state.a[1] = dcs_lfc_y_half();
                    state.a[2] = progress;
                    state.a[3] = 2u;
                    GVAR(uint32_t, sp + 0x10u) = 1u;
                    GVAR(uint32_t, sp + 0x14u) = 0x800u;
                    const uint32_t step_stack[2] = { 1u, 0x800u };
                    state.r2 = y < 0 ? 1u : 0u;
                    (void)dcs_lfc_call(LFC_VIDEO_STEP, &state, step_stack, 2u,
                                       0x800D8B6Cu, sp);
                    state.s[2] = dcs_lfc_sx32(GVAR(uint32_t, handle + 0x18u));
                    state.a[0] = 0u;
                    (void)dcs_lfc_call(LFC_DELAY, &state, 0, 0u,
                                       0x800D8B7Cu, sp);
                }
                if (status != 0u) break;
            }
        }
    }

    state.s[1] = dcs_lfc_sx32(0x80220000u);
    dcs_lfc_load_position_args(&state);
    state.a[2] = 0x20u;
    const int32_t clear_y = (int32_t)GVAR(uint32_t, LFC_GLOBAL_Y);
    state.r2 = clear_y < 0 ? 1u : 0u;
    (void)dcs_lfc_call(LFC_VIDEO_CLEAR, &state, 0, 0u,
                       0x800D8BB0u, sp);

    state.r2 = (uint32_t)status & 0xFFu;
    uint64_t result = 0u;
    if (state.r2 != 0u && status != 0x810u) {
        state.r2 = 0u;
        state.a[0] = 0x8800u;
        (void)dcs_lfc_call(LFC_PRESS_P2, &state, 0, 0u,
                           0x800D8BCCu, sp);

        state.a[0] = status;
        state.a[1] = dcs_lfc_sx32(sp + 0x18u);
        state.a[2] = 0x51u;
        (void)dcs_lfc_call(LFC_QIO_ERROR, &state, 0, 0u,
                           0x800D8BDCu, sp);

        state.a[0] = UINT64_MAX;
        state.a[1] = dcs_lfc_y_half();
        state.a[2] = dcs_lfc_sx32(sp + 0x18u);
        state.a[3] = 0x9000u;
        const int32_t error_y = (int32_t)GVAR(uint32_t, LFC_GLOBAL_Y);
        state.r2 = error_y < 0 ? 1u : 0u;
        (void)dcs_lfc_call(LFC_VIDEO_TEXT, &state, 0, 0u,
                           0x800D8C00u, sp);

        state.s[0] = 0x00600000u;
        for (;;) {
            state.a[0] = 0x00600000u;
            const uint64_t buttons = dcs_lfc_call(LFC_SWITCHES, &state, 0, 0u,
                                                   0x800D8C08u, sp);
            state.r2 = buttons & state.s[0];
            if (state.r2 != 0u) {
                state.r2 = UINT64_MAX;
                result = UINT64_MAX;
                break;
            }
            state.r2 = UINT64_MAX;
            state.a[0] = 0u;
            (void)dcs_lfc_call(LFC_DELAY, &state, 0, 0u,
                               0x800D8C1Cu, sp);
        }
    }

    dcs_lfc_restore_gprs(saved);
    gdl_guest_frame_release();
    return result;
}
