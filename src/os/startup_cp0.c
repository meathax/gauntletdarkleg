#include "os/startup_cp0.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

/* 0x80010FBC: read the low Count word with MFC0 sign extension. */
int64_t startup_count(void)
{
    return (int32_t)gdl_guest_cp0_read32(9u);
}

/* Cache tail jumps retain the caller's stack, RA and live r2. */
static uint64_t startup_cache_tail(gaddr target, uint64_t a0, uint64_t a1,
                                   uint64_t a2, uint64_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = a0; regs.a64[1] = a1;
    regs.a64[2] = a2; regs.a64[3] = a3;
    regs.a64_mask = 0x0Fu;
    gdl_guest_tailcall(target, &regs);
    const uint32_t outputs = 0x0300FF76u;
    for (unsigned k = 1u; k < 32u; ++k)
        if (outputs & (UINT32_C(1) << k))
            gdl_guest_gpr_out_set(k, gdl_guest_gpr_read64(k));
    return regs.v0_64;
}

/* 0x80011F40: tail-dispatch the writeback/invalidate cache range entry. */
uint64_t startup_cache_writeback_invalidate(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    return startup_cache_tail(0x800C8B00u, a0, a1, a2, a3);
}

/* 0x80011F48: tail-dispatch the alternate cache invalidation range entry. */
uint64_t startup_cache_invalidate(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    return startup_cache_tail(0x800C8B08u, a0, a1, a2, a3);
}

/* 0x800110C4 */
int64_t startup_cause(void)
{
    return (int32_t)gdl_guest_cp0_read32(13u);
}

/* 0x800110D4 */
int64_t startup_exchange_cause(uint32_t value)
{
    uint32_t previous = gdl_guest_cp0_read32(13u);
    gdl_guest_cp0_write32(13u, value);
    return (int32_t)previous;
}

/* 0x80011158 */
int64_t startup_config(void)
{
    return (int32_t)gdl_guest_cp0_read32(16u);
}

/* 0x80011198 */
int64_t startup_status(void)
{
    return (int32_t)gdl_guest_cp0_read32(12u);
}

/* 0x800111A8 */
int64_t startup_processor_id(void)
{
    return (int32_t)gdl_guest_cp0_read32(15u);
}

/* 0x800111C8: tail-dispatch the optional OS hook with live a0..a3. */
uint64_t startup_set_status(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    const gaddr hook = GVAR(gaddr, 0x8015AEBCu);
    if (hook != 0u) {
        gdl_guest_regs regs = { 0 };
        regs.a64[0] = a0;
        regs.a64[1] = a1;
        regs.a64[2] = a2;
        regs.a64[3] = a3;
        regs.a64_mask = 0x0Fu;
        gdl_guest_tailcall(hook, &regs);
        return regs.v0_64;
    }

    const uint32_t previous = gdl_guest_cp0_read32(12u);
    const uint32_t next = ((uint32_t)a0 & 0xFF07u) | (previous & ~0xFF07u);
    gdl_guest_cp0_write32(12u, next);
    return (uint64_t)(int64_t)(int32_t)previous;
}

/* 0x80011F58: reset board devices with Status IE masked, then restore Status. */
void startup_80011f58(void)
{
    const uint32_t status = gdl_guest_cp0_read32(12u);
    gdl_guest_cp0_write32(12u, status & ~1u);

    gdl_hw_write8(0xA4206000u, 0u);
    gdl_hw_write8(0xA4607FF7u, 0u);
    gdl_hw_write8(0xA4200000u, 0u);
    gdl_hw_write8(0xA4201000u, 0u);
    gdl_hw_write8(0xA4800003u, 0u);
    gdl_hw_write64(0xBFA00088u, 0u);
    gdl_hw_write32(0xBFA000A0u, UINT32_MAX);

    gdl_guest_cp0_write32(12u, status);
    /* LUI/MFC0/AND results remain visible to the original caller. */
    gdl_guest_gpr_out_set(1u, (uint64_t)(int64_t)(int32_t)0xBFA00000u);
    gdl_guest_gpr_out_set(2u, UINT64_MAX);
    gdl_guest_gpr_out_set(4u, (uint64_t)(int64_t)(int32_t)status);
    gdl_guest_gpr_out_set(5u, (uint64_t)(int64_t)(int32_t)(status & ~1u));
}

