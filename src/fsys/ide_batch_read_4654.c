#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "fsys/qio.h"
#include "engine/gdl_engine.h"

static uint64_t ide_4654_call_v0_64(gaddr function, uint64_t a0, uint64_t a1,
                                    uint64_t a2, uint64_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a[2] = (uint32_t)a2;
    regs.a[3] = (uint32_t)a3;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64[3] = a3;
    regs.a64_mask = 0x0Fu;
    qio_guest_call(function, &regs);
    return regs.v0_64;
}

/* 0x800F4654 submit a file read batch and complete any request rejected locally. */
uint64_t ide_800f4654(gaddr request, uint64_t entry_a2, uint64_t entry_a3)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    qio_sx_saves(0x000F0000u);
    (void)gdl_guest_frame(0x28u);
    gaddr batch = GVAR(gaddr, request + 0x2Cu);
    gaddr qio = GVAR(gaddr, batch + 0x08u);
    gaddr file = GVAR(gaddr, batch + 0x04u);
    uint32_t start = GVAR(uint32_t, batch + 0x24u);
    uint32_t bytes = GVAR(uint32_t, batch + 0x1Cu);
    uint32_t rounded_input = bytes + 0x1FFu;
    if ((int32_t)rounded_input < 0)
        rounded_input = bytes + 0x3FEu;
    int32_t sectors = (int32_t)rounded_input >> 9;
    uint32_t end = GVAR(uint32_t, qio + 0x0Cu);
    uint64_t start_word = (uint64_t)(int64_t)(int32_t)start;
    uint64_t end_word = (uint64_t)(int64_t)(int32_t)end;
    uint32_t sum = start + (uint32_t)sectors;
    uint64_t sum_word = (uint64_t)(int64_t)(int32_t)sum;

    if (end_word < sum_word) {
        uint32_t clamped_sectors = end - start;
        bytes = clamped_sectors << 9;
    }
    if (!(start_word < end_word)) {
        GVAR(uint32_t, qio + 0x04u) = end;
        GVAR(uint32_t, qio + 0x08u) = 0u;
        GVAR(uint32_t, request + 0x14u) = 0x300Cu;
    } else if (bytes == 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x3500u;
    }

    /* Raw reloads request+0x14 after the range writes above. */
    if (GVAR(uint32_t, request + 0x14u) != 0u) {
        GVAR(uint32_t, request + 0x18u) = 0u;
        (void)qio_800e9aec(qio + 0x24u, request);
        uint64_t result = ide_4654_call_v0_64(0x800E7E14u,
            (uint64_t)(int64_t)(int32_t)request, 0u, 0u, 0u);
        gdl_guest_frame_release();
        return result;
    }

    GVAR(uint32_t, qio + 0x04u) = start;
    GVAR(uint32_t, batch + 0x28u) = 0u;
    uint32_t align_mask = (GVAR(uint32_t, 0x8015AEB0u) - 1u) | 3u;
    uint32_t buffer = GVAR(uint32_t, batch + 0x0Cu);
    if ((buffer & align_mask) != 0u || (bytes & 0x1FFu) != 0u) {
        uint32_t rounded_bytes = (bytes + 0x1FFu) & ~0x1FFu;
        GVAR(uint32_t, batch + 0x18u) = rounded_bytes;
        GVAR(uint32_t, batch + 0x20u) |= 1u;
        gaddr transfer_state = GVAR(gaddr, file + 0x14u);
        GVAR(uint32_t, transfer_state + 0x78u) += 1u;
    } else if ((buffer & 0x20000000u) == 0u) {
        (void)ide_4654_call_v0_64(0x80011F40u,
            (uint64_t)(int64_t)(int32_t)buffer,
            (uint64_t)(int64_t)(int32_t)bytes,
            entry_a2, entry_a3);
    }

    /* Load file+0x0C after the preceding stores, matching the raw boundary. */
    gaddr queue = GVAR(gaddr, file + 0x0Cu);
    uint32_t queued = qio_800e99dc(queue, 0x800F3590u, request);
    if (queued == 0u) {
        gdl_guest_frame_release();
        return queued;
    }

    GVAR(uint32_t, request + 0x2Cu) = 0u;
    GVAR(uint32_t, request + 0x14u) = queued;
    (void)qio_800e9aec(qio + 0x24u, request);
    (void)ide_800f2b78(batch);
    uint64_t result = ide_4654_call_v0_64(0x800E7E14u,
        (uint64_t)(int64_t)(int32_t)request, 0u, 0u, 0u);
    gdl_guest_frame_release();
    return result;
}
