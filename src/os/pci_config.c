#include "pci.h"
#include "engine/gdl_engine.h"

static uint64_t pci_config_call(gaddr function, uint64_t a0, uint32_t a1, gaddr a2)
{
    gdl_guest_regs regs = {0};
    regs.a64_mask = 1;
    regs.a64[0] = a0;
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

/* 0x800F7330. Save bridge windows, access one PCI word, then restore them. */
uint64_t pci_config_access(uint64_t slot, uint64_t reg, uint64_t value, uint64_t write)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50u);
    uint64_t result = UINT64_MAX;
    if ((uint32_t)((uint32_t)slot - 1u) < 5u) {
        uint64_t old_status = pci_config_call(0x800111C8u, 0x7F00u, 0, 0);
        pci_config_call(0x80010744u, (uint64_t)(int64_t)(int32_t)(frame + 0x18u), 0xF8u, 0);
        pci_config_call(0x80010744u, (uint64_t)(int64_t)(int32_t)(frame + 0x20u), 0xE0u, 0);
        GVAR(uint32_t, frame + 0x28u) = GVAR(uint32_t, frame + 0x20u);
        GVAR(uint32_t, frame + 0x2Cu) = GVAR(uint32_t, frame + 0x24u);
        GVAR(uint8_t, frame + 0x2Au) = 0xFFu;
        pci_config_call(0x80010704u, 0, 0xE0u, frame + 0x28u);
        GVAR(uint32_t, frame + 0x10u) = 0x1Au;
        GVAR(uint32_t, frame + 0x14u) = 0;
        pci_config_call(0x80010704u, 0, 0xF8u, frame + 0x10u);
        gaddr address = 0xA8000000u | ((uint32_t)reg & 0x3Fu) * 4u |
                        ((1u << (slot & 31u)) & 0x3Fu) << 21;
        pci_config_call(0x80010768u, 0xB8u, 0, 0);
        result = value;
        if (write)
            gdl_hw_write32(address, (uint32_t)value);
        else
            result = (uint64_t)(int64_t)(int32_t)gdl_hw_read32(address);
        pci_config_call(0x80010744u, (uint64_t)(int64_t)(int32_t)(frame + 0x28u), 0xE0u, 0);
        if (GVAR(uint8_t, frame + 0x2Cu) >> 5) {
            result = UINT64_MAX;
            pci_config_call(0x80010768u, 0xB8u, 0, 0);
            gdl_hw_write32(0xBFA000A0u, 0x8000u);
        }
        pci_config_call(0x80010704u, 0, 0xE0u, frame + 0x20u);
        pci_config_call(0x80010704u, 0, 0xF8u, frame + 0x18u);
        pci_config_call(0x800111C8u, old_status, 0, 0);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800F74D8. Read mode clears both unused data and the write selector. */
uint64_t pci_config_read(uint64_t slot, uint64_t reg)
{
    (void)gdl_guest_frame(0x18u);
    uint64_t result = pci_config_access(slot, reg, 0, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F74F8. Write mode preserves the caller's full result register value. */
uint64_t pci_config_write(uint64_t slot, uint64_t reg, uint64_t value)
{
    (void)gdl_guest_frame(0x18u);
    uint64_t result = pci_config_access(slot, reg, value, 1);
    gdl_guest_frame_release();
    return result;
}

static uint64_t pci_config_transfer_call(gaddr function, uint32_t return_pc,
                                         uint64_t entry_r2, gaddr frame,
                                         uint64_t live_a[4], uint64_t *s0,
                                         uint64_t *s1)
{
    gdl_guest_regs regs = {0};
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    for (unsigned k = 0; k < 4; ++k)
        regs.a64[k] = live_a[k];
    regs.use_s0_64 = 1u;
    regs.s0_64 = *s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = *s1;
    gdl_guest_call_at(function, &regs, entry_r2, return_pc, frame);
    for (unsigned k = 0; k < 4; ++k)
        live_a[k] = regs.a64[k];
    *s0 = regs.s0_64;
    *s1 = regs.s1_64;
    return regs.v0_64;
}

static uint64_t pci_sign_extend_word(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

/* 0x800F7854. Transfer 1-4 config bytes through the aligned PCI word path. */
uint64_t pci_config_transfer(uint64_t write_enable, uint64_t length,
                             uint64_t slot, uint64_t byte_address)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x30u);
    uint64_t data = pci_sign_extend_word(GVAR(uint32_t, frame + 0x40u));
    const uint64_t entry_r2 = gdl_guest_entry_r2();
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t entry_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t entry_ra = gdl_guest_gpr_read64(31u);
    const uint32_t address_word = (uint32_t)byte_address;
    uint32_t register_word = address_word >> 2;
    if (address_word & 0x80000000u)
        register_word |= 0xC0000000u;
    const uint64_t reg = pci_sign_extend_word(register_word);
    const uint32_t byte_offset = address_word & 3u;
    uint64_t live_a[4] = { slot, reg, slot, byte_address };
    uint64_t s0 = data;
    uint64_t s1 = length;
    uint64_t result;

    if (write_enable != 0u) {
        const uint64_t word = pci_config_transfer_call(
            0x800F74D8u, 0x800F788Cu, entry_r2, frame, live_a, &s0, &s1);
        GVAR(uint32_t, frame + 0x10u) = (uint32_t)word;
        if ((int64_t)s1 < 4) {
            gaddr bytes = frame + 0x10u + byte_offset;
            for (int64_t i = 0; i < (int64_t)s1; ++i) {
                GVAR(uint8_t, bytes + (uint32_t)i) = (uint8_t)s0;
                s0 = (uint32_t)s0 >> 8;
            }
            data = pci_sign_extend_word(GVAR(uint32_t, frame + 0x10u));
        } else {
            data = s0;
        }
        live_a[0] = slot;
        live_a[1] = reg;
        live_a[2] = data;
        result = pci_config_transfer_call(
            0x800F74F8u, 0x800F78D8u,
            (int64_t)s1 <= 0 ? pci_sign_extend_word(frame + 0x10u) : 0u,
            frame, live_a, &s0, &s1);
        live_a[0] = 0u; /* raw JAL delay slot */
        result = 0u;    /* raw return moves a0 to v0 */
    } else {
        result = pci_config_transfer_call(
            0x800F74D8u, 0x800F78ECu, entry_r2, frame, live_a, &s0, &s1);
        GVAR(uint32_t, frame + 0x10u) = (uint32_t)result;
        if ((int64_t)s1 < 4) {
            const gaddr bytes = frame + 0x10u + byte_offset;
            uint64_t assembled = 0u;
            live_a[1] = 0u;
            live_a[0] = 0u;
            for (int64_t i = 0; i < (int64_t)s1; ++i) {
                assembled = (uint32_t)(assembled << 8) |
                            GVAR(uint8_t, bytes + (uint32_t)i);
                live_a[0] = assembled;
                live_a[1] = (uint64_t)(i + 1);
            }
            result = assembled;
        } else {
            live_a[0] = result;
        }
    }

    for (unsigned k = 0; k < 4; ++k)
        gdl_guest_gpr_out_set(4u + k, live_a[k]);
    gdl_guest_gpr_out_set(16u, pci_sign_extend_word((uint32_t)entry_s0));
    gdl_guest_gpr_out_set(17u, pci_sign_extend_word((uint32_t)entry_s1));
    gdl_guest_gpr_out_set(18u, pci_sign_extend_word((uint32_t)entry_s2));
    gdl_guest_gpr_out_set(19u, pci_sign_extend_word((uint32_t)entry_s3));
    gdl_guest_gpr_out_set(31u, pci_sign_extend_word((uint32_t)entry_ra));
    gdl_guest_frame_release();
    return result;
}
