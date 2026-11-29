#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "engine/gdl_engine.h"

/* 0x800F3590 IDE asynchronous service callback.  Keep callback calls through
 * the guest dispatcher: several destinations are runtime supplied services
 * whose full V0 value and caller boundary are observable. */
static uint64_t ide_800f3590_call(uint32_t address, uint32_t a0, uint32_t a1,
                                  uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = a0;
    regs.a[1] = a1;
    regs.a[2] = a2;
    regs.a[3] = a3;
    qio_guest_call(address, &regs);
    return regs.v0_64;
}

static uint32_t ide_800f3590_ceil_sectors(uint32_t bytes)
{
    uint32_t adjusted = bytes;
    if ((int32_t)adjusted < 0)
        adjusted += 0x1FFu;
    return (uint32_t)((int32_t)adjusted >> 9);
}

static uint64_t ide_800f3590_taskfile(gaddr device, gaddr request,
                                      uint8_t command, uint32_t *errors)
{
    uint64_t last = ide_800f3590_call(0x800F2E3Cu, device, 6u,
        (GVAR(uint32_t, device + 0x88u) | 0x40u) |
        (GVAR(uint8_t, request + 0x27u) & 0x0Fu), 0u);
    *errors = (uint32_t)last;
    last = ide_800f3590_call(0x800F2E3Cu, device, 5u,
                             GVAR(uint8_t, request + 0x26u), 0u);
    *errors |= (uint32_t)last;
    last = ide_800f3590_call(0x800F2E3Cu, device, 4u,
                             GVAR(uint8_t, request + 0x25u), 0u);
    *errors |= (uint32_t)last;
    last = ide_800f3590_call(0x800F2E3Cu, device, 3u,
                             GVAR(uint8_t, request + 0x24u), 0u);
    *errors |= (uint32_t)last;

    uint32_t remaining = GVAR(uint32_t, request + 0x10u);
    uint32_t rounded = remaining;
    if ((int32_t)rounded < 0)
        rounded += 0x1FFu;
    last = ide_800f3590_call(0x800F2E3Cu, device, 2u,
                             (uint32_t)((int32_t)rounded >> 9), 0u);
    *errors |= (uint32_t)last;

    uint8_t latch = gdl_hw_read8(0xA4204000u);
    gdl_hw_write8(0xA4204000u, (uint8_t)(latch & 0xFBu));
    uint32_t count = GVAR(uint32_t, device + 0x7Cu);
    uint8_t mode = (int32_t)count < 2 ? 0x20u : 0xC4u;
    if (command == 0x30u)
        mode = command;
    last = ide_800f3590_call(0x800F2E3Cu, device, 7u, mode, 0u);
    *errors |= (uint32_t)last;
    return last;
}

