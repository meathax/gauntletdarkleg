#include "input/ioasic.h"
#include "engine/gdl_engine.h"

#define IOASIC27_LOCK          0x800111C8u
#define IOASIC27_REGISTER      0x800F7AACu
#define IOASIC27_ALLOC         0x800CE120u
#define IOASIC27_DCS_CHECK     0x800D3DF0u
#define IOASIC27_DCS_START     0x800D3EE8u
#define IOASIC27_DCS_CALLBACK  0x800D4168u
#define IOASIC27_DCS_REPLY     0x8020E2C0u
#define IOASIC27_PARAM_SAVE    0x8020E288u
#define IOASIC27_POOL          0x8020E2B8u
#define IOASIC27_ALLOC_OWNER   0x8021D2ACu
#define IOASIC27_STATUS        0x8020E2ACu
#define IOASIC27_CONTROL       0xA4A00006u

static uint64_t ioasic27_guest_call(uint32_t fn, const uint64_t args[4], uint32_t wide_mask)
{
    gdl_guest_regs regs = { 0 };
    for (uint32_t k = 0u; k < 4u; ++k) {
        regs.a[k] = (uint32_t)args[k];
        if ((wide_mask & (1u << k)) != 0u)
            regs.a64[k] = args[k];
    }
    regs.a64_mask = wide_mask;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static void ioasic27_restore_lock(uint64_t saved_status)
{
    const uint64_t args[4] = { saved_status, 0u, 0u, 0u };
    (void)ioasic27_guest_call(IOASIC27_LOCK, args, 1u);
}

/* 0x800D3B08: initialize DCS queue state, configure the control port, and start diagnostics. */
uint64_t ioasic_800d3b08(uint32_t param)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t enter_args[4] = { 0x7F00u, 0u, 0u, 0u };
    const uint64_t no_args[4] = { 0u, 0u, 0u, 0u };
    uint64_t saved_status;
    uint64_t result;
    uint32_t node;
    uint32_t pool;
    uint32_t value;
    gaddr frame = gdl_guest_frame(0x28u);

    IA_U32(IOASIC27_PARAM_SAVE) = param;
    saved_status = ioasic27_guest_call(IOASIC27_LOCK, enter_args, 0u);
    (void)ioasic27_guest_call(IOASIC27_REGISTER, (const uint64_t[4]){0x35u, 0x800D7314u, 0u, 0u}, 0u);
    (void)ioasic27_guest_call(IOASIC27_REGISTER, (const uint64_t[4]){0x36u, 0x800D6FDCu, 0u, 0u}, 0u);
    (void)ioasic27_guest_call(IOASIC27_REGISTER, (const uint64_t[4]){0x37u, 0x800D74E0u, 0u, 0u}, 0u);

    IA_U32(0x8020E4D4u) = 0u;
    IA_U32(0x8020E4D0u) = 0u;
    IA_U32(0x8020E4DCu) = 0u;
    IA_U32(0x8020E4D8u) = 0u;
    value = gdl_hw_read16(IOASIC27_CONTROL);
    IA_U32(0x8020E4C8u) = 0x8020E4E0u;
    gdl_hw_write16(IOASIC27_CONTROL, (uint16_t)(value & 0xFF1Fu));
    IA_U32(0x8020E2B4u) = 0u;
    IA_U32(0x8020E258u) = 0u;
    IA_U32(0x8020E25Cu) = 0u;
    IA_U32(0x8020E298u) = 0u;
    IA_U32(0x8020E2A0u) = 0x8000u;
    IA_U32(0x8020E29Cu) = 2u;
    IA_U32(0x8020E260u) = UINT32_MAX;
    IA_U32(0x8020E2A8u) = 0x400000u;
    IA_U32(0x8020E2A4u) = 0x2000u;
    IA_U32(0x8020E270u) = 0u;

    node = 0x8020E4E0u;
    for (uint32_t k = 0u; k < 63u; ++k) {
        const uint32_t next = node + 0x60u;
        IA_U32(node) = next;
        node = next;
    }
    IA_U32(node) = 0u;
    IA_U32(0x8020E4CCu) = node;

    pool = IA_U32(IOASIC27_POOL);
    if (pool == 0u) {
        const uint64_t alloc_args[4] = { IA_U32(IOASIC27_ALLOC_OWNER), 0xC020u, 0u, 0u };
        result = ioasic27_guest_call(IOASIC27_ALLOC, alloc_args, 0u);
        pool = (uint32_t)result;
        IA_U32(IOASIC27_POOL) = pool;
        if (result == 0u) {
            ioasic27_restore_lock(saved_status);
            gdl_guest_frame_release();
            return UINT64_MAX;
        }
        pool = (pool + 0x1Fu) & 0xFFFFFFE0u;
        IA_U32(IOASIC27_POOL) = pool;
    }

    IA_U32(0x8020E278u) = 0u;
    IA_U32(0x8020E27Cu) = 0u;
    IA_U32(0x8020E280u) = 0u;
    IA_U32(0x8020FCE4u) = 0u;
    IA_U32(0x8020FCE0u) = 0u;
    IA_U32(0x8020FCECu) = 0u;
    IA_U32(0x8020FCE8u) = 0u;
    IA_U16(0x8020FCF0u) = 0u;
    IA_U16(0x8020FCF6u) = 0u;
    IA_U32(0x8020FCFCu) = 0u;
    IA_U32(0x8020FD00u) = 0u;
    IA_U32(0x8020FD04u) = 0u;
    for (uint32_t k = 0u; k < 8u; ++k)
        IA_U32(0x8020FD08u + k * 4u) = UINT32_MAX;

    node = 0x8020FDC0u;
    value = pool;
    for (uint32_t k = 0u; k < 3u; ++k) {
        IA_U32(node + 0x10u) = value;
        value += 0x4000u;
        IA_U32(node + 0x08u) = 0u;
        IA_U32(node + 0x0Cu) = 0u;
        node += 0x84u;
    }

    value = gdl_hw_read16(IOASIC27_CONTROL);
    gdl_hw_write16(IOASIC27_CONTROL, (uint16_t)(value & 0x7FFFu));
    value = gdl_hw_read16(IOASIC27_CONTROL);
    gdl_hw_write16(IOASIC27_CONTROL, (uint16_t)(value | 0x40u));
    ioasic27_restore_lock(saved_status);

    result = ioasic27_guest_call(IOASIC27_DCS_CHECK, no_args, 0u);
    IA_U32(0x80258044u) = (uint32_t)result;
    if (result != 0u) {
        gdl_guest_frame_release();
        return UINT64_MAX;
    }

    IA_U32(IOASIC27_STATUS) &= ~1u;
    result = ioasic27_guest_call(IOASIC27_DCS_START, no_args, 0u);
    IA_U32(0x80258048u) = (uint32_t)result;
    if (result != 0u) {
        gdl_guest_frame_release();
        return UINT64_MAX;
    }

    IA_U16(frame + 0x10u) = 0x8Au;
    IA_U16(frame + 0x12u) = 0xAA55u;
    IA_U32(0x8020E2DCu) = 0x800D4530u;
    IA_U32(0x8020E2E0u) = 0x8Au;
    IA_U32(0x8020E2E4u) = 0xAA55u;
    IA_U32(IOASIC27_STATUS) &= ~2u;
    (void)ioasic27_guest_call(IOASIC27_DCS_CALLBACK,
                              (const uint64_t[4]){frame + 0x10u, 2u, IOASIC27_DCS_REPLY, 0u}, 0u);
    gdl_guest_frame_release();
    return 0u;
}
