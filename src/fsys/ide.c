#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "gdl_guest.h"
#include "engine/gdl_engine.h"
#include "game/game_main.h"  /* gdl_guest_idle */

#ifndef IDE_FN_SERIAL_SETUP
#define IDE_FN_SERIAL_SETUP 0x800C9A10u
#endif
#ifndef IDE_FN_DELAY
#define IDE_FN_DELAY 0x800DD944u
#endif

/* 0x800F507C wait for the ATA status register to leave its busy/error sentinels. */
uint64_t ide_800f507c(gaddr controller)
{
    gaddr status_register = GVAR(gaddr, controller + 4u);
    uint32_t start_tick = GVAR(uint32_t, 0x8021D294u);
    uint8_t status_value = gdl_hw_read8(status_register);

    while (status_value == 0xFFu || status_value == 0u) {
        gdl_guest_idle();
        if ((GVAR(uint32_t, 0x8021D294u) & 0xFu) != 0u)
            gdl_hw_write8(0xA4207000u, 0u);
        uint32_t elapsed_tick = GVAR(uint32_t, 0x8021D294u);
        if ((uint32_t)(elapsed_tick - start_tick) >= 0x12Cu)
            return 1u;
        status_register = GVAR(gaddr, controller + 4u);
        status_value = gdl_hw_read8(status_register);
    }
    return 0u;
}

/* 0x800F50FC read sectors from the fixed ATA data register into guest RAM. */
uint64_t ide_800f50fc(gaddr controller, gaddr output, int32_t sectors)
{
    gaddr data_register = GVAR(gaddr, controller);
    int32_t groups = (int32_t)((uint32_t)sectors << 3);
    if (groups > 0) {
        for (int32_t group = 0; group < groups; ++group) {
            for (uint32_t word = 0; word < 16u; ++word) {
                uint32_t value = gdl_hw_read32(data_register);
                GVAR(uint32_t, output + ((uint32_t)group * 16u + word) * 4u) = value;
            }
        }
    }
    return 0u;
}

/* 0x800F51E0 write sectors to the fixed ATA data register from guest RAM. */
uint64_t ide_800f51e0(gaddr controller, gaddr input, int32_t sectors)
{
    gaddr data_register = GVAR(gaddr, controller);
    int32_t groups = (int32_t)((uint32_t)sectors << 3);
    if (groups > 0) {
        for (int32_t group = 0; group < groups; ++group) {
            for (uint32_t word = 0; word < 16u; ++word)
                gdl_hw_write32(data_register,
                    GVAR(uint32_t, input + ((uint32_t)group * 16u + word) * 4u));
        }
    }
    return 0u;
}


/* 0x800F69A4 initialize the IDE serial controller's command table. */
void ide_800f69a4(void)
{
    (void)qio_call4(IDE_FN_SERIAL_SETUP, 0x8014F48Cu, 8u, 0u, 0u);
}

/* 0x800F69D0 send a four-bit command and wait for its matching response. */
uint64_t ide_800f69d0(uint32_t command)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    const uint16_t expected_ack = (uint16_t)((command & 0xFu) | 0x80u);
    uint16_t status = 0;

    gdl_hw_write16(0xA4A00000u, (uint16_t)((command & 0xFu) | 0x10u));
    for (unsigned i = 0; i < 10u; ++i) {
        status = gdl_hw_read16(0xA4A00002u);
        if ((status & 0x100u) != 0)
            break;
        (void)qio_call4(IDE_FN_DELAY, 0u, 0u, 0u, 0u);
    }
    if ((status & 0x100u) == 0)
        return 0x81u;

    gdl_hw_write16(0xA4A00000u, 0u);
    if ((status & 0xFFu) != expected_ack)
        return 0x82u;

    for (unsigned i = 0; i < 10u; ++i) {
        status = gdl_hw_read16(0xA4A00002u);
        if ((status & 0x100u) == 0)
            return 0u;
        (void)qio_call4(IDE_FN_DELAY, 0u, 0u, 0u, 0u);
    }
    return 0x81u;
}

/* 0x800F6A98 receive one byte from the serial controller. */
uint64_t ide_800f6a98(gaddr value_out)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    uint16_t status = 0;

    gdl_hw_write16(0xA4A00000u, 0x10u);
    for (unsigned i = 0; i < 10u; ++i) {
        status = gdl_hw_read16(0xA4A00002u);
        if ((status & 0x100u) != 0) {
            GVAR(uint8_t, value_out) = (uint8_t)status;
            gdl_hw_write16(0xA4A00000u, 0u);
            for (unsigned j = 0; j < 10u; ++j) {
                status = gdl_hw_read16(0xA4A00002u);
                if ((status & 0x100u) == 0)
                    return 0u;
                (void)qio_call4(IDE_FN_DELAY, 0u, 0u, 0u, 0u);
            }
            return 0x81u;
        }
        (void)qio_call4(IDE_FN_DELAY, 0u, 0u, 0u, 0u);
    }
    return 0x81u;
}

/* 0x800F6B60 send one byte as two low-nibble-first serial commands. */
uint64_t ide_800f6b60(uint32_t value)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    if (ide_800f69d0(value & 0xFu) != 0)
        return 0x80u;
    return ide_800f69d0((value & 0xFFu) >> 4);
}

/* 0x800F6BA0 request and receive the sixteen-byte controller ID. */
uint64_t ide_800f6ba0(gaddr bytes_out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ide_800f69d0(1u) != 0)
        return 0x80u;

    gaddr frame = gdl_guest_frame(0x28u);
    gaddr value_out = frame + 0x10u;
    uint64_t result = 0u;
    for (uint32_t i = 0; i < 16u; ++i) {
        if (ide_800f6a98(value_out) != 0) {
            result = 0x80u;
            break;
        }
        GVAR(uint8_t, bytes_out + i) = GVAR(uint8_t, value_out);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800F6C10 send the seven-byte controller configuration. */
uint64_t ide_800f6c10(gaddr bytes)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    uint64_t status = ide_800f69d0(4u);
    if (status != 0)
        return status;
    for (uint32_t i = 0; i < 7u; ++i)
        (void)ide_800f6b60(GVAR(uint8_t, bytes + i));
    return 0u;
}

/* 0x800F6C7C read and apply the seven-byte device mask. */
uint64_t ide_800f6c7c(gaddr bytes_out)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    if (ide_800f69d0(2u) != 0 || ide_800f69d0(3u) != 0)
        return 0x80u;
    for (uint32_t i = 0; i < 7u; ++i) {
        if (ide_800f6a98(bytes_out + i) != 0)
            return 0x80u;
        GVAR(uint8_t, bytes_out + i) &= GVAR(uint8_t, 0x8014F4E0u + i);
    }
    return 0u;
}

/* 0x800F6D2C issue a two-nibble query and return its byte value. */
uint64_t ide_800f6d2c(uint32_t value, gaddr status_out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ide_800f69d0(6u) != 0 ||
        ide_800f69d0(value & 0xFu) != 0 ||
        ide_800f69d0((value & 0xF0u) >> 4) != 0 ||
        ide_800f6a98(status_out) != 0)
        return 0x80u;
    return 0u;
}

/* 0x800F6DA0 send a two-byte value to the serial controller. */
uint64_t ide_800f6da0(uint32_t value_a, uint32_t value_b)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    if (ide_800f69d0(5u) != 0 ||
        ide_800f69d0(value_a & 0xFu) != 0 ||
        ide_800f69d0((value_a & 0xF0u) >> 4) != 0 ||
        ide_800f69d0(value_b & 0xFu) != 0 ||
        ide_800f69d0((value_b & 0xF0u) >> 4) != 0)
        return 0x80u;
    return 0u;
}