uint64_t ide_800f3590(gaddr qio, uint32_t entry_a1, uint32_t entry_a2,
                      uint32_t entry_a3)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    qio_sx_saves(0x40FF0000u);
    gdl_guest_frame(0x38u);
    uint64_t result = 0u;
    uint32_t state_helper_a2 = entry_a2;
    uint32_t state_helper_a3 = entry_a3;
    (void)entry_a1;
    gaddr request = GVAR(gaddr, qio + 0x2Cu);
    if (request == 0u)
        goto latch_return;

    gaddr chain = GVAR(gaddr, request + 4u);
    gaddr device = GVAR(gaddr, chain + 0x14u);
    gaddr clear_byte = GVAR(gaddr, device + 0x74u);
    if (clear_byte != 0u)
        gdl_hw_write8(clear_byte, 0u);
    gaddr status_ptr = GVAR(gaddr, device + 4u);
    uint32_t status = gdl_hw_read8(status_ptr);
    uint32_t error_bits = 0u;
    if ((status & 1u) != 0u) {
        gaddr error_ptr = GVAR(gaddr, device);
        error_bits = gdl_hw_read8(error_ptr + 1u);
    }
    if ((error_bits & 0x84u) == 0x84u &&
        GVAR(uint32_t, request + 0x34u) != 0u)
        GVAR(uint32_t, request + 0x34u) = 0x0Bu;
    if (GVAR(uint32_t, request + 0x34u) != 0u && (status & 4u) != 0u)
        (void)ide_800f3590_call(0x800F3384u, 0x48u, 0u, 0u, 0u);

    uint32_t active_state = GVAR(uint32_t, request + 0x34u);
    uint32_t device_busy = GVAR(uint32_t, device + 0x2Cu);
    if (!(device_busy == 0u && (status & 0x21u) == 0u) &&
        active_state != 0u && active_state != 0x0Bu && active_state != 0x0Cu) {
        if ((status & 0x21u) != 0u) {
            if ((error_bits & 1u) != 0u) {
                GVAR(uint32_t, qio + 0x14u) = 0x3411u;
                (void)ide_800f3590_call(0x800F3384u, 0x41u, 0u, 0u, 0u);
            } else if ((error_bits & 2u) != 0u) {
                GVAR(uint32_t, qio + 0x14u) = 0x3410u;
                (void)ide_800f3590_call(0x800F3384u, 0x42u, 0u, 0u, 0u);
            } else if ((error_bits & 4u) != 0u) {
                GVAR(uint32_t, qio + 0x14u) = 0x340Fu;
                (void)ide_800f3590_call(0x800F3384u, 0x43u, 0u, 0u, 0u);
            } else if ((error_bits & 0x10u) != 0u) {
                GVAR(uint32_t, qio + 0x14u) = 0x340Eu;
                (void)ide_800f3590_call(0x800F3384u, 0x44u, 0u, 0u, 0u);
            } else if ((error_bits & 0x40u) != 0u) {
                GVAR(uint32_t, qio + 0x14u) = 0x340Du;
                (void)ide_800f3590_call(0x800F3384u, 0x45u, 0u, 0u, 0u);
            }
            if ((status & 0x20u) != 0u)
                (void)ide_800f3590_call(0x800F3384u, 0x47u, 0u, 0u, 0u);
            (void)ide_800f3590_call(0x800F3384u, 0x40u, 0u, 0u, 0u);
        } else {
            if (GVAR(uint32_t, qio + 0x14u) != 0u)
                goto state10;
            result = ide_800f3590_call(0x800F33C8u, qio, request, device, 0u);
            goto done;
        }
        if ((status & 0x21u) == 0u)
            goto state10;
        if (GVAR(uint32_t, qio + 0x14u) != 0u)
            goto state10;
        result = ide_800f3590_call(0x800F33C8u, qio, request, device, 0u);
        goto done;
    }

    /* These values are established before every jump-table dispatch. */
    const uint32_t large_chunk = 0x1FE00u;
    for (;;) {
        uint32_t state = GVAR(uint32_t, request + 0x34u);
        switch (state) {
        case 0u: {
            GVAR(uint32_t, device + 0x10u) = 0x800F3590u;
            GVAR(uint32_t, device + 0x14u) = qio;
            GVAR(uint32_t, device + 0x2Cu) = 0u;
            uint32_t callback_bytes = GVAR(uint32_t, qio + 0x10u);
            GVAR(uint32_t, device + 0x20u) = 0x800F3530u;
            GVAR(uint32_t, device + 0x24u) = qio;
            GVAR(uint32_t, device + 0x28u) = callback_bytes != 0u ? callback_bytes : 0x0016E360u;
            (void)ide_800f3590_call(0x800C918Cu, device + 0x18u, 0u, 0u, 0u);
            uint32_t next = GVAR(uint32_t, request + 0x30u) != 0u ? 5u : 1u;
            if (GVAR(uint32_t, request + 0x2Cu) != 0u)
                next = GVAR(uint32_t, request + 0x30u) != 0u ? 7u : 3u;
            GVAR(uint32_t, request + 0x34u) = next;
            continue;
        }
        case 1u: {
            uint32_t chunk = GVAR(uint32_t, request + 0x20u) != 0u ? 0x2000u : large_chunk;
            uint32_t remain = GVAR(uint32_t, request + 0x18u);
            if ((int32_t)remain < (int32_t)chunk)
                chunk = remain;
            GVAR(uint32_t, request + 0x10u) = chunk;
            GVAR(uint32_t, request + 0x34u) = 2u;
            result = ide_800f3590_call(0x800F3174u, device, request,
                                       state_helper_a2, state_helper_a3);
            goto done;
        }
        case 2u: {
            uint64_t completed = ide_800f3590_call(0x800F345Cu, qio, request, device, 1u);
            state_helper_a2 = device;
            state_helper_a3 = 1u;
            if (completed == 0u) {
                result = completed;
                goto done;
            }
            uint32_t amount = (uint32_t)completed;
            GVAR(uint32_t, request + 0x24u) += amount;
            uint32_t flags = GVAR(uint32_t, request + 0x20u);
            if ((flags & 1u) != 0u) {
                (void)ide_800f3590_call(0x80011F48u,
                    GVAR(gaddr, device + 0x80u), GVAR(uint32_t, request + 0x10u),
                    device, state_helper_a3);
                uint32_t extra = GVAR(uint32_t, request + 0x28u);
                gaddr source = GVAR(gaddr, device + 0x80u);
                uint32_t copy_bytes = GVAR(uint32_t, request + 0x10u);
                if (extra != 0u) {
                    uint32_t available = GVAR(uint32_t, request + 0x1Cu);
                    copy_bytes -= extra;
                    if ((int32_t)available < (int32_t)copy_bytes)
                        copy_bytes = available;
                    source += extra;
                } else {
                    uint32_t available = GVAR(uint32_t, request + 0x1Cu);
                    if ((int32_t)available < (int32_t)copy_bytes)
                        copy_bytes = available;
                }
                (void)ide_800f3590_call(0x800CD7F4u,
                    GVAR(gaddr, request + 0x0Cu), source, copy_bytes, state_helper_a3);
                state_helper_a2 = copy_bytes;
                GVAR(uint32_t, request + 0x10u) = copy_bytes;
            } else {
                uint32_t amount_to_copy = GVAR(uint32_t, request + 0x10u);
                (void)ide_800f3590_call(0x80011F48u,
                    GVAR(gaddr, request + 0x0Cu), amount_to_copy,
                    device, state_helper_a3);
            }
            uint32_t transfer = GVAR(uint32_t, request + 0x10u);
            GVAR(uint32_t, qio + 0x18u) += transfer;
            GVAR(gaddr, request + 0x0Cu) += transfer;
            GVAR(uint32_t, request + 0x1Cu) -= transfer;
            GVAR(uint32_t, request + 0x28u) = 0u;
            GVAR(uint32_t, request + 0x18u) -= transfer;
            if ((int32_t)GVAR(uint32_t, request + 0x1Cu) <= 0) {
                GVAR(uint32_t, qio + 0x14u) = 0x3500u;
                GVAR(uint32_t, request + 0x34u) = 10u;
            } else {
                GVAR(uint32_t, request + 0x34u) = 1u;
            }
            continue;
        }
        case 3u: {
            uint32_t flags = GVAR(uint32_t, request + 0x20u);
            uint32_t chunk = (flags & 1u) != 0u ? 0x2000u : 0xFE00u;
            uint32_t available = GVAR(uint32_t, request + 0x18u);
            uint32_t submit_a2 = state_helper_a2;
            if ((int32_t)available < (int32_t)chunk)
                chunk = available;
            GVAR(uint32_t, request + 0x10u) = chunk;
            if ((flags & 1u) != 0u) {
                uint32_t remaining = GVAR(uint32_t, request + 0x1Cu);
                if ((int32_t)remaining < (int32_t)chunk) {
                    uint32_t copy = remaining;
                    (void)ide_800f3590_call(0x800CD7F4u,
                        GVAR(gaddr, device + 0x80u), GVAR(gaddr, request + 0x0Cu),
                        copy, state_helper_a3);
                    submit_a2 = copy;
                    uint32_t zero_bytes = chunk - remaining;
                    (void)ide_800f3590_call(0x800CD8D0u,
                        GVAR(gaddr, device + 0x80u) + remaining, 0u,
                        zero_bytes, state_helper_a3);
                    submit_a2 = zero_bytes;
                } else {
                    (void)ide_800f3590_call(0x800CD7F4u,
                        GVAR(gaddr, device + 0x80u), GVAR(gaddr, request + 0x0Cu),
                        chunk, state_helper_a3);
                    submit_a2 = chunk;
                }
            }
            GVAR(uint32_t, request + 0x34u) = 4u;
            result = ide_800f3590_call(0x800F3174u, device, request,
                                       submit_a2, state_helper_a3);
            goto done;
        }
        case 4u: {
            uint64_t completed = ide_800f3590_call(0x800F345Cu, qio, request, device, 3u);
            state_helper_a2 = device;
            state_helper_a3 = 3u;
            if (completed == 0u) {
                result = completed;
                goto done;
            }
            uint32_t transfer = GVAR(uint32_t, request + 0x10u);
            GVAR(gaddr, request + 0x0Cu) += transfer;
            GVAR(uint32_t, request + 0x18u) -= transfer;
            GVAR(uint32_t, qio + 0x18u) += transfer;
            uint32_t sectors = ide_800f3590_ceil_sectors(transfer);
            GVAR(uint32_t, request + 0x24u) += sectors;
            GVAR(uint32_t, request + 0x1Cu) -= transfer;
            if ((int32_t)GVAR(uint32_t, request + 0x1Cu) <= 0) {
                GVAR(uint32_t, qio + 0x14u) = 0x3500u;
                GVAR(uint32_t, request + 0x34u) = 10u;
            } else {
                GVAR(uint32_t, request + 0x34u) = 3u;
            }
            continue;
        }
        case 5u:
        case 7u: {
            uint32_t transfer_left = GVAR(uint32_t, request + 0x1Cu);
            GVAR(uint32_t, request + 0x10u) = large_chunk;
            if ((int32_t)transfer_left < (int32_t)large_chunk) {
                uint32_t rounded = transfer_left + 0x1FFu;
                GVAR(uint32_t, request + 0x10u) = rounded & 0xFFFFFE00u;
            }
            if (state == 5u)
                GVAR(uint32_t, device + 0x84u) = 1u;
            uint32_t errors = 0u;
            uint64_t last = ide_800f3590_taskfile(device, request,
                                                  state == 5u ? 0x20u : 0x30u,
                                                  &errors);
            (void)last;
            if (errors != 0u) {
                result = ide_800f3590_call(0x800F33C8u, qio, request, device, 0u);
                goto done;
            }
            if (state == 5u) {
                GVAR(uint32_t, request + 0x34u) = 6u;
                result = 6u;
                goto done;
            }
            GVAR(uint32_t, request + 0x14u) = 0u;
            if ((gdl_hw_read8(status_ptr) & 8u) == 0u) {
                uint32_t base_tick = GVAR(uint32_t, 0x8021D294u);
                for (;;) {
                    uint32_t now = GVAR(uint32_t, 0x8021D294u);
                    if ((uint32_t)(now - base_tick) >= 0x78u)
                        break;
                    uint32_t tick_for_clear = GVAR(uint32_t, 0x8021D294u);
                    if ((tick_for_clear & 0x0Fu) == 0u)
                        gdl_hw_write8(0xA4207000u, 0u);
                    if ((gdl_hw_read8(status_ptr) & 8u) != 0u)
                        break;
                }
            }
            GVAR(uint32_t, request + 0x34u) = 8u;
            continue;
        }
        case 6u: {
            uint32_t sectors = GVAR(uint32_t, device + 0x7Cu);
            if ((int32_t)sectors <= 0)
                sectors = 1u;
            uint32_t remaining = GVAR(uint32_t, request + 0x10u);
            uint32_t byte_limit = sectors << 9;
            if ((int32_t)remaining < (int32_t)byte_limit)
                sectors = ide_800f3590_ceil_sectors(remaining);
            uint32_t bytes = sectors << 9;
            uint32_t limit = GVAR(uint32_t, request + 0x1Cu);
            if ((int32_t)limit < (int32_t)bytes)
                bytes = limit;
            GVAR(uint32_t, device + 0x84u) = 1u;

            gaddr output = GVAR(gaddr, request + 0x0Cu);
            uint32_t extra = GVAR(uint32_t, request + 0x28u);
            int special = (output & 3u) != 0u || (bytes & 0x1FFu) != 0u || extra != 0u;
            gaddr destination = special ? GVAR(gaddr, device + 0x80u) : output;
            (void)ide_800f3590_call(0x800F50FCu, device, destination, sectors,
                                    state_helper_a3);
            state_helper_a2 = sectors;
            if (special) {
                uint32_t copy = bytes;
                gaddr source = GVAR(gaddr, device + 0x80u);
                if (extra != 0u) {
                    copy = (sectors << 9) - extra;
                    if ((int32_t)limit < (int32_t)copy)
                        copy = limit;
                    source += extra;
                }
                bytes = copy;
                (void)ide_800f3590_call(0x800CD7F4u, output, source, copy, extra);
                state_helper_a2 = copy;
                GVAR(uint32_t, device + 0x78u) += 1u;
            }

            uint32_t progress = GVAR(uint32_t, qio + 0x18u);
            GVAR(uint32_t, qio + 0x18u) = progress + bytes;
            GVAR(gaddr, request + 0x0Cu) = GVAR(gaddr, request + 0x0Cu) + bytes;
            GVAR(uint32_t, request + 0x28u) = 0u;
            GVAR(uint32_t, request + 0x10u) -= bytes;
            GVAR(uint32_t, request + 0x1Cu) -= bytes;
            GVAR(uint32_t, request + 0x24u) += sectors;
            if ((int32_t)GVAR(uint32_t, request + 0x1Cu) <= 0) {
                GVAR(uint32_t, qio + 0x14u) = 0x3500u;
                GVAR(uint32_t, request + 0x34u) = 10u;
                continue;
            }
            if ((int32_t)GVAR(uint32_t, request + 0x10u) > 0) {
                result = 5u;
                goto done;
            }
            GVAR(uint32_t, request + 0x34u) = 5u;
            continue;
        }
        case 8u: {
            uint32_t bytes_done = GVAR(uint32_t, request + 0x14u);
            GVAR(uint32_t, qio + 0x18u) += bytes_done;
            uint32_t amount = GVAR(uint32_t, request + 0x14u);
            GVAR(gaddr, request + 0x0Cu) += amount;
            uint32_t amount_for_sub = GVAR(uint32_t, request + 0x14u);
            GVAR(uint32_t, request + 0x1Cu) -= amount_for_sub;
            GVAR(uint32_t, request + 0x10u) -= amount_for_sub;
            GVAR(uint32_t, request + 0x24u) += ide_800f3590_ceil_sectors(bytes_done);
            if ((int32_t)GVAR(uint32_t, request + 0x1Cu) <= 0) {
                GVAR(uint32_t, qio + 0x14u) = 0x3500u;
                GVAR(uint32_t, request + 0x34u) = 10u;
                continue;
            }
            if ((int32_t)GVAR(uint32_t, request + 0x10u) <= 0) {
                GVAR(uint32_t, request + 0x34u) = 7u;
                continue;
            }
            GVAR(uint32_t, device + 0x84u) = 1u;
            uint32_t chunk = GVAR(uint32_t, request + 0x1Cu);
            if (chunk > 0x200u)
                chunk = 0x200u;
            GVAR(uint32_t, request + 0x14u) = chunk;
            gaddr file_buffer = GVAR(gaddr, request + 0x0Cu);
            int staging = (file_buffer & 3u) != 0u || chunk < 0x200u;
            gaddr transfer_buffer = file_buffer;
            if (staging) {
                (void)ide_800f3590_call(0x800CD7F4u,
                    GVAR(gaddr, device + 0x80u), file_buffer, chunk, 0u);
                transfer_buffer = GVAR(gaddr, device + 0x80u);
            }
            result = ide_800f3590_call(0x800F51E0u,
                device, transfer_buffer, 1u, 0u);
            if (staging) {
                GVAR(uint32_t, device + 0x78u) += 1u;
                result = (uint32_t)(GVAR(uint32_t, device + 0x78u));
                goto done;
            }
            goto done;
        }
        case 9u:
            GVAR(uint32_t, qio + 0x14u) = 0x3402u;
            goto state10;
        case 10u:
            goto state10;
        case 11u: {
            uint32_t retries = GVAR(uint32_t, request + 0x3Cu) + 1u;
            GVAR(uint32_t, request + 0x3Cu) = retries;
            if ((int32_t)retries < 4) {
                GVAR(uint32_t, device + 0x2Cu) = 0u;
                uint32_t resume = GVAR(uint32_t, request + 0x38u);
                GVAR(uint32_t, request + 0x34u) = resume;
                if (resume == 0u)
                    continue;
                GVAR(uint32_t, device + 0x20u) = 0x800F3530u;
                GVAR(uint32_t, device + 0x24u) = qio;
                uint32_t bytes = GVAR(uint32_t, qio + 0x10u);
                GVAR(uint32_t, device + 0x28u) = bytes != 0u ? bytes : 0x0016E360u;
                (void)ide_800f3590_call(0x800C918Cu, device + 0x18u, 0u, 0u, 0u);
                continue;
            }
            GVAR(uint32_t, qio + 0x14u) = 0x3409u;
            goto state10;
        }
        case 12u:
            if ((status & 0x80u) != 0u) {
                uint32_t busy = GVAR(uint32_t, device + 0x2Cu);
                if ((int32_t)busy < 1000) {
                    GVAR(uint32_t, device + 0x28u) = 1000u;
                    result = ide_800f3590_call(0x800C918Cu, device + 0x18u, 0u, 0u, 0u);
                    goto done;
                }
            }
            GVAR(uint32_t, request + 0x34u) = 11u;
            continue;
        default:
            GVAR(uint32_t, qio + 0x14u) = 0x3402u;
            GVAR(uint32_t, request + 0x34u) = 10u;
            continue;
        }
    }

