#include "engine/gdl_engine.h"

#include <stdint.h>

/*
 * 0x800F7F04: dispatch the five PCI interrupt classes.
 *
 * The captured r2 is intentionally returned in full. The raw routine's last
 * branch leaves sign-extended 0x80220000 when bit 3 is not dispatched; a
 * missing final handler returns the updated mask word; a live final handler
 * returns its full r2. Earlier callback results are overwritten by later raw
 * dispatch logic.
 */
uint64_t pci_irq_registered_dispatch(uint64_t entry_a0,
                                     uint64_t entry_a1,
                                     uint64_t entry_a2,
                                     uint64_t entry_a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)entry_a0; /* raw LUI/ORI replaces a0 before any callback */
    (void)gdl_guest_frame(0x18u);

    uint16_t status = gdl_hw_read16(0xA4A00004u);
    uint16_t enabled = gdl_hw_read16(0xA4A00006u);
    uint32_t pending = (uint32_t)(status & enabled);

    gdl_guest_regs regs = { 0 };
    regs.a64[0] = UINT64_C(0xFFFFFFFFA4A00006);
    regs.a64[1] = entry_a1;
    regs.a64[2] = entry_a2;
    regs.a64[3] = entry_a3;
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;

    uint64_t result = UINT64_C(0xFFFFFFFF80220000);

    if ((pending & 0x2001u) == 0x2001u) {
        gaddr callback = GVAR(uint32_t, 0x8021D370u);
        if (callback) {
            gdl_guest_call(callback, &regs);
        } else {
            uint16_t current = gdl_hw_read16(0xA4A00006u);
            current = (uint16_t)(current & 0xDFFFu);
            gdl_hw_write16(0xA4A00006u, current);
        }
    }

    if ((pending & 0x1001u) == 0x1001u) {
        gaddr callback = GVAR(uint32_t, 0x8021D39Cu);
        if (callback) {
            gdl_guest_call(callback, &regs);
        } else {
            uint16_t current = gdl_hw_read16(0xA4A00006u);
            current = (uint16_t)(current & 0xEFFFu);
            gdl_hw_write16(0xA4A00006u, current);
        }
    }

    if ((pending & 0x0041u) == 0x0041u) {
        gaddr callback = GVAR(uint32_t, 0x8021D3B0u);
        if (callback) {
            gdl_guest_call(callback, &regs);
        } else {
            uint16_t current = gdl_hw_read16(0xA4A00006u);
            current = (uint16_t)(current & 0xFFBFu);
            gdl_hw_write16(0xA4A00006u, current);
        }
    }

    if ((pending & 0x0081u) == 0x0081u) {
        gaddr callback = GVAR(uint32_t, 0x8021D36Cu);
        if (callback) {
            gdl_guest_call(callback, &regs);
        } else {
            uint16_t current = gdl_hw_read16(0xA4A00006u);
            current = (uint16_t)(current & 0xFF7Fu);
            gdl_hw_write16(0xA4A00006u, current);
        }
    }

    if ((pending & 0x0009u) == 0x0009u) {
        gaddr callback = GVAR(uint32_t, 0x8021D364u);
        if (callback) {
            gdl_guest_call(callback, &regs);
            result = regs.v0_64;
        } else {
            uint16_t current = gdl_hw_read16(0xA4A00006u);
            current = (uint16_t)(current & 0xFFF7u);
            gdl_hw_write16(0xA4A00006u, current);
            result = (uint64_t)current;
        }
    }

    gdl_guest_frame_release();
    return result;
}