/* 0x800F4E04 finish an IDE control request and release its open-file state. */
void ide_800f4e04(gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    gaddr fd = GVAR(gaddr, request + 0x0Cu);
    gaddr file = qio_call4(0x800E7FFCu, fd, 0u, 0u, 0u);
    gaddr state = GVAR(gaddr, file + 0x18u);
    GVAR(uint32_t, file + 4u) = 0u;
    GVAR(uint32_t, file + 8u) = 0u;
    gaddr device = GVAR(gaddr, state + 0x14u);
    uint32_t value = GVAR(uint32_t, device + 0xA0u);
    GVAR(uint32_t, file + 0x10u) = 0u;
    GVAR(uint32_t, file + 0x0Cu) = value;
    GVAR(uint32_t, request + 0x14u) = 0x3500u;
    GVAR(uint32_t, request + 0x18u) = GVAR(uint32_t, request + 0x0Cu);
    (void)qio_call4(0x800E7E14u, request, 0u, 0u, 0u);
}

/* 0x800F4EA0 release an asynchronous callback and complete its queued request. */
void ide_800f4ea0(gaddr callback)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    gaddr context = GVAR(gaddr, callback + 0x20u);
    GVAR(uint32_t, context + 0x18u) = GVAR(uint32_t, callback + 0x18u);
    (void)qio_call4(0x800E83D0u, callback, 0u, 0u, 0u);
    gaddr fd = GVAR(gaddr, context + 0x0Cu);
    gaddr file = qio_call4(0x800E7FFCu, fd, 0u, 0u, 0u);
    if (file != 0) {
        GVAR(uint32_t, file + 0x18u) = 0u;
        (void)qio_call4(0x800E8480u, file, 0u, 0u, 0u);
    }
    GVAR(uint32_t, context + 0x0Cu) = 0xFFFFFFFFu;
    GVAR(uint32_t, context + 0x14u) = 0x3500u;
    GVAR(uint32_t, context + 0x18u) = 0u;
    (void)qio_call4(0x800E7E14u, context, 0u, 0u, 0u);
}

/* Preserve the raw live argument registers across this caller's JALs. */
static uint32_t ide_4f0c_call_live(gaddr target, uint32_t a0,
                                   gdl_guest_regs *args)
{
    args->a[0] = a0;
    args->a64_mask = 0x0Eu;
    args->capture_a64 = 1u;
    qio_guest_call(target, args);
    return args->v0;
}

/* 0x800F4F0C obtains an IOQ, arms its request callback, or completes an OOM. */
uint32_t ide_800f4f0c(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    const uint32_t saved_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t saved_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t saved_s2 = (uint32_t)gdl_guest_gpr_read64(18u);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x14u) = saved_s1;
    GVAR(uint32_t, frame + 0x1Cu) = saved_ra;
    GVAR(uint32_t, frame + 0x18u) = saved_s2;
    GVAR(uint32_t, frame + 0x10u) = saved_s0;
    gdl_guest_regs args = { { 0u, 0u, 0u, 0u } };
    args.a64[1] = gdl_guest_gpr_read64(5u);
    args.a64[2] = gdl_guest_gpr_read64(6u);
    args.a64[3] = gdl_guest_gpr_read64(7u);

    const gaddr ioq = ide_4f0c_call_live(0x800E8288u, request, &args);
    if (ioq == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x3005u;
        (void)ide_4f0c_call_live(0x800E7E14u, request, &args);
        gdl_guest_frame_release();
        return 0u;
    }

    const uint32_t fd = GVAR(uint32_t, request + 0x0Cu);
    const gaddr file_record = ide_4f0c_call_live(0x800E7FFCu, fd, &args);
    const gaddr status_state = ide_4f0c_call_live(0x800111C8u, 0x7F00u, &args);
    const uint32_t flags = gdl_guest_load32_checked(0x800F4F60u, (uint64_t)file_record + 0x10u);
    GVAR(uint32_t, file_record + 0x10u) = flags | 1u;
    (void)ide_4f0c_call_live(0x800111C8u, status_state, &args);

    GVAR(gaddr, ioq + 0x1Cu) = 0x800F4EA0u;
    GVAR(gaddr, ioq + 0x20u) = request;
    const uint32_t callback_fd = GVAR(uint32_t, request + 0x0Cu);
    GVAR(uint32_t, ioq + 0x0Cu) = callback_fd;
    gdl_guest_regs arm_args = { { ioq, 0u, 0u, 0u } };
    arm_args.a64[1] = args.a64[1];
    arm_args.a64[2] = args.a64[2];
    arm_args.a64[3] = args.a64[3];
    arm_args.a64_mask = 0x0Eu;
    arm_args.use_callsite = 1u;
    arm_args.callsite_pc = 0x800F4F94u;
    arm_args.callsite_sp = frame;
    qio_guest_call(0x800F4DD0u, &arm_args);
    const uint32_t result = arm_args.v0;
    gdl_guest_frame_release();
    return result;
}

/* 0x800F4FAC fill a DMA descriptor from the IDE device's transfer limits. */
void ide_800f4fac(gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    GVAR(uint32_t, request + 0x14u) = 0x3500u;
    GVAR(uint32_t, request + 0x18u) = 0u;
    gaddr fd = GVAR(gaddr, request + 0x0Cu);
    gaddr file = qio_call4(0x800E7FFCu, fd, 0u, 0u, 0u);
    gaddr state = GVAR(gaddr, file + 0x18u);
    gaddr device = GVAR(gaddr, state + 0x14u);
    gaddr transfer = GVAR(gaddr, request + 0x54u);
    GVAR(uint32_t, transfer + 4u) = 0x6000u;
    uint32_t address = GVAR(uint32_t, device + 0xA0u);
    GVAR(uint32_t, transfer + 0x2Cu) = 0x200u;
    GVAR(uint32_t, transfer + 0x10u) = address;
    uint32_t address_after_transfer = GVAR(uint32_t, device + 0xA0u);
    GVAR(uint32_t, transfer + 0x30u) = address_after_transfer;
    uint32_t max_bytes = GVAR(uint32_t, device + 0x90u);
    if ((int32_t)max_bytes > 0xFFFF)
        max_bytes = 0xFFFFu;
    uint32_t flags = ((uint32_t)GVAR(uint8_t, device + 0x94u) << 8) |
                     GVAR(uint8_t, device + 0x98u);
    GVAR(uint32_t, transfer + 0x14u) = max_bytes;
    GVAR(uint16_t, transfer + 0x0Eu) = (uint16_t)flags;
    (void)qio_call4(0x800E7E14u, request, 0u, 0u, 0u);
}

/* 0x800F4DD0 Arm the close-request completion record and queue its callback. */
uint32_t ide_800f4dd0(gaddr request)
{
    gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr record = request + 0x30u;
    GVAR(gaddr, record + 8u) = 0x800F4C54u;
    GVAR(gaddr, record + 0xCu) = request;
    gdl_guest_regs queue_args = { { 0u, record, 0u, 0u } };
    queue_args.a64[2] = gdl_guest_gpr_read64(6u);
    queue_args.a64[3] = gdl_guest_gpr_read64(7u);
    queue_args.a64_mask = 0x0Cu;
    qio_guest_call(0x800DAA2Cu, &queue_args);
    gdl_guest_frame_release();
    return 0;
}