state10:
    if ((GVAR(uint32_t, GVAR(gaddr, request + 8u) + 0x10u) & 0x20u) != 0u) {
        uint32_t qio_status = GVAR(uint32_t, qio + 0x14u) & 0xFFu;
        if (qio_status != 0u && GVAR(uint32_t, qio + 0x14u) != 0x3402u) {
            GVAR(uint32_t, qio + 0x14u) = 0x3500u;
            if (GVAR(uint32_t, qio + 0x18u) == 0u) {
                GVAR(uint32_t, qio + 0x18u) += 0x200u;
                GVAR(uint32_t, request + 0x24u) += 1u;
            }
        }
    }
    uint32_t device_flags = GVAR(uint32_t, device + 0x84u);
    GVAR(uint32_t, device + 0x10u) = 0u;
    GVAR(uint32_t, device + 0x84u) = device_flags & ~1u;
    gaddr file = GVAR(gaddr, request + 8u);
    uint32_t position = GVAR(uint32_t, file + 8u) + GVAR(uint32_t, qio + 0x18u);
    GVAR(uint32_t, file + 8u) = position;
    uint32_t sectors = position >> 9;
    GVAR(uint32_t, file + 4u) += sectors;
    GVAR(uint32_t, file + 8u) &= 0x1FFu;
    uint32_t batch_free_a1 = GVAR(gaddr, request + 8u);
    if (GVAR(uint32_t, device + 0x1Cu) != 0u) {
        batch_free_a1 = GVAR(gaddr, request + 8u);
        (void)ide_800f3590_call(0x800C9270u, device + 0x18u,
                                GVAR(gaddr, request + 8u),
                                state_helper_a2, state_helper_a3);
    }

    if (GVAR(uint32_t, request + 0x30u) == 0u &&
        GVAR(uint32_t, request + 0x2Cu) == 0u) {
        if ((GVAR(uint32_t, request + 0x20u) & 1u) != 0u) {
            batch_free_a1 = GVAR(uint32_t, request + 0x10u);
            (void)ide_800f3590_call(0x80011F48u,
                GVAR(gaddr, device + 0x80u), batch_free_a1,
                state_helper_a2, state_helper_a3);
        } else {
            uint32_t progress = GVAR(uint32_t, qio + 0x18u);
            gaddr source = GVAR(gaddr, request + 0x0Cu) - progress;
            batch_free_a1 = progress;
            (void)ide_800f3590_call(0x80011F48u, source, progress,
                                    state_helper_a2, state_helper_a3);
        }
    }
    gaddr wrapper = GVAR(gaddr, request + 4u);
    gaddr file_after = GVAR(gaddr, request + 8u);
    gaddr batch = GVAR(gaddr, wrapper + 0x0Cu);
    (void)file_after;
    (void)ide_800f3590_call(0x800F2B78u, request, batch_free_a1,
                            state_helper_a2, state_helper_a3);
    GVAR(gaddr, qio + 0x2Cu) = 0u;
    uint64_t first_callback = ide_800f3590_call(0x800E9AECu, batch, qio,
                                                 state_helper_a2, state_helper_a3);
    uint32_t callback_word = (uint32_t)first_callback;
    if (callback_word != 0u && (GVAR(uint32_t, qio + 0x14u) & 0xFFu) == 0u)
        GVAR(uint32_t, qio + 0x14u) = callback_word;
    uint64_t second_callback = ide_800f3590_call(0x800E9AECu, file_after + 0x24u, qio,
                                                  state_helper_a2, state_helper_a3);
    callback_word = (uint32_t)second_callback;
    if (callback_word != 0u && (GVAR(uint32_t, qio + 0x14u) & 0xFFu) == 0u)
        GVAR(uint32_t, qio + 0x14u) = callback_word;
    (void)ide_800f3590_call(0x800E7E14u, qio, qio, state_helper_a2, state_helper_a3);

latch_return:
    {
        uint8_t latch = gdl_hw_read8(0xA4204000u);
        result = (uint8_t)(latch | 4u);
        gdl_hw_write8(0xA4204000u, (uint8_t)result);
    }
    goto done;

done:
    gdl_guest_frame_release();
    return result;
}
