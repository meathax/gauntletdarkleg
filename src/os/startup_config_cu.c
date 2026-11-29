#include "os/startup_cp0.h"
#include "gdl_guest.h"

static uint64_t startup_cu_sx32(uint32_t x)
{
    return (uint64_t)(int64_t)(int32_t)x;
}

/* 0x80010FCC (tail 0x8001105C..0x80011080 runs uncached): clear the CP0
 * Config bit 3 and return its old value.  Nothing happens when Config bit 31
 * is set.  Otherwise, with Status.IE masked, the caches are written back
 * (0x800C8864), Config is rewritten and the cache state re-initialised
 * (0x800C8778); both routines and the Config write run through the uncached
 * KSEG1 aliases, since the cache mode changes underneath them.  The original
 * keeps its return address in A2 and returns with JR A2, leaving RA at the
 * second JALR's return PC.
 * The set/clear selector in T8 is always 0 here (A0 is cleared first), so the
 * set branch (0x80011038) is never taken. */
uint64_t startup_config_cu_clear(void)
{
    const uint64_t at_hi = startup_cu_sx32(0x80000000u);
    const uint64_t config = startup_cu_sx32(gdl_guest_cp0_read32(16u));
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    gdl_guest_gpr_out_set(4u, 0u);
    gdl_guest_gpr_out_set(5u, config & at_hi);
    if ((config & at_hi) != 0u) {
        gdl_guest_gpr_out_set(1u, at_hi);
        static const unsigned untouched[] = { 3u, 6u, 7u, 24u, 31u };
        for (unsigned k = 0u; k < 5u; ++k)
            gdl_guest_gpr_out_set(untouched[k], gdl_guest_gpr_read64(untouched[k]));
        return 0u;
    }

    const uint64_t status = startup_cu_sx32(gdl_guest_cp0_read32(12u));
    gdl_guest_cp0_write32(12u, (uint32_t)status & ~1u);
    const gaddr sp = gdl_guest_frame(0u);
    gdl_guest_regs regs = { 0 };
    regs.a64[0] = 0u;
    regs.a64[1] = config & at_hi;
    regs.a64[2] = entry_ra;
    regs.a64[3] = status;
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    const uint64_t flush = startup_cu_sx32(0xA00C8864u);  /* guts_core_flush_all_caches, uncached */
    gdl_guest_call_at((gaddr)flush, &regs, flush, 0x80011020u, sp);

    const uint64_t config2 = startup_cu_sx32(gdl_guest_cp0_read32(16u));
    const uint64_t cleared = ~UINT64_C(8) & config2;
    const uint64_t old_bit = config2 & 8u;
    gdl_guest_cp0_write32(16u, (uint32_t)cleared);
    const uint64_t init = startup_cu_sx32(0xA00C8778u);   /* cache re-initialisation, uncached */
    /* After this call the raw code reads its live A2, A3 and T8 again; AT and
     * V1 stay as the routine left them. */
    gdl_guest_call_state after;
    regs.return_state = &after;
    (void)cleared; /* V1 = new Config; the routine overwrites it */
    gdl_guest_call_at((gaddr)init, &regs, init, 0xA0011078u, sp);
    gdl_guest_frame_release();

    gdl_guest_cp0_write32(12u, (uint32_t)after.gpr[7]);
    gdl_guest_gpr_out_set(1u, after.gpr[1]);
    gdl_guest_gpr_out_set(3u, after.gpr[3]);
    for (unsigned k = 0u; k < 4u; ++k)
        gdl_guest_gpr_out_set(4u + k, after.gpr[4u + k]);
    gdl_guest_gpr_out_set(24u, old_bit); /* the cache routine leaves T8 alone */
    gdl_guest_gpr_out_set(31u, startup_cu_sx32(0xA0011078u));
    return old_bit;
}