/* Shared body of 0x800F4E64 / 0x800F5040: both keep the raw 0x18-byte frame
 * (RA at sp+0x10) and leave the caller's A2/A3 live into the queue call. */
static uint32_t ide_queue_completion_callback(gaddr request, uint32_t value,
                                              gaddr callback)
{
    gaddr frame = gdl_guest_frame(0x18u);
    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(31u);
    gaddr record = request + 0x30u;
    GVAR(gaddr, record + 8u) = callback;
    GVAR(gaddr, record + 0xCu) = request;
    GVAR(uint32_t, request + 0x54u) = value;
    gdl_guest_regs queue_args = { { 0u, record, 0u, 0u } };
    queue_args.a64[2] = gdl_guest_gpr_read64(6u);
    queue_args.a64[3] = gdl_guest_gpr_read64(7u);
    queue_args.a64_mask = 0x0Cu;
    qio_guest_call(0x800DAA2Cu, &queue_args);
    gdl_guest_frame_release();
    return 0;
}

/* 0x800F4E64 Queue the file-close callback with the caller's completion value. */
uint32_t ide_800f4e64(gaddr request, uint32_t value)
{
    return ide_queue_completion_callback(request, value, 0x800F4E04u);
}

/* 0x800F5040 Queue the file-read callback with the caller's completion value. */
uint32_t ide_800f5040(gaddr request, uint32_t value)
{
    return ide_queue_completion_callback(request, value, 0x800F4FACu);
}

/* 0x800F5EBC Store the transfer interval and register its completion worker. */
void ide_800f5ebc(uint32_t start, uint32_t end)
{
    GVAR(uint32_t, 0x80214620u) = start;
    GVAR(uint32_t, 0x80214624u) = end;
    GVAR(gaddr, 0x8021D35Cu) = 0x800F5E18u;
}

/* 0x800F5EE0 Dispatch the active transfer interval to the timer service. */
/* 0x800F5E18 transfer-wait progress callback (installed at 0x8021D35C by
 * 0x800F5EBC): "Waiting for drive, sts=<status>, timeout=<count>" at the
 * saved text position.  The status is drawn highlighted (0x800) when both
 * busy bits 0x50 are set.  A1..A3 of each call are the registers the original
 * leaves live; only those it loads are set here. */
static uint32_t ide_5e18_call(gaddr target, gdl_guest_regs *args,
                              uint32_t return_pc, gaddr frame)
{
    args->a64_mask = 0x0Fu;
    args->capture_a64 = 1u;
    args->use_callsite = 1u;
    args->callsite_pc = return_pc;
    args->callsite_sp = frame;
    for (unsigned i = 0u; i < 4u; ++i)
        args->a[i] = (uint32_t)args->a64[i];
    qio_guest_call(target, args);
    return args->v0;
}

static uint64_t ide_5e18_sx(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

uint32_t ide_800f5e18(uint32_t unused, uint32_t timeout, uint32_t status)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    (void)unused;
    const uint32_t saved_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t saved_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0x20u);
    GVAR(uint32_t, frame + 0x14u) = saved_s1;
    GVAR(uint32_t, frame + 0x10u) = saved_s0;
    GVAR(uint32_t, frame + 0x18u) = saved_ra;

    gdl_guest_regs args = { { 0u, 0u, 0u, 0u } };
    args.a64[0] = ide_5e18_sx(GVAR(uint32_t, 0x80214624u));
    args.a64[1] = ide_5e18_sx(GVAR(uint32_t, 0x80214620u));
    args.a64[2] = ide_5e18_sx(0x8014F30Cu);           /* "Waiting for drive" */
    args.a64[3] = 0x1C00u;
    (void)ide_5e18_call(0x800DF8A8u, &args, 0x800F5E50u, frame);

    args.a64[0] = ide_5e18_sx(0x8014F320u);           /* ", sts=" */
    args.a64[1] = 0x1C00u;
    (void)ide_5e18_call(0x800DF4D4u, &args, 0x800F5E60u, frame);

    args.a64[0] = ide_5e18_sx(status);
    args.a64[1] = 2u;
    args.a64[2] = 0u;
    args.a64[3] = (status & 0x50u) == 0x50u ? 0x800u : 0x1000u;
    (void)ide_5e18_call(0x800DF794u, &args, 0x800F5E84u, frame);

    args.a64[0] = ide_5e18_sx(0x8014F328u);           /* ", timeout=" */
    args.a64[1] = 0x1C00u;
    (void)ide_5e18_call(0x800DF4D4u, &args, 0x800F5E94u, frame);

    args.a64[0] = ide_5e18_sx(timeout);
    args.a64[1] = 3u;
    args.a64[2] = 1u;
    args.a64[3] = 0x1C00u;
    const uint32_t result = ide_5e18_call(0x800DF6FCu, &args, 0x800F5EA8u, frame);
    gdl_guest_frame_release();
    return result;
}

void ide_800f5ee0(void)
{
    uint32_t end = GVAR(uint32_t, 0x80214624u);
    uint32_t start = GVAR(uint32_t, 0x80214620u);
    uint32_t deadline = GVAR(uint32_t, 0x8021D324u) - end - 1u;
    (void)qio_call4(0x800DF334u, end, start, deadline, 0);
    GVAR(gaddr, 0x8021D35Cu) = 0;
}

#define IDE_FN_NVRAM_GET 0x800CAF68u
#define IDE_FN_NVRAM_SET 0x800CB050u
/* 0x800F3384 Increment a bounded persistent counter, preserving the -1 sentinel. */
void ide_800f3384(uint32_t key)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    int32_t value = (int32_t)qio_call4(IDE_FN_NVRAM_GET, key, 0, 0, 0);
    if (value != -1 && value < 0xFF)
        (void)qio_call4(IDE_FN_NVRAM_SET, key, (uint32_t)value + 1u, 0, 0);
}

#define IDE_FN_PCI_FIND 0x800F76B0u

/* 0x800F2BD8 Find the IDE PCI function and return its handle or the failure sentinel. */
uint32_t ide_800f2bd8(void)
{
    gaddr frame = gdl_guest_frame(0x20u);
    gaddr out = frame + 0x10u;
    uint32_t found = qio_call4(IDE_FN_PCI_FIND, 0x1095u, 0x646u, out, 0);
    if (!found)
        GVAR(uint32_t, out) = UINT32_MAX;
    uint32_t result = GVAR(uint32_t, out);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F33C8 Prepare the asynchronous completion context and begin the drive query. */
void ide_800f33c8(uint32_t callback, gaddr qio, gaddr context)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    (void)gdl_guest_frame(0x28u);
    ide_800f3384(0x40u);
    ide_800f3384(0x46u);
    (void)qio_call4(0x800C9270u, context + 0x18u, 0, 0, 0);
    (void)qio_call4(0x800F570Cu, 0, 0, 0, 0);
    GVAR(uint32_t, context + 0x28u) = 1000u;
    GVAR(gaddr, context + 0x20u) = 0x800F3530u;
    GVAR(uint32_t, context + 0x24u) = callback;
    (void)qio_call4(0x800C918Cu, context + 0x18u, 0, 0, 0);
    uint32_t old_status = GVAR(uint32_t, qio + 0x34u);
    GVAR(uint32_t, qio + 0x34u) = 0xCu;
    GVAR(uint32_t, qio + 0x38u) = old_status;
    gdl_guest_frame_release();
}

