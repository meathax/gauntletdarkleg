#include "gdl_runtime.h"
#include "recomp.h"
#include <string>

extern "C" {
#include "gdl_guest.h"
}

namespace {
recomp_context *guts_context(const char *operation, uint32_t reg = 0u)
{
    recomp_context *ctx = gdl_active_context();
    if (!ctx)
        throw gdl::Stop("guts_core", std::string(operation) + " without an active guest context", 0, reg);
    return ctx;
}
}

// The common reader lives in decomp_link.cpp, where the C-entry and returned
// tail views are scoped together. Keep this TU's CACHE/SYNC providers linked.
extern "C" void gdl_guest_cache_op(uint32_t op, uint32_t address, uint32_t guest_pc)
{
    recomp_context *ctx = guts_context("gdl_guest_cache_op", address);
    gdl_cache(ctx, op, address, guest_pc);
}

extern "C" void gdl_guest_sync(uint32_t guest_pc)
{
    recomp_context *ctx = guts_context("gdl_guest_sync", guest_pc);
    gdl_sync(ctx, guest_pc);
}
