#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "engine/gdl_engine.h"

/* 0x800F52C8: issue ATA IDENTIFY and copy the 512-byte response. */
uint64_t ide_800f52c8(gaddr controller, gaddr output)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    (void)gdl_guest_frame(0x30u);

    if (ide_800f507c(controller) != 0u) {
        gdl_guest_frame_release();
        return 1u;
    }

    gaddr register_base = GVAR(gaddr, controller);
    uint8_t latch = gdl_hw_read8(0xA4204000u);
    gdl_hw_write8(0xA4204000u, (uint8_t)(latch & 0xFBu));
    (void)ide_800f2e3c(controller, 7u, 0xECu);

    uint32_t start_tick = GVAR(uint32_t, 0x8021D294u);
    uint32_t elapsed = 0u;
    gaddr status_register = GVAR(gaddr, controller + 4u);
    uint8_t status = gdl_hw_read8(status_register);
    while ((status & 8u) == 0u) {
        uint32_t now = GVAR(uint32_t, 0x8021D294u);
        elapsed = now - start_tick;
        if (elapsed >= 0x78u)
            break;
        uint32_t retry_tick = GVAR(uint32_t, 0x8021D294u);
        if ((retry_tick & 0x0Fu) == 0u)
            gdl_hw_write8(0xA4207000u, 0u);
        status = gdl_hw_read8(status_register);
    }

    if (elapsed < 0x78u) {
        (void)gdl_hw_read8(register_base + 7u);
        (void)ide_800f50fc(controller, output, 1);

        for (uint32_t offset = 0u; offset < 0x14u; offset += 2u) {
            uint8_t first = GVAR(uint8_t, output + 0x14u + offset);
            uint8_t second = GVAR(uint8_t, output + 0x15u + offset);
            GVAR(uint8_t, output + 0x14u + offset) = second;
            GVAR(uint8_t, output + 0x15u + offset) = first;
        }
        for (uint32_t offset = 0u; offset < 0x28u; offset += 2u) {
            uint8_t first = GVAR(uint8_t, output + 0x36u + offset);
            uint8_t second = GVAR(uint8_t, output + 0x37u + offset);
            GVAR(uint8_t, output + 0x36u + offset) = second;
            GVAR(uint8_t, output + 0x37u + offset) = first;
        }
    }

    gaddr final_status_register = GVAR(gaddr, controller + 4u);
    uint32_t final_status = gdl_hw_read8(final_status_register);
    uint64_t result = (final_status & 1u) != 0u ? 1u : 0u;
    latch = gdl_hw_read8(0xA4204000u);
    gdl_hw_write8(0xA4204000u, (uint8_t)(latch | 4u));

    gdl_guest_frame_release();
    return result;
}