#define IDE_FN_PCI_FIND  0x800F76B0u
#define IDE_FN_PCI_READ  0x800F74D8u
#define IDE_FN_PCI_WRITE 0x800F74F8u
#define IDE_FN_PCI_MAP   0x800F7668u

/* 0x800F2C10 Select and initialize the controller PCI I/O mapping. */
uint64_t ide_800f2c10(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    (void)gdl_guest_frame(0x20u);
    int32_t handle = (int32_t)ide_800f2bd8();
    GVAR(int32_t, G_IDE_DRIVE_HANDLE) = handle;
    if (handle < 0) {
        gdl_guest_frame_release();
        return UINT64_MAX;
    }

    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 1u, 0xFFFF0045u, 0);
    uint32_t value = qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 2u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 2u, (value & 0xFFFF00FFu) | 0x8F00u, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 0x14u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 0x15u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 0x16u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 4u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 4u, UINT32_MAX, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 4u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 4u, 0x040001F0u, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 5u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 5u, UINT32_MAX, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 5u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 5u, 0x040003F4u, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 8u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 8u, UINT32_MAX, 0);
    uint32_t bar = qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 8u, 0, 0);
    gaddr mapped = GVAR(gaddr, 0x802145ACu);
    if (mapped == 0) {
        mapped = qio_call4(IDE_FN_PCI_MAP, (uint32_t)(0u - (bar & 0xFFFFFFF8u)), 0, 0, 0);
        GVAR(gaddr, 0x802145ACu) = mapped;
    }
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 8u, mapped & 0x1FFFFFFFu, 0);
    (void)qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 8u, 0, 0);
    value = qio_call4(IDE_FN_PCI_READ, (uint32_t)handle, 3u, 0, 0);
    (void)qio_call4(IDE_FN_PCI_WRITE, (uint32_t)handle, 3u, (value & 0xFFFF0000u) | 0xFF01u, 0);
    gdl_guest_frame_release();
    return 0;
}

#define IDE_FN_SET_INTERRUPT 0x800111C8u

bool ide_800f2b78(gaddr batch)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    (void)gdl_guest_frame(0x18u);
    if (batch == 0) {
        gdl_guest_frame_release();
        return true;
    }
    uint32_t old_interrupt_mask = qio_call4(IDE_FN_SET_INTERRUPT, 0x7F00u, 0, 0, 0);
    gaddr old_head = GVAR(gaddr, G_IDE_BATCH_FREE);
    uint32_t in_use = GVAR(uint32_t, G_IDE_BATCH_IN_USE);
    GVAR(gaddr, G_IDE_BATCH_FREE) = batch;
    GVAR(gaddr, batch) = old_head;
    GVAR(uint32_t, G_IDE_BATCH_IN_USE) = in_use - 1u;
    (void)qio_call4(IDE_FN_SET_INTERRUPT, old_interrupt_mask, 0, 0, 0);
    gdl_guest_frame_release();
    return false;
}

void ide_800f2fd4(gaddr qio)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    gaddr batch = GVAR(gaddr, qio + 0x2Cu);
    gaddr file = GVAR(gaddr, batch + 8u);
    uint32_t mode = GVAR(uint32_t, batch + 0x20u);
    uint32_t completed = GVAR(uint32_t, batch + 0x18u);
    uint32_t done;
    if (mode == 0) {
        done = completed;
        GVAR(uint32_t, file + 4u) = done;
    } else if (mode == 1) {
        done = GVAR(uint32_t, file + 4u) + completed;
        GVAR(uint32_t, file + 4u) = done;
    } else if (mode == 2) {
        done = GVAR(uint32_t, file + 0xCu) + completed;
        GVAR(uint32_t, file + 4u) = done;
    }
    if (GVAR(uint32_t, file + 0xCu) < GVAR(uint32_t, file + 4u))
        GVAR(uint32_t, file + 4u) = GVAR(uint32_t, file + 0xCu);
    GVAR(uint32_t, file + 8u) = 0;
    GVAR(uint32_t, qio + 0x14u) = 0x3500u;
    GVAR(uint32_t, qio + 0x18u) = GVAR(uint32_t, file + 4u);
    gaddr media = GVAR(gaddr, file + 0x18u);
    (void)qio_call4(0x800E9AECu, GVAR(uint32_t, media + 0x0Cu), qio, 0, 0);
    (void)ide_800f2b78(batch);
    GVAR(gaddr, qio + 0x2Cu) = 0;
    (void)qio_call4(0x800E7E14u, qio, 0, 0, 0);
}

static int32_t ide_800f345c_paths(uint32_t callback, gaddr transfer, gaddr controller, uint32_t completion)
{
    (void)gdl_guest_frame(0x18u);
    int32_t bytes = GVAR(int32_t, transfer + 0x10u);
    if (bytes < 0)
        bytes += 0x1FF;
    int32_t sectors = bytes >> 9;
    gaddr record = GVAR(gaddr, controller);
    uint32_t last_lba = GVAR(uint32_t, transfer + 0x24u) + (uint32_t)sectors - 1u;
    uint32_t last_head = ((last_lba >> 24) & 0x0Fu) |
                         GVAR(uint32_t, controller + 0x88u) | 0x40u;
    /* The original taskfile sequence reads every byte even after a mismatch. */
    const uint8_t task_status = gdl_hw_read8(record + 2u);
    const uint8_t task_lba0 = gdl_hw_read8(record + 3u);
    const uint8_t task_lba1 = gdl_hw_read8(record + 4u);
    const uint8_t task_lba2 = gdl_hw_read8(record + 5u);
    const uint8_t task_head = gdl_hw_read8(record + 6u);
    int mismatch = (task_status != 0u) |
                   (task_lba0 != (uint8_t)last_lba) |
                   (task_lba1 != (uint8_t)(last_lba >> 8)) |
                   (task_lba2 != (uint8_t)(last_lba >> 16)) |
                   (task_head != last_head);
    if (mismatch) {
        GVAR(uint32_t, transfer + 0x34u) = completion;
        ide_800f33c8(callback, transfer, controller);
        gdl_guest_frame_release();
        return 0;
    }
    gdl_guest_frame_release();
    return sectors;
}

/* 0x800F345C: the path taken decides which s-registers come back as words (qio_sx.h). */
int32_t ide_800f345c(uint32_t callback, gaddr transfer, gaddr controller, uint32_t completion)
{
    const uint32_t sx_outer = qio_sx_begin();
    const int32_t result = ide_800f345c_paths(callback, transfer, controller, completion);
    qio_sx_end(sx_outer, 0x00000000u);
    return result;
}

#define IDE_FN_TIMER         0x80010FBCu

uint64_t ide_800f2e3c(gaddr device, uint32_t offset, uint8_t value)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    (void)gdl_guest_frame(0x28u);
    gaddr *fields = GPTR(gaddr, device);
    uint32_t start = qio_call4(IDE_FN_TIMER, 0, 0, 0, 0);
    uint32_t timeout = (uint32_t)(GVAR(int32_t, 0x8021D300u) / 1000000);
    uint32_t budget = timeout * 0x80u;
    uint64_t result = 0;
    while (gdl_hw_read8(fields[1]) & 0x80u) {
        uint32_t now = qio_call4(IDE_FN_TIMER, 0, 0, 0, 0);
        if ((uint32_t)(now - start) >= budget) {
            result = (gdl_hw_read8(fields[1]) & 0x80u) != 0;
            break;
        }
    }
    if (!result) gdl_hw_write8(fields[0] + offset, value);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F3530 Complete a queued disk operation and release the keep-alive latch. */
