#include "os/startup_nile.h"
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define NILE_BASE 0xBFA00000u

static uint64_t nile_sign_extend(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t nile_read_register(uint32_t offset, gaddr pc, unsigned delay_slot)
{
    const gaddr address = NILE_BASE + offset;
    gdl_guest_gpr_out_set(1u, nile_sign_extend(NILE_BASE));
    gdl_guest_gpr_out_set(5u, nile_sign_extend(address));
    return gdl_guest_bus_read_at(pc, delay_slot, address, 8u);
}

static uint64_t nile_copy_previous(uint64_t output, uint64_t previous, gaddr store_pc)
{
    if (output) {
        gdl_guest_gpr_out_set(2u, previous);
        gdl_guest_bus_write_at(store_pc, 0u, (gaddr)output, 4u, previous);
        previous >>= 32;
        gdl_guest_gpr_out_set(2u, previous);
        gdl_guest_bus_write_at(store_pc + 8u, 0u, (gaddr)output + 4u, 4u, previous);
    }
    return previous;
}

/* 80010744. LD is in the branch delay slot and runs even for a null output. */
uint64_t startup_nile_read(uint64_t output, uint32_t offset)
{
    return nile_copy_previous(output, nile_read_register(offset, 0x80010750u, 1u), 0x80010754u);
}

/* 80010704. Read both source words before changing the register or output. */
uint64_t startup_nile_exchange(uint64_t output, uint32_t offset, uint32_t input)
{
    uint64_t previous = nile_read_register(offset, 0x8001070Cu, 0u);
    gdl_guest_gpr_out_set(2u, previous);
    uint32_t low = (uint32_t)gdl_guest_bus_read_at(0x80010710u, 0u, input, 4u);
    gdl_guest_gpr_out_set(8u, nile_sign_extend(low));
    uint64_t replacement = gdl_guest_bus_read_at(0x80010714u, 0u, input + 4u, 4u) << 32 | low;
    gdl_guest_gpr_out_set(8u, low);
    gdl_guest_gpr_out_set(9u, replacement);
    gdl_guest_bus_write_at(0x8001072Cu, 1u, NILE_BASE + offset, 8u, replacement);
    return nile_copy_previous(output, previous, 0x80010730u);
}

/* 80010768. Replace one word of the aligned register using a single LD/SD pair. */
uint64_t startup_nile_exchange_word(uint64_t offset, uint32_t value)
{
    uint32_t address = NILE_BASE + ((uint32_t)offset & ~7u);
    unsigned shift = (offset & 4u) ? 32u : 0u;
    uint64_t field = (uint64_t)value << shift;
    uint64_t keep = ~(UINT64_C(0xFFFFFFFF) << shift);
    gdl_guest_gpr_out_set(1u, nile_sign_extend(NILE_BASE));
    gdl_guest_gpr_out_set(2u, offset & ~UINT64_C(7));
    gdl_guest_gpr_out_set(3u, nile_sign_extend(address));
    gdl_guest_gpr_out_set(5u, field);
    gdl_guest_gpr_out_set(8u, keep);
    uint64_t previous = gdl_guest_bus_read_at(0x800107A0u, 0u, address, 8u);
    uint64_t replacement = (previous & keep) | field;
    gdl_guest_gpr_out_set(2u, previous);
    gdl_guest_gpr_out_set(9u, replacement);
    gdl_guest_bus_write_at(0x800107ACu, 0u, address, 8u, replacement);
    gdl_guest_gpr_out_set(8u, offset & 4u);
    return previous >> shift;
}
