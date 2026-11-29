#include <math.h>
#include <stdint.h>
#include "glide_api.h"

#define FIFO_GAMMA_DESC_LOOKUP UINT32_C(0x8010D18C)
#define FIFO_GAMMA_POWF UINT32_C(0x801167C0)
#define FIFO_GAMMA_STATUS UINT32_C(0x800FCAC0)
#define FIFO_GAMMA_WRITE UINT32_C(0x800FC928)
#define FIFO_GAMMA_WAIT UINT32_C(0x800FC008)

typedef struct fifo_gamma_state {
    uint64_t a[4];
    uint64_t s[6];
} fifo_gamma_state;

typedef struct fifo_gamma_result {
    uint64_t v0;
    uint32_t f0;
    uint64_t a[4];
} fifo_gamma_result;

static uint64_t fifo_gamma_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* TRUNC.W.S: NaN and values outside the signed 32-bit range give 0x7FFFFFFF. */
static uint32_t fifo_gamma_trunc_w(float value)
{
    if (!(value > -2147483904.0f && value < 2147483648.0f))
        return 0x7FFFFFFFu;
    return (uint32_t)(int32_t)value;
}

static fifo_gamma_result fifo_gamma_call(uint32_t target,
                                          const fifo_gamma_state *state,
                                          uint64_t entry_r2, uint32_t return_pc,
                                          gaddr frame, uint32_t f12,
                                          uint32_t f14, int pass_floats,
                                          fifo_gamma_state *after)
{
    gdl_guest_regs regs = { 0 };
    fifo_gamma_result result;
    regs.a64_mask = 0xFu;
    regs.capture_a64 = 1u;
    for (uint32_t i = 0u; i < 4u; ++i)
        regs.a64[i] = state->a[i];
    regs.use_s0_64 = 1u; regs.s0_64 = state->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = state->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = state->s[2];
    regs.use_s3_64 = 1u; regs.s3_64 = state->s[3];
    regs.use_s4_64 = 1u; regs.s4_64 = state->s[4];
    regs.use_s5_64 = 1u; regs.s5_64 = state->s[5];
    if (pass_floats) {
        regs.f12 = f12;
        regs.f14 = f14;
    }
    gdl_guest_call_at(target, &regs, entry_r2, return_pc, frame);
    for (uint32_t i = 0u; i < 4u; ++i) {
        result.a[i] = regs.a64[i];
        after->a[i] = regs.a64[i];
    }
    after->s[0] = regs.s0_64;
    after->s[1] = regs.s1_64;
    after->s[2] = regs.s2_64;
    after->s[3] = regs.s3_64;
    after->s[4] = regs.s4_64;
    after->s[5] = regs.s5_64;
    result.v0 = regs.v0_64;
    result.f0 = regs.f0;
    return result;
}

static void fifo_gamma_save_frame(gaddr frame, uint64_t entry_ra,
                                  uint64_t fpr[8])
{
    static const uint32_t saved_gpr[] = {16u, 17u, 18u, 19u, 20u, 21u,
                                         22u};
    static const uint32_t saved_offset[] = {0xC10u, 0xC14u, 0xC18u,
                                            0xC1Cu, 0xC20u, 0xC24u,
                                            0xC28u};
    for (uint32_t i = 0u; i < 7u; ++i) {
        const uint64_t value = gdl_guest_gpr_read64(saved_gpr[i]);
        *GPTR(uint32_t, frame + saved_offset[i]) = (uint32_t)value;
    }
    *GPTR(uint32_t, frame + 0xC2Cu) = (uint32_t)entry_ra;
    for (uint32_t i = 0u; i < 8u; ++i) {
        fpr[i] = gdl_guest_fpr_read64(20u + i);
        *GPTR(uint64_t, frame + 0xC30u + i * 8u) = fpr[i];
    }
}

static void fifo_gamma_restore_frame(gaddr frame, const uint64_t fpr[8])
{
    static const uint32_t saved_gpr[] = {31u, 22u, 21u, 20u, 19u,
                                         18u, 17u, 16u};
    static const uint32_t saved_offset[] = {0xC2Cu, 0xC28u, 0xC24u,
                                            0xC20u, 0xC1Cu, 0xC18u,
                                            0xC14u, 0xC10u};
    for (uint32_t i = 0u; i < 8u; ++i) {
        const uint32_t value = *GPTR(uint32_t, frame + saved_offset[i]);
        gdl_guest_gpr_out_set(saved_gpr[i], fifo_gamma_sx32(value));
    }
    for (uint32_t i = 0u; i < 8u; ++i)
        gdl_guest_fpr_out_set(20u + i, fpr[i]);
}