void ide_800f3530(gaddr qio)
{
    if (qio != 0) {
        gaddr batch = GVAR(gaddr, qio + 0x2Cu);
        if (batch != 0) {
            gaddr chain = GVAR(gaddr, batch + 4u);
            if (chain != 0) {
                gaddr operation = GVAR(gaddr, chain + 0x14u);
                if (operation != 0) {
                    GVAR(uint32_t, operation + 0x2Cu) += 1u;
                    (void)qio_call4(0x800DAA2Cu, 0, operation + 8u, 0, 0);
                    gdl_hw_write8(0xA4207000u, 0);
                }
            }
        }
    }
}

#define IDE_FN_GET_PARAMETER 0x800CA394u
#define IDE_FN_POOL_ALLOC 0x80117C38u
#define IDE_FN_MEMSET 0x800CD8D0u
/* 0x800F2A0C Allocate and zero one 0x40-byte HDIO batch from the free list. */
gaddr ide_IdeHdioBatch_2a0c(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    uint32_t old_interrupt_mask = qio_call4(IDE_FN_SET_INTERRUPT, 0x7F00u, 0, 0, 0);
    gaddr batch = GVAR(gaddr, G_IDE_BATCH_FREE);

    if (batch == 0) {
        gaddr setting;
        int32_t count;

        /* The setting lookup runs with interrupts restored; the pool is
         * locked again after its backing records have been allocated. */
        (void)qio_call4(IDE_FN_SET_INTERRUPT, old_interrupt_mask, 0, 0, 0);
        count = GVAR(int32_t, G_IDE_BATCH_CAPACITY);
        if (count == 0) {
            setting = qio_call4(IDE_FN_GET_PARAMETER, 0x8014F198u, 0, 0, 0);
            count = setting == 0 ? 0x20 : GVAR(int32_t, setting + 4);
            if (count == 0)
                count = 0x20;
            GVAR(int32_t, G_IDE_BATCH_CAPACITY) = count;
        } else {
            setting = qio_call4(IDE_FN_GET_PARAMETER, 0x8014F1A8u, 0, 0, 0);
            if (setting == 0 || GVAR(int32_t, setting + 4) == 0)
                GVAR(int32_t, G_IDE_BATCH_CAPACITY) = -1;
        }

        count = GVAR(int32_t, G_IDE_BATCH_CAPACITY);
        if (count < 1)
            return 0;

        batch = qio_call4(IDE_FN_POOL_ALLOC, GVAR(gaddr, G_IDE_POOL),
                            (uint32_t)count, 0x40u, 0);
        if (batch == 0)
            return 0;

        count = GVAR(int32_t, G_IDE_BATCH_CAPACITY);
        uint32_t link_count = (uint32_t)count - 1u;
        gaddr last = batch;
        for (uint32_t i = 0; (link_count & 0x80000000u) == 0u && i < link_count; ++i) {
            gaddr next = last + 0x40u;
            GVAR(gaddr, last) = next;
            last = next;
        }

        (void)qio_call4(IDE_FN_SET_INTERRUPT, 0x7F00u, 0, 0, 0);
        GVAR(gaddr, last) = GVAR(gaddr, G_IDE_BATCH_FREE);
    }

    GVAR(gaddr, G_IDE_BATCH_FREE) = GVAR(gaddr, batch);
    GVAR(uint32_t, G_IDE_BATCH_IN_USE) += 1u;
    (void)qio_call4(IDE_FN_SET_INTERRUPT, old_interrupt_mask, 0, 0, 0);
    (void)qio_call4(IDE_FN_MEMSET, batch, 0, 0x40u, 0);
    return batch;
}


#define IDE_TICKS 0x8021D294u          /* free-running tick counter */
#define IDE_LATCH_CLEAR 0xA4207000u    /* written with 0 every 16 ticks while the drive is busy */

static uint32_t ide_wait_load_word(gaddr address)
{
#ifdef GDL_DECOMP_LIVE_STACK
    return gdl_hw_read32(address); /* Native translation can fault on a guest address. */
#else
    return GVAR(uint32_t, address);
#endif
}

/* 0x800F2DDC  Wait (at most 300 ticks) until the drive's status register (device+4 points at it) clears its BUSY bit
 * 0x80; while it is busy, every tick count that is a multiple of 16 writes 0 to the latch at 0xA4207000 (BEQL delay
 * slot).  The tick word is read again for each test, exactly as the original does.  Returns 0 in every case.  One
 * gdl_guest_idle() per poll at the loop head 0x800F2E00 lets guest time pass in the linked port (no-op here). */
uint64_t ide_800f2ddc(gaddr device)
{
    const uint32_t start = ide_wait_load_word(IDE_TICKS);
    if (ide_wait_load_word(IDE_TICKS) - start >= 300u)
        return 0;
    const gaddr status = ide_wait_load_word(device + 4u);
    do {
        gdl_guest_idle();
        if ((gdl_hw_read8(status) & 0x80u) == 0u)
            break;
        if ((ide_wait_load_word(IDE_TICKS) & 0xFu) == 0u)
            gdl_hw_write8(IDE_LATCH_CLEAR, 0u);
    } while (ide_wait_load_word(IDE_TICKS) - start < 300u);
    return 0;
}

/* Candidate source addition, exact range 0x800F4B60..0x800F4BC0. */
uint32_t ide_800f4b60(gaddr list)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    for (gaddr current = list; current != 0u;
         current = GVAR(gaddr, current + 0x30u)) {
        gaddr batch = GVAR(gaddr, current + 0x2Cu);
        if (batch != 0u) {
            (void)ide_800f2b78(batch);
            GVAR(gaddr, current + 0x2Cu) = 0u;
        }
    }
    return qio_call4(0x800E9DA0u, list, 0x3012u, 0u, 0u);
}


/* 0x800F4AD8 validate an action request, clear queue fields, and append it. */
uint32_t ide_800f4ad8(gaddr request, uint32_t command)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    qio_sx_saves(0x00010000u);
    if ((uint32_t)(command - 0x601u) >= 4u) {
        GVAR(uint32_t, request + 0x14u) = 0x3001u;
        return 0x3001u;
    }

    gaddr ioq = qio_call4(0x800E7FFCu,
                           GVAR(gaddr, request + 0x0Cu), 0u, 0u, 0u);
    if (ioq == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x300Bu;
        return 0x300Bu;
    }

    gaddr context = GVAR(gaddr, ioq + 0x18u);
    GVAR(uint32_t, request + 0x28u) = 0u;
    GVAR(uint32_t, request + 0x18u) = 0u;
    gaddr queue = GVAR(gaddr, context + 0x0Cu);
    uint32_t result = qio_call4(0x800E99DCu, queue, 0x800F4A00u,
                                  request, 0u);
    if (result != 0u)
        GVAR(uint32_t, request + 0x14u) = result;
    return result;
}

/* 0x800F2FB4: merge the controller flag byte into context byte +6, clearing bit 0x10 first. */
uint32_t ide_800f2fb4(gaddr controller)
{
    gaddr context = GVAR(gaddr, controller);
    uint8_t context_flags = gdl_hw_read8(context + 0x06u);
    uint8_t controller_flags = GVAR(uint8_t, controller + 0x88u);
    uint8_t merged = (uint8_t)(controller_flags | (uint8_t)(context_flags & 0xEFu));
    gdl_hw_write8(context + 0x06u, merged);
    return context_flags & 0xEFu;
}

