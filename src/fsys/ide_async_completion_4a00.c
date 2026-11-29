/* 0x800F4A00: initialize, poll, or finish an IDE asynchronous request. */
#include "gdl_guest.h"
#include "fsys/qio_sx.h"
#include "fsys/ide.h"
#include "fsys/qio.h"

#include <stdint.h>

static gdl_guest_fault_state ide_4a00_fault_state(uint32_t a0)
{
    gdl_guest_fault_state state = {0};
    state.gpr_mask = UINT32_C(0x000000F0);
    state.gpr[4] = (uint64_t)(int64_t)(int32_t)a0;
    for (uint32_t reg = 5u; reg <= 7u; ++reg)
        state.gpr[reg] = gdl_guest_gpr_read64(reg);
    return state;
}

static uint32_t ide_800f4a00_paths(gaddr request)
{
    gaddr frame = gdl_guest_frame(0x18u);
    gdl_guest_gpr_out_set(29u, (uint64_t)(int64_t)(int32_t)frame);

    const uint32_t fd = (uint32_t)gdl_guest_bus_read_at(
        0x800F4A14u, 1u, request + 0x0Cu, 4u);
    const gaddr ioq = qio_call4(0x800E7FFCu, fd, 0u, 0u, 0u);
    gdl_guest_fault_state fault_state = ide_4a00_fault_state(fd);
    const gaddr context = gdl_guest_load32_checked_with_state(
        0x800F4A18u, (uint64_t)ioq + 0x18u, &fault_state);
    fault_state = ide_4a00_fault_state(context);
    const uint32_t first_call = gdl_guest_load32_checked_with_state(
        0x800F4A1Cu, (uint64_t)request + 0x28u, &fault_state);
    const gaddr file = gdl_guest_load32_checked_with_state(
        0x800F4A20u, (uint64_t)context + 0x14u, &fault_state);

    uint32_t result;
    if (first_call == 0u) {
        (void)ide_800f570c();
        gdl_guest_bus_write_at(0x800F4A3Cu, 0u,
                               request + 0x50u, 4u, 1000u);
        gdl_guest_bus_write_at(0x800F4A48u, 0u,
                               request + 0x28u, 4u, request);
        gdl_guest_bus_write_at(0x800F4A4Cu, 0u,
                               request + 0x4Cu, 4u, request);
        gdl_guest_bus_write_at(0x800F4A50u, 0u,
                               request + 0x48u, 4u, 0x800F4A00u);
        gdl_guest_bus_write_at(0x800F4A54u, 0u,
                               request + 0x44u, 4u, 0u);
        gdl_guest_bus_write_at(0x800F4A5Cu, 1u,
                               request + 0x40u, 4u, 0u);
        result = qio_call4(0x800C918Cu, request + 0x40u, 0u, 0u, 0u);
        goto done;
    }

    const gaddr status_address = gdl_guest_load32_checked_with_state(
        0x800F4A68u, (uint64_t)file + 4u, &fault_state);
    const uint8_t device_status = gdl_guest_load8_checked_with_state(
        0x800F4A6Cu, status_address, &fault_state);

    uint32_t completion_status = 0x3500u;
    if ((device_status & 0x80u) != 0u) {
        uint32_t polls = gdl_guest_load32_checked_with_state(
            0x800F4A7Cu, (uint64_t)request + 0x18u, &fault_state);
        polls += 1u;
        gdl_guest_bus_write_at(0x800F4A84u, 0u,
                               request + 0x18u, 4u, polls);
        if ((int32_t)polls < 1000) {
            gdl_guest_bus_write_at(0x800F4A98u, 0u,
                                   request + 0x50u, 4u, 1000u);
            result = qio_call4(0x800C918Cu,
                                 request + 0x40u, 0u, 0u, 0u);
            goto done;
        }
        completion_status = 0x3409u;
    }

    gdl_guest_bus_write_at(0x800F4AB0u, 0u,
                           request + 0x14u, 4u, completion_status);
    const gaddr queue = gdl_guest_load32_checked_with_state(
        0x800F4AB4u, (uint64_t)context + 0x0Cu, &fault_state);
    (void)qio_800e9aec(queue, request);
    result = qio_call4(0x800E7E14u, request, 0u, 0u, 0u);

done:
    gdl_guest_gpr_out_set(2u, result);
    gdl_guest_frame_release();
    gdl_guest_gpr_out_set(29u,
                          (uint64_t)(int64_t)(int32_t)(frame + 0x18u));
    return result;
}

/* 0x800F4A00: the path taken decides which s-registers come back as words (qio_sx.h). */
uint32_t ide_800f4a00(gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint32_t result = ide_800f4a00_paths(request);
    qio_sx_end(sx_outer, 0x00010000u);
    return result;
}
