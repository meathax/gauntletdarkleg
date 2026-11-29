#include "ide.h"
#include "fsys/qio_sx.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"

static int ide_f3174_is_io(gaddr address)
{
    const uint32_t physical = address & 0x1FFFFFFFu;
    return physical >= 0x04000000u && physical < 0x05000000u;
}

static void ide_f3174_write8(gaddr address, uint8_t value)
{
    if (ide_f3174_is_io(address))
        gdl_hw_write8(address, value);
    else
        GVAR(uint8_t, address) = value;
}

static void ide_f3174_write32(gaddr address, uint32_t value)
{
    if (ide_f3174_is_io(address))
        gdl_hw_write32(address, value);
    else
        GVAR(uint32_t, address) = value;
}

static uint8_t ide_f3174_read_device7(gaddr registers)
{
    const gaddr address = registers + 7u;
    /* Mapped RCP I/O must remain an observable byte transaction. */
    if (ide_f3174_is_io(address))
        return gdl_hw_read8(address);
    return GVAR(uint8_t, address);
}

/* 0x800F3174 builds the bounded IDE DMA descriptor chain and issues taskfile commands. */
uint64_t ide_800f3174(gaddr controller, gaddr request)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    (void)gdl_guest_frame(0x28u);
    const uint32_t transfer_flags = GVAR(uint32_t, request + 0x20u);
    const gaddr cached_status = GVAR(gaddr, controller + 0x74u);

    gaddr transfer = 0u;
    if ((transfer_flags & 1u) != 0u) {
        transfer = GVAR(gaddr, controller + 0x80u);
        if (GVAR(uint32_t, request + 0x2Cu) != 0u)
            (void)qio_call4(0x80011F40u, transfer,
                              GVAR(uint32_t, request + 0x10u), 0u, 0u);
    } else {
        transfer = GVAR(gaddr, request + 0x0Cu);
    }

    int32_t remaining = GVAR(int32_t, request + 0x10u);
    gaddr descriptor = GVAR(gaddr, controller + 0x70u);
    uint32_t chunks = 0u;
    while (remaining > 0 && chunks < 6u) {
        uint32_t bytes = remaining > (int32_t)0xFE00u
            ? 0xFE00u : (uint32_t)remaining;
        const uint32_t end = transfer + bytes;
        if ((transfer & 0xFFFF0000u) != (end & 0xFFFF0000u))
            bytes = 0x10000u - (transfer & 0xFFFFu);

        GVAR(uint32_t, descriptor) = transfer & 0x1FFFFFFFu;
        GVAR(uint32_t, descriptor + 4u) = bytes & 0xFFFFu;
        transfer += bytes;
        remaining -= (int32_t)bytes;
        descriptor += 8u;
        chunks++;
    }
    GVAR(uint32_t, descriptor - 4u) |= 0x80000000u;

    ide_f3174_write8(cached_status, 0u);
    ide_f3174_write8(cached_status + 2u, 0x66u);
    if (GVAR(uint32_t, request + 0x2Cu) == 0u)
        ide_f3174_write8(cached_status, 8u);
    ide_f3174_write32(cached_status + 4u,
        GVAR(gaddr, controller + 0x70u) & 0x1FFFFFFFu);

    const gaddr registers = GVAR(gaddr, controller);
    const uint32_t command_word = GVAR(uint32_t, controller + 0x88u);
    (void)ide_f3174_read_device7(registers);
    GVAR(uint32_t, controller + 0x84u) = 1u;

    uint64_t result = 0u;
    const uint32_t first_command = (command_word | 0x40u) |
        (GVAR(uint8_t, request + 0x27u) & 0x0Fu);
    result |= ide_800f2e3c(controller, 6u, (uint8_t)first_command);
    result |= ide_800f2e3c(controller, 5u, GVAR(uint8_t, request + 0x26u));
    result |= ide_800f2e3c(controller, 4u, GVAR(uint8_t, request + 0x25u));
    result |= ide_800f2e3c(controller, 3u, GVAR(uint8_t, request + 0x24u));

    int32_t command_bytes = GVAR(int32_t, request + 0x10u);
    const int32_t sectors = command_bytes / 512;
    result |= ide_800f2e3c(controller, 2u, (uint8_t)sectors);

    if (GVAR(uint32_t, request + 0x2Cu) != 0u)
        ide_f3174_write8(cached_status, 1u);
    else
        ide_f3174_write8(cached_status, 9u);

    (void)ide_f3174_read_device7(GVAR(gaddr, controller));
    const uint8_t latch_value = gdl_hw_read8(0xA4204000u);
    gdl_hw_write8(0xA4204000u, (uint8_t)(latch_value & (uint8_t)~4u));

    const uint8_t final_command = GVAR(uint32_t, request + 0x2Cu) != 0u
        ? 0xCAu : 0xC8u;
    result |= ide_800f2e3c(controller, 7u, final_command);
    gdl_guest_frame_release();
    return result;
}