/* 0x800F4BC0 closes a request, disposes its queue, and completes a follow-up. */
void ide_800f4bc0(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    gaddr file = GVAR(gaddr, request + 0x20u);
    gaddr dispose_list = GVAR(gaddr, request + 0x24u);
    gaddr follow_up = GVAR(gaddr, request + 0x28u);

    GVAR(uint32_t, request + 0x14u) = 0x3012u;
    GVAR(uint32_t, request + 0x1Cu) = GVAR(uint32_t, file + 0x1Cu);
    GVAR(uint32_t, request + 0x20u) = GVAR(uint32_t, file + 0x20u);
    GVAR(uint32_t, request + 0x24u) = GVAR(uint32_t, file + 0x24u);

    (void)qio_call4(0x800E83D0u, file, 0u, 0u, 0u);
    gaddr qio_request = request;
    (void)qio_call4(0x800E7E14u, qio_request, 0u, 0u, 0u);

    uint32_t completed = qio_call4(0x800F4B60u, dispose_list, 0u, 0u, 0u);
    if (follow_up != 0u) {
        GVAR(uint32_t, follow_up + 0x14u) = 0x3100u;
        GVAR(uint32_t, follow_up + 0x18u) = completed + 1u;
        gaddr follow_request = follow_up;
        (void)qio_call4(0x800E7E14u, follow_request, 0u, 0u, 0u);
    }
}

/* 0x800F4100 allocates and initializes the HDIO batch for an open QIO. */
gaddr ide_800f4100(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    gaddr qio = qio_call4(0x800E7FFCu,
                            GVAR(uint32_t, request + 0x0Cu), 0u, 0u, 0u);
    uint32_t status = 0x340Bu;

    if ((GVAR(uint32_t, qio) & 1u) != 0u) {
        gaddr file = GVAR(gaddr, qio + 0x18u);
        status = 0x3402u;
        if (GVAR(uint32_t, file + 0x14u) != 0u) {
            gaddr batch = qio_call4(0x800F2A0Cu, 0u, 0u, 0u, 0u);
            if (batch != 0u) {
                GVAR(gaddr, request + 0x2Cu) = batch;
                GVAR(gaddr, batch + 0x04u) = file;
                GVAR(gaddr, batch + 0x08u) = qio;
                GVAR(uint32_t, batch + 0x20u) = 0u;
                GVAR(uint32_t, batch + 0x2Cu) = 0u;
                GVAR(uint32_t, batch + 0x30u) = 0u;
                if (((GVAR(uint32_t, qio + 0x10u) & 0x08u) != 0u) &&
                    ((GVAR(uint32_t, qio + 0x10u) & 0x10u) != 0u)) {
                    GVAR(uint32_t, batch + 0x30u) = 1u;
                }
                if ((GVAR(uint32_t, 0x8021D290u) & 0x200u) != 0u)
                    GVAR(uint32_t, batch + 0x30u) = 1u;
                return batch;
            }
            status = 0x3405u;
        }
    }
    GVAR(uint32_t, request + 0x14u) = status;
    return 0u;
}

/* Preserve the argument registers which the original leaf calls leave live. */
static uint32_t ide_4588_call_live(gaddr target, uint32_t a0,
                                  gdl_guest_regs *args, uint32_t return_pc,
                                  gaddr frame)
{
    args->a[0] = a0;
    args->a64_mask = 0x0Eu;
    args->capture_a64 = 1u;
    args->use_callsite = 1u;
    args->callsite_pc = return_pc;
    args->callsite_sp = frame;
    qio_guest_call(target, args);
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, args->a64[i]);
    return args->v0;
}

/* Shared F4588 body; keeping the register snapshot explicit lets its caller
 * preserve the raw live A3 value across the nested fd2file/allocator calls. */
static gaddr ide_4588_build(gaddr request, gdl_guest_regs *args)
{
    gaddr frame = gdl_guest_frame(0x20u);
    gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)frame);

    const uint32_t fd = gdl_guest_load32_checked(0x800F45A4u,
                                                  (uint64_t)request + 0x0Cu);
    const gaddr qio = ide_4588_call_live(0x800E7FFCu, fd, args,
                                         0x800F45A8u, frame);
    const uint32_t qio_flags = gdl_guest_load32_checked(0x800F45ACu, qio);
    if ((qio_flags & 0x02u) == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x340Cu;
        gdl_guest_frame_release();
        gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)(frame + 0x20u));
        return 0u;
    }

    const gaddr file = gdl_guest_load32_checked(0x800F45BCu,
                                                 (uint64_t)qio + 0x18u);
    if (gdl_guest_load32_checked(0x800F45C0u,
                                 (uint64_t)file + 0x14u) == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x3402u;
        gdl_guest_frame_release();
        gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)(frame + 0x20u));
        return 0u;
    }

    const gaddr batch = ide_4588_call_live(0x800F2A0Cu, fd, args,
                                            0x800F45D4u, frame);
    if (batch == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x3405u;
        gdl_guest_frame_release();
        gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)(frame + 0x20u));
        return 0u;
    }

    GVAR(gaddr, request + 0x2Cu) = batch;
    GVAR(gaddr, batch + 0x04u) = file;
    GVAR(gaddr, batch + 0x08u) = qio;
    GVAR(uint32_t, batch + 0x20u) = 0u;
    GVAR(uint32_t, batch + 0x2Cu) = 1u;
    GVAR(uint32_t, batch + 0x30u) = 0u;
    if ((gdl_guest_load32_checked(0x800F4608u,
                                  (uint64_t)qio + 0x10u) & 0x18u) == 0x18u)
        GVAR(uint32_t, batch + 0x30u) = 1u;
    if ((gdl_guest_load32_checked(0x800F4624u, 0x8021D290u) & 0x200u) != 0u)
        GVAR(uint32_t, batch + 0x30u) = 1u;
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)(frame + 0x20u));
    return batch;
}

/* 0x800F4588 builds a batch for a QIO descriptor carrying the read flag. */
gaddr ide_800f4588(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    gdl_guest_regs args = { { 0u, 0u, 0u, 0u } };
    args.a64[1] = gdl_guest_gpr_read64(5u);
    args.a64[2] = gdl_guest_gpr_read64(6u);
    args.a64[3] = gdl_guest_gpr_read64(7u);
    return ide_4588_build(request, &args);
}