/* 0x80105F4C: build the 256-entry RGB gamma tables and stream every eighth
 * sample to the Voodoo command FIFO, retaining the original busy/status path. */
uint32_t FUN_80105f4c(uint64_t board_address, uint64_t red_gamma_bits,
                      uint64_t green_gamma_bits, uint64_t blue_gamma_bits)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const uint64_t entry_r2 = gdl_guest_gpr_read64(2u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint32_t board = (uint32_t)board_address;
    const uint32_t red_bits = (uint32_t)red_gamma_bits;
    const uint32_t green_bits = (uint32_t)green_gamma_bits;
    const uint32_t blue_bits = (uint32_t)blue_gamma_bits;
    const float red_gamma = gdl_bits_float(red_bits);
    const float green_gamma = gdl_bits_float(green_bits);
    const float blue_gamma = gdl_bits_float(blue_bits);
    const gaddr frame = gdl_guest_frame(0xC70u);
    uint64_t saved_fpr[8];
    fifo_gamma_state live = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u, 0u, 0u}};
    uint64_t live_r2 = entry_r2;
    uint32_t result = 0u;

    fifo_gamma_save_frame(frame, entry_ra, saved_fpr);
    /* FP is saved only by the callees: unchanged when the board is 0, sign-extended once the lookup ran. */
    gdl_guest_gpr_out_set(30u, gdl_guest_gpr_read64(30u));
    live.a[0] = board_address;
    live.a[1] = red_gamma_bits;
    live.a[2] = green_gamma_bits;
    live.a[3] = blue_gamma_bits;
    live.s[0] = gdl_guest_gpr_read64(16u);
    live.s[1] = gdl_guest_gpr_read64(17u);
    live.s[2] = gdl_guest_gpr_read64(18u);
    live.s[3] = gdl_guest_gpr_read64(19u);
    live.s[4] = board_address;
    live.s[5] = board_address;

    if (board == 0u)
        goto done;

    fifo_gamma_result call = fifo_gamma_call(
        FIFO_GAMMA_DESC_LOOKUP, &live, live_r2, 0x80105FB0u, frame,
        0u, 0u, 0, &live);
    live_r2 = call.v0;
    /* The descriptor lookup (and every raw child below) saves FP with SW/LW: from here on the original
     * holds only the sign-extended word of the caller's FP. */
    gdl_guest_gpr_out_set(30u, fifo_gamma_sx32((uint32_t)gdl_guest_gpr_read64(30u)));
    if ((uint32_t)call.v0 == 0u)
        goto done;

    live.s[0] = 0u;
    live.s[1] = 0u;
    live.s[2] = fifo_gamma_sx32(0x80000000u);
    gdl_guest_fpr_write32(20u, 0x4F000000u);
    gdl_guest_fpr_write32(21u, 0x437F0000u);
    gdl_guest_fpr_out_set(22u, UINT64_C(0x41F0000000000000));
    gdl_guest_fpr_write32(23u, 0x3F000000u);
    gdl_guest_fpr_write32(24u, 0x3F800000u);
    gdl_guest_fpr_write32(25u, red_bits);
    gdl_guest_fpr_write32(26u, green_bits);
    gdl_guest_fpr_write32(27u, blue_bits);
    const uint32_t red_base = frame + 0x10u;
    const uint32_t green_base = frame + 0x410u;
    const uint32_t blue_base = frame + 0x810u;
    for (uint32_t index = 0u; index < 256u; ++index) {
        const float x = (float)index / 255.0f;
        const uint32_t offset = index * 4u;
        const float exponent[3] = {
            1.0f / red_gamma, 1.0f / green_gamma, 1.0f / blue_gamma
        };
        const uint32_t target_pc[3] = {
            0x80106014u, 0x8010606Cu, 0x801060C4u
        };
        const uint32_t table_base[3] = {red_base, green_base, blue_base};
        for (uint32_t channel = 0u; channel < 3u; ++channel) {
            call = fifo_gamma_call(FIFO_GAMMA_POWF, &live, live_r2,
                                   target_pc[channel], frame,
                                   gdl_fbits(x), gdl_fbits(exponent[channel]),
                                   1, &live);
            const uint64_t table_address = (uint64_t)table_base[channel] + offset;
            /* MADD.S on the R5000 rounds the product before the add (not fused). */
            const float scaled = gdl_bits_float(call.f0) * 255.0f;
            const float mapped = scaled + 0.5f;
            /* C.LE.S 2^31 <= mapped selects the unsigned range; TRUNC.W.S then
             * converts with the MIPS invalid result for NaN and overflow. */
            float converted = mapped;
            uint32_t word;
            uint32_t sample;
            if (2147483648.0f <= mapped) {
                converted = mapped - 2147483648.0f;
                word = fifo_gamma_trunc_w(converted);
                sample = word | 0x80000000u;
            } else {
                word = fifo_gamma_trunc_w(converted);
                sample = word;
            }
            gdl_guest_fpr_write32(0u, gdl_fbits(converted));
            gdl_guest_fpr_write32(1u, word);
            *GPTR(uint32_t, (gaddr)table_address) = sample;
            live_r2 = fifo_gamma_sx32((uint32_t)table_address);
            live.s[0] = fifo_gamma_sx32(index);
            live.s[1] = fifo_gamma_sx32(offset);
            live.s[2] = fifo_gamma_sx32(0x80000000u);
        }
        live.s[0] = fifo_gamma_sx32(index + 1u);
        live.s[1] = fifo_gamma_sx32(offset + 4u);
        live_r2 = index + 1u < 256u ? 1u : 0u;
    }

    {
        const uint32_t record = *GPTR(uint32_t, 0x8021D404u);
        const uint64_t status_address = board_address + 0x214u;
        const uint64_t palette_address = board_address + 0x228u;
        *GPTR(uint32_t, record + 0x70u) = red_bits;
        *GPTR(uint32_t, record + 0x74u) = green_bits;
        *GPTR(uint32_t, record + 0x78u) = blue_bits;

        /* The first status call sees the descriptor record in V0. */
        live.s[0] = fifo_gamma_sx32(256u);
        live.s[1] = fifo_gamma_sx32((uint32_t)status_address);
        live.a[0] = status_address;
        live_r2 = fifo_gamma_sx32(record);
        call = fifo_gamma_call(FIFO_GAMMA_STATUS, &live, live_r2,
                               0x8010612Cu, frame, 0u, 0u, 0, &live);
        uint32_t busy = (uint32_t)call.v0 & 0x100u;
        live_r2 = busy;
        if (busy != 0u) {
            live.a[0] = board_address;
            call = fifo_gamma_call(FIFO_GAMMA_WAIT, &live, live_r2,
                                   0x80106140u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
            live.a[0] = status_address;
            call = fifo_gamma_call(FIFO_GAMMA_STATUS, &live, live_r2,
                                   0x80106148u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
            live.a[0] = status_address;
            live.a[1] = fifo_gamma_sx32((uint32_t)call.v0 & ~0x100u);
            call = fifo_gamma_call(FIFO_GAMMA_WRITE, &live, live_r2,
                                   0x80106158u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
            live.a[0] = board_address;
            call = fifo_gamma_call(FIFO_GAMMA_WAIT, &live, live_r2,
                                   0x80106160u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
        }

        live.s[0] = 0u;
        live.s[1] = fifo_gamma_sx32(red_base);
        live.s[2] = fifo_gamma_sx32(green_base);
        live.s[3] = fifo_gamma_sx32(blue_base);
        for (uint32_t sample_index = 0u; sample_index < 32u; ++sample_index) {
            const uint32_t offset = sample_index * 0x20u;
            const uint32_t red = *GPTR(uint32_t, red_base + offset);
            const uint32_t green = *GPTR(uint32_t, green_base + offset);
            const uint32_t blue = *GPTR(uint32_t, blue_base + offset);
            const uint32_t packed = (sample_index << 24) | (red << 16) |
                                    (green << 8) | blue;
            live.a[0] = palette_address;
            live.a[1] = fifo_gamma_sx32(packed);
            live.a[2] = fifo_gamma_sx32(blue);
            live.s[0] = fifo_gamma_sx32(sample_index + 1u);
            live.s[1] = fifo_gamma_sx32(red_base + offset + 0x20u);
            live.s[2] = fifo_gamma_sx32(green_base + offset + 0x20u);
            live.s[3] = fifo_gamma_sx32(blue_base + offset + 0x20u);
            live_r2 = (uint64_t)red << 16;
            call = fifo_gamma_call(FIFO_GAMMA_WRITE, &live, live_r2,
                                   0x801061B8u, frame, 0u, 0u, 0, &live);
            live_r2 = sample_index + 1u < 32u ? 1u : 0u;
        }

        live.a[0] = palette_address;
        live.a[1] = UINT64_C(0x20FFFFFF);
        call = fifo_gamma_call(FIFO_GAMMA_WRITE, &live, live_r2,
                               0x801061D0u, frame, 0u, 0u, 0, &live);
        /* Branch delay slot after the sentinel loads 0x80220000 into V0. */
        live_r2 = UINT64_C(0xFFFFFFFF80220000);
        if (busy != 0u) {
            live.s[1] = 1u;
            live.a[0] = board_address;
            call = fifo_gamma_call(FIFO_GAMMA_WAIT, &live, live_r2,
                                   0x801061E4u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
            live.s[0] = status_address;
            live.s[1] = 1u;
            live.a[0] = status_address;
            call = fifo_gamma_call(FIFO_GAMMA_STATUS, &live, live_r2,
                                   0x801061F0u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
            live.a[0] = status_address;
            live.a[1] = call.v0 | 0x100u;
            call = fifo_gamma_call(FIFO_GAMMA_WRITE, &live, live_r2,
                                   0x801061FCu, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
            live.a[0] = board_address;
            call = fifo_gamma_call(FIFO_GAMMA_WAIT, &live, live_r2,
                                   0x80106204u, frame, 0u, 0u, 0, &live);
            live_r2 = call.v0;
        }

        if (*GPTR(uint32_t, record + 0x6Cu) == 0u)
            *GPTR(uint32_t, record + 0x6Cu) = 1u;
        result = 1u;
    }

done:
    fifo_gamma_restore_frame(frame, saved_fpr);
    gdl_guest_gpr_out_set(2u, result);
    gdl_guest_frame_release();
    return result;
}

/* 0x80105E8C: one-time gamma defaults and gamma-table setup wrapper. */
uint32_t FUN_80105e8c(uint64_t board_address, uint64_t gamma_bits)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint64_t entry_v0 = gdl_guest_gpr_read64(2u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t saved_f20 = gdl_guest_fpr_read64(20u);
    const uint32_t board = (uint32_t)board_address;
    const uint32_t gamma = (uint32_t)gamma_bits;
    const gaddr frame = gdl_guest_frame(0x20u);
    fifo_gamma_state live = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u, 0u, 0u}};
    fifo_gamma_result call;
    uint64_t live_r2 = entry_v0;
    uint32_t result = 0u;

    *GPTR(uint32_t, frame + 0x10u) = (uint32_t)entry_s0;
    *GPTR(uint32_t, frame + 0x14u) = (uint32_t)entry_ra;
    *GPTR(uint64_t, frame + 0x18u) = saved_f20;
    gdl_guest_fpr_write32(20u, gamma);

    live.a[0] = board_address;
    live.a[1] = gdl_guest_gpr_read64(5u);
    live.a[2] = gdl_guest_gpr_read64(6u);
    live.a[3] = gdl_guest_gpr_read64(7u);
    live.s[0] = board_address;
    for (uint32_t i = 1u; i < 6u; ++i)
        live.s[i] = gdl_guest_gpr_read64(16u + i);

    gdl_guest_gpr_out_set(30u, gdl_guest_gpr_read64(30u)); /* FP: unchanged unless the lookup runs */
    if (board != 0u) {
        call = fifo_gamma_call(FIFO_GAMMA_DESC_LOOKUP, &live, entry_v0,
                               0x80105EB0u, frame, 0u, 0u, 0, &live);
        gdl_guest_gpr_out_set(30u, fifo_gamma_sx32((uint32_t)gdl_guest_gpr_read64(30u)));
        if ((uint32_t)call.v0 != 0u) {
            if (*GPTR(uint32_t, 0x80214914u) == 0u)
                *GPTR(uint32_t, 0x80214920u) = gamma;
            if (*GPTR(uint32_t, 0x80214918u) == 0u)
                *GPTR(uint32_t, 0x80214924u) = gamma;
            if (*GPTR(uint32_t, 0x8021491Cu) == 0u)
                *GPTR(uint32_t, 0x80214928u) = gamma;
            if (*GPTR(uint32_t, 0x80214910u) == 0u)
                *GPTR(uint32_t, 0x80214910u) = 1u;

            live.a[0] = board_address; /* raw: move a0, s0 (entry A0, full width) */
            live.a[1] = fifo_gamma_sx32(*GPTR(uint32_t, 0x80214920u));
            live.a[2] = fifo_gamma_sx32(*GPTR(uint32_t, 0x80214924u));
            live.a[3] = fifo_gamma_sx32(*GPTR(uint32_t, 0x80214928u));
            live.s[0] = board_address;
            live_r2 = UINT64_C(0xFFFFFFFF80210000);
            call = fifo_gamma_call(0x80105F4Cu, &live, live_r2,
                                   0x80105F38u, frame, 0u, 0u, 0, &live);
            result = (uint32_t)call.v0;
        }
    }

    gdl_guest_gpr_out_set(16u,
        fifo_gamma_sx32(*GPTR(uint32_t, frame + 0x10u)));
    gdl_guest_gpr_out_set(31u,
        fifo_gamma_sx32(*GPTR(uint32_t, frame + 0x14u)));
    gdl_guest_fpr_out_set(20u, *GPTR(uint64_t, frame + 0x18u));
    gdl_guest_gpr_out_set(2u, result);
    gdl_guest_frame_release();
    return result;
}
