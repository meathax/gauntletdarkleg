#include "os/startup_exception_unpack.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

static uint64_t unpack_sign_extend(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void unpack_store(gdl_guest_call_state *state, gaddr pc, gaddr destination, uint32_t value)
{
    for (unsigned k = 1u; k < 32u; ++k)
        gdl_guest_gpr_out_set(k, state->gpr[k]);
    gdl_guest_bus_write_at(pc, 0u, destination, 4u, value);
}

/* 80011EBC. Return the failing NVRAM read, expected value, address and test stage. */
uint64_t startup_nvram_test_result(uint64_t output)
{
    const gaddr frame = gdl_guest_frame(0x40u);
    for (unsigned k = 0; k < 6u; ++k)
        GVAR(uint32_t, frame + k * 8u) = (uint32_t)gdl_guest_gpr_read64(16u + k);
    GVAR(uint32_t, frame + 0x38u) = (uint32_t)gdl_guest_gpr_read64(31u);
    GVAR(uint32_t, frame + 0x30u) = (uint32_t)output;

    gdl_guest_call_state state;
    gdl_guest_regs call = {0};
    call.return_state = &state;
    call.a64_mask = 15u;
    call.a64[0] = output;
    for (unsigned k = 1u; k < 4u; ++k)
        call.a64[k] = gdl_guest_gpr_read64(4u + k);
    call.use_s0_64 = call.use_s1_64 = call.use_s2_64 = 1u;
    call.use_s3_64 = call.use_s4_64 = call.use_s5_64 = 1u;
    call.s0_64 = gdl_guest_gpr_read64(16u);
    call.s1_64 = gdl_guest_gpr_read64(17u);
    call.s2_64 = gdl_guest_gpr_read64(18u);
    call.s3_64 = gdl_guest_gpr_read64(19u);
    call.s4_64 = gdl_guest_gpr_read64(20u);
    call.s5_64 = gdl_guest_gpr_read64(21u);
    gdl_guest_call_at(0x80011CB4u, &call, gdl_guest_entry_r2(), 0x80011EE4u, frame);
    gdl_guest_saved_mark(0x003F0000u); /* the child returned: every path below runs the raw LW s0-s5 at 0x80011F18 */

    if (call.v0_64) {
        state.gpr[3] = unpack_sign_extend(GVAR(uint32_t, frame + 0x30u));
        if (state.gpr[3]) {
            const gaddr destination = (gaddr)state.gpr[3];
            state.gpr[15] = state.gpr[18] >> 32;
            unpack_store(&state, 0x80011EFCu, destination, (uint32_t)state.gpr[15]);
            unpack_store(&state, 0x80011F00u, destination + 4u, (uint32_t)state.gpr[18]);
            state.gpr[15] = state.gpr[16] >> 32;
            unpack_store(&state, 0x80011F08u, destination + 8u, (uint32_t)state.gpr[15]);
            unpack_store(&state, 0x80011F0Cu, destination + 12u, (uint32_t)state.gpr[16]);
            unpack_store(&state, 0x80011F10u, destination + 16u, (uint32_t)state.gpr[17]);
            unpack_store(&state, 0x80011F14u, destination + 20u, (uint32_t)state.gpr[10]);
        }
    }
    for (unsigned k = 0; k < 6u; ++k)
        state.gpr[16u + k] = unpack_sign_extend(GVAR(uint32_t, frame + k * 8u));
    state.gpr[31] = unpack_sign_extend(GVAR(uint32_t, frame + 0x38u));
    state.gpr[4] = unpack_sign_extend(GVAR(uint32_t, frame + 0x30u));
    state.gpr[29] = unpack_sign_extend(frame + 0x40u);
    for (unsigned k = 1u; k < 32u; ++k)
        gdl_guest_gpr_out_set(k, state.gpr[k]);
    gdl_guest_frame_release();
    return call.v0_64;
}