/* 0x800F495C binds the read batch to its completion callback and submits it. */
uint32_t ide_800f495c(gaddr request, uint32_t bytes, gaddr buffer)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    const uint32_t saved_s0 = (uint32_t)gdl_guest_gpr_read64(16u);
    const uint32_t saved_s1 = (uint32_t)gdl_guest_gpr_read64(17u);
    const uint32_t saved_s2 = (uint32_t)gdl_guest_gpr_read64(18u);
    const uint32_t saved_s3 = (uint32_t)gdl_guest_gpr_read64(19u);
    const uint32_t saved_ra = (uint32_t)gdl_guest_gpr_read64(31u);
    const gaddr frame = gdl_guest_frame(0x28u);
    GVAR(uint32_t, frame + 0x10u) = saved_s0;
    GVAR(uint32_t, frame + 0x14u) = saved_s1;
    GVAR(uint32_t, frame + 0x18u) = saved_s2;
    GVAR(uint32_t, frame + 0x1Cu) = saved_s3;
    GVAR(uint32_t, frame + 0x20u) = saved_ra;
    gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)frame);

    gdl_guest_regs build = { { request, 0u, 0u, 0u } };
    build.a64[1] = gdl_guest_gpr_read64(5u);
    build.a64[2] = gdl_guest_gpr_read64(6u);
    build.a64[3] = gdl_guest_gpr_read64(7u);
    build.a64_mask = 0x0Eu;
    build.capture_a64 = 1u;
    const gaddr batch = ide_4588_build(request, &build);
    if (batch == 0u ||
        gdl_guest_load32_checked(0x800F4990u,
                                 (uint64_t)request + 0x14u) != 0u) {
        const uint32_t status = gdl_guest_load32_checked(0x800F499Cu,
                                                          (uint64_t)request + 0x14u);
        gdl_guest_frame_release();
        gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)(frame + 0x28u));
        return status;
    }

    GVAR(uint32_t, batch + 0x1Cu) = buffer;
    GVAR(uint32_t, batch + 0x0Cu) = bytes;
    gdl_guest_regs submit = { { 0u, 0u, request, 0u } };
    submit.a[0] = GVAR(gaddr, batch + 8u) + 0x24u;
    submit.a[1] = 0x800F4878u;
    submit.a64[1] = (uint64_t)(int64_t)(int32_t)0x800F4878u;
    submit.a64[2] = (uint64_t)(int64_t)(int32_t)request;
    submit.a64[3] = build.a64[3];
    submit.a64_mask = 0x0Eu;
    submit.capture_a64 = 1u;
    submit.use_callsite = 1u;
    submit.callsite_pc = 0x800F49C4u;
    submit.callsite_sp = frame;
    gdl_guest_call_at(0x800E99DCu, &submit, 0u, 0x800F49C4u, frame);
    for (uint32_t i = 0u; i < 4u; ++i)
        gdl_guest_gpr_out_set(4u + i, submit.a64[i]);
    const uint32_t result = submit.v0;
    if (result != 0u) {
        GVAR(uint32_t, request + 0x2Cu) = 0u;
        GVAR(uint32_t, request + 0x14u) = result;
        gdl_guest_regs free_batch = { { batch, 0u, 0u, 0u } };
        free_batch.a64[1] = submit.a64[1];
        free_batch.a64[2] = submit.a64[2];
        free_batch.a64[3] = submit.a64[3];
        free_batch.a64_mask = 0x0Eu;
        free_batch.capture_a64 = 1u;
        free_batch.use_callsite = 1u;
        free_batch.callsite_pc = 0x800F49E0u;
        free_batch.callsite_sp = frame;
        const uint64_t free_entry_r2 = (uint64_t)(int64_t)(int32_t)result;
        gdl_guest_call_at(0x800F2B78u, &free_batch, free_entry_r2,
                          0x800F49E0u, frame);
        for (uint32_t i = 0u; i < 4u; ++i)
            gdl_guest_gpr_out_set(4u + i, free_batch.a64[i]);
    }
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)(frame + 0x28u));
    return result;
}

/* 0x800F4358 creates and queues a request-backed HDIO batch. */
uint32_t ide_800f4358(gaddr request, uint32_t arg1, uint32_t arg2, uint32_t arg3)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    gaddr batch = ide_800f4100(request);
    if (batch == 0u || GVAR(uint32_t, request + 0x14u) != 0u)
        return GVAR(uint32_t, request + 0x14u);

    gaddr queue = GVAR(gaddr, batch + 8u);
    GVAR(uint32_t, batch + 0x0Cu) = arg2;
    GVAR(uint32_t, batch + 0x1Cu) = arg3;
    GVAR(uint32_t, batch + 0x24u) = arg1;
    GVAR(uint32_t, batch + 0x28u) = 0u;

    uint32_t result = (uint32_t)qio_call4(0x800E99DCu, queue + 0x24u,
                                            0x800F41CCu, request, 0u);
    if (result != 0u) {
        GVAR(uint32_t, request + 0x2Cu) = 0u;
        GVAR(uint32_t, request + 0x14u) = result;
        (void)ide_800f2b78(batch);
    }
    return result;
}

/* 0x800F4410: validate the completed HDIO range and dispatch its completion. */
static uint64_t ide_4410_guest_call_i4_v0_64(gaddr function, uint32_t a0, uint32_t a1,
                                               uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    qio_guest_call(function, &regs);
    return regs.v0_64;
}

uint64_t ide_800f4410(gaddr request)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    gdl_guest_frame(0x20u);
    gaddr batch = GVAR(gaddr, request + 0x2Cu);
    gaddr qio = GVAR(gaddr, batch + 0x08u);
    uint32_t start_bits = GVAR(uint32_t, qio + 0x04u);
    uint32_t end_bits = GVAR(uint32_t, qio + 0x0Cu);
    uint32_t bytes = GVAR(uint32_t, batch + 0x1Cu);
    uint64_t start_word = (uint64_t)(int64_t)(int32_t)start_bits;
    uint64_t end_word = (uint64_t)(int64_t)(int32_t)end_bits;

    if (start_word < end_word) {
        if (bytes == 0u)
            GVAR(uint32_t, request + 0x14u) = 0x3500u;
    } else {
        GVAR(uint32_t, qio + 0x04u) = end_bits;
        GVAR(uint32_t, qio + 0x08u) = 0u;
        GVAR(uint32_t, request + 0x14u) = 0x300Cu;
    }

    if (GVAR(uint32_t, request + 0x14u) != 0u) {
        GVAR(uint32_t, request + 0x18u) = 0u;
        GVAR(gaddr, request + 0x2Cu) = 0u;
        (void)ide_800f2b78(batch);
        (void)qio_call4(0x800E9AECu, qio + 0x24u, request, 0u, 0u);
        uint64_t completion_result = ide_4410_guest_call_i4_v0_64(
            0x800E7E14u, request, 0u, 0u, 0u);
        gdl_guest_frame_release();
        return completion_result;
    }

    uint32_t rounded_bytes = bytes + 0x1FFu;
    if ((rounded_bytes & 0x80000000u) != 0u)
        rounded_bytes = bytes + 0x3FEu;
    uint32_t sector_count_bits = rounded_bytes >> 9;
    if ((rounded_bytes & 0x80000000u) != 0u)
        sector_count_bits |= 0xFF800000u;
    uint32_t advanced_end_bits = start_bits + sector_count_bits;
    uint64_t advanced_end_word = (uint64_t)(int64_t)(int32_t)advanced_end_bits;
    if (end_word < advanced_end_word)
        bytes = (end_bits - start_bits) << 9;

    GVAR(uint32_t, batch + 0x1Cu) = bytes;
    GVAR(uint32_t, batch + 0x24u) = start_bits;
    uint32_t qio_residual = GVAR(uint32_t, qio + 0x08u);
    GVAR(uint32_t, batch + 0x28u) = qio_residual;
    uint64_t callback_result = ide_4410_guest_call_i4_v0_64(
        0x800F41CCu, request, 0u, 0u, 0u);
    gdl_guest_frame_release();
    return callback_result;
}

static void ide_800f41cc_increment_device(gaddr device)
{
    GVAR(uint32_t, device + 0x78u) =
        GVAR(uint32_t, device + 0x78u) + 1u;
}

