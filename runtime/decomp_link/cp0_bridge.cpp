#include "gdl_runtime.h"
#include <string>

extern "C" {
#include "gdl_guest.h"
}

namespace {
recomp_context *cp0_context(uint32_t reg, const char *operation)
{
    recomp_context *ctx = gdl_active_context();
    if (!ctx) {
        throw gdl::Stop("decomp_link", std::string(operation) + " without an active guest context", 0, reg);
    }
    if (reg >= 32u) {
        throw gdl::Stop("decomp_link", std::string(operation) + " CP0 register is outside 0..31", ctx->pc, reg);
    }
    return ctx;
}
}

extern "C" uint32_t gdl_guest_cp0_read32(uint32_t reg)
{
    recomp_context *ctx = cp0_context(reg, "gdl_guest_cp0_read32");
    return static_cast<uint32_t>(gdl_cp0_read(ctx, reg, 0));
}

extern "C" void gdl_guest_cp0_write32(uint32_t reg, uint32_t value)
{
    recomp_context *ctx = cp0_context(reg, "gdl_guest_cp0_write32");
    gdl_cp0_write(ctx, reg, 0, value);
}

/* TLBP against the live context's 48-entry R5000 TLB (runtime gdl_tlb op 8):
 * Index = matching entry, or 0x80000000 when EntryHi matches none. */
extern "C" void gdl_guest_tlb_probe(void)
{
    recomp_context *ctx = cp0_context(0u, "gdl_guest_tlb_probe");
    gdl_tlb(ctx, 8u, ctx->pc);
}

/* TLBR of the entry named by Index (runtime gdl_tlb op 1).  A failed probe
 * (Index.P set) reads nothing and returns 0; an index outside the 48-entry
 * array stops the runtime exactly as the raw TLBR does. */
extern "C" int gdl_guest_tlb_read(void)
{
    recomp_context *ctx = cp0_context(0u, "gdl_guest_tlb_read");
    if (static_cast<uint32_t>(gdl_cp0_read(ctx, 0u, 0)) & 0x80000000u)
        return 0;
    gdl_tlb(ctx, 1u, ctx->pc);
    return 1;
}