/* 0x800F41CC Reconcile a completed HDIO range and queue another request. */
uint64_t ide_800f41cc(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    qio_sx_saves(0x00070000u);
    gdl_guest_frame(0x20u);
    gaddr batch = GVAR(gaddr, request + 0x2Cu);
    gaddr qio = GVAR(gaddr, batch + 0x08u);
    gaddr file = GVAR(gaddr, batch + 0x04u);
    uint32_t bytes = GVAR(uint32_t, batch + 0x1Cu);
    uint32_t start_lba = GVAR(uint32_t, batch + 0x24u);
    uint32_t end_lba = GVAR(uint32_t, qio + 0x0Cu);
    uint32_t rounded = bytes + 0x1FFu;
    if ((rounded & 0x80000000u) != 0u)
        rounded = bytes + 0x3FEu;
    uint32_t sector_count = rounded >> 9;
    if ((rounded & 0x80000000u) != 0u)
        sector_count |= 0xFF800000u;

    if (end_lba < start_lba + sector_count)
        bytes = (end_lba - start_lba) << 9;

    if (start_lba < end_lba) {
        if (bytes == 0u)
            GVAR(uint32_t, request + 0x14u) = 0x3500u;
    } else {
        GVAR(uint32_t, qio + 0x04u) = end_lba;
        GVAR(uint32_t, qio + 0x08u) = 0u;
        GVAR(uint32_t, request + 0x14u) = 0x300Cu;
    }

    if (GVAR(uint32_t, request + 0x14u) != 0u) {
        GVAR(uint32_t, request + 0x18u) = 0u;
        (void)qio_call4(0x800E9AECu, qio + 0x24u, request, 0u, 0u);
        (void)ide_800f2b78(batch);
        uint64_t result = ide_4410_guest_call_i4_v0_64(
            0x800E7E14u, request, 0u, 0u, 0u);
        gdl_guest_frame_release();
        return result;
    }

    GVAR(uint32_t, qio + 0x04u) = start_lba;
    GVAR(uint32_t, qio + 0x08u) = GVAR(uint32_t, batch + 0x28u);
    GVAR(uint32_t, batch + 0x18u) = bytes;
    GVAR(uint32_t, batch + 0x1Cu) = bytes;

    if (GVAR(uint32_t, batch + 0x30u) == 0u) {
        uint32_t mask = GVAR(uint32_t, 0x8015AEB0u);
        uint32_t transfer_lba = GVAR(uint32_t, batch + 0x0Cu);
        gaddr device = GVAR(gaddr, file + 0x14u);
        mask -= 1u;
        mask |= 3u;
        if ((transfer_lba & mask) != 0u || (bytes & 0x1FFu) != 0u ||
            GVAR(uint32_t, batch + 0x28u) != 0u) {
            uint32_t aligned_bytes = (bytes + 0x1FFu) & 0xFFFFFE00u;
            GVAR(uint32_t, batch + 0x18u) = aligned_bytes;
            GVAR(uint32_t, batch + 0x20u) = GVAR(uint32_t, batch + 0x20u) | 1u;
            ide_800f41cc_increment_device(device);
        } else if ((transfer_lba & 0x20000000u) == 0u) {
            (void)qio_call4(0x80011F48u, transfer_lba, 0u, 0u, 0u);
        }
    }

    uint32_t table_index = GVAR(uint32_t, batch + 0x30u);
    gaddr table_entry = 0x80214608u + table_index * 4u;
    GVAR(uint32_t, table_entry) = GVAR(uint32_t, table_entry) + 1u;
    uint64_t result = ide_4410_guest_call_i4_v0_64(
        0x800E99DCu, GVAR(uint32_t, file + 0x0Cu),
        0x800F3590u, request, 0u);
    gdl_guest_frame_release();
    return result;
}

uint64_t ide_800f44e4(gaddr request, uint32_t arg1, uint32_t arg2)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    gdl_guest_frame(0x28u);
    gaddr batch = ide_800f4100(request);
    uint32_t status = GVAR(uint32_t, request + 0x14u);
    if (batch == 0u || status != 0u) {
        gdl_guest_frame_release();
        return (uint64_t)(int64_t)(int32_t)status;
    }

    gaddr qio = GVAR(gaddr, batch + 0x08u);
    GVAR(uint32_t, batch + 0x1Cu) = arg2;
    GVAR(uint32_t, batch + 0x0Cu) = arg1;
    uint64_t result = ide_4410_guest_call_i4_v0_64(
        0x800E99DCu, qio + 0x24u, 0x800F4410u, request, 0u);
    if (result != 0u) {
        GVAR(uint32_t, request + 0x2Cu) = 0u;
        GVAR(uint32_t, request + 0x14u) = (uint32_t)result;
        (void)ide_800f2b78(batch);
    }
    gdl_guest_frame_release();
    return (uint64_t)(int64_t)(int32_t)(uint32_t)result;
}

uint64_t ide_800f2f04(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    gdl_guest_frame(0x20u);
    GVAR(uint32_t, 0x80214604u) += 1u;
    uint32_t timer_result = qio_call4(
        0x800F74D8u, GVAR(gaddr, G_IDE_DRIVE_HANDLE), 0x14u, 0u, 0u);
    if ((timer_result & 4u) == 0u) {
        gdl_guest_frame_release();
        return (uint64_t)(int64_t)(int32_t)0x80210000u;
    }

    const gaddr fields = 0x80214538u;
    const gaddr device = GVAR(gaddr, fields);
    const gaddr object = GVAR(gaddr, fields + 0x74u);
    const uint8_t object_status = object == 0u ? 0u : gdl_hw_read8(object + 2u);
    (void)gdl_hw_read8(device + 7u);
    const uint32_t pending = GVAR(uint32_t, fields + 0x84u);
    if (pending != 0u) {
        GVAR(uint32_t, fields + 0x84u) = pending & ~1u;
        if (GVAR(uint32_t, fields + 0x10u) != 0u)
            (void)qio_call4(0x800DAA2Cu, 0u, fields + 0x08u, 0u, 0u);
    }

    uint64_t result = 0u;
    if (((uint32_t)object_status & 4u) != 0u && object != 0u) {
        const uint8_t status = (uint8_t)(gdl_hw_read8(object + 2u) | 4u);
        gdl_hw_write8(object + 2u, status);
        result = status;
    }
    gdl_guest_frame_release();
    return result;
}


uint64_t ide_800f30b0(gaddr request, gaddr transfer, uint64_t mode)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    gdl_guest_frame(0x28u);
    if (mode >= 3u) {
        GVAR(uint32_t, request + 0x14u) = 0x3401u;
        gdl_guest_frame_release();
        return 0x3401u;
    }

    const gaddr file = qio_call4(0x800E7FFCu,
                                   GVAR(gaddr, request + 0x0Cu), 0u, 0u, 0u);
    const gaddr batch = qio_call4(0x800F2A0Cu, file, 0u, 0u, 0u);
    if (batch == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x3405u;
        gdl_guest_frame_release();
        return 0x3405u;
    }

    GVAR(gaddr, batch + 0x08u) = file;
    GVAR(gaddr, batch + 0x18u) = transfer;
    GVAR(uint32_t, batch + 0x20u) = (uint32_t)mode;
    GVAR(gaddr, request + 0x2Cu) = batch;

    const gaddr callback_device = GVAR(gaddr, file + 0x18u);
    const uint32_t callback_fd = GVAR(uint32_t, callback_device + 0x0Cu);
    gdl_guest_regs queue_call = { 0 };
    queue_call.a[0] = callback_fd;
    queue_call.a[1] = 0x800F2FD4u;
    queue_call.a[2] = request;
    queue_call.a[3] = 0u;
    qio_guest_call(0x800E99DCu, &queue_call);
    const uint64_t queued = queue_call.v0_64;
    if (queued != 0u) {
        (void)qio_call4(0x800F2B78u, batch, 0u, 0u, 0u);
        GVAR(gaddr, request + 0x2Cu) = 0u;
    }

    gdl_guest_frame_release();
    return queued;
}
